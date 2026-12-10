// Pantalla, táctil e IMU de la VIEWE Smart Ring Plus (ver board.h).
#ifdef BOARD_RING
#include <Arduino.h>
#include "board.h"

static volatile bool touchIrq = false;
static void IRAM_ATTR onTouchIrq() { touchIrq = true; }

// AXP2101 (0x34): ALDO3 a 3,3 V, el riel de los periféricos en la V2 (lo mismo que hace el BSP).
// La carga de la batería se queda como la dejó el firmware de fábrica.
static void pmuRails() {
    auto v = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0x90, 400000);
    if (!v.has_value()) { Serial.println("pmu: AXP2101 no responde (¿placa V1?)"); return; }
    lgfx::i2c::writeRegister8(I2C_PORT, 0x34, 0x94, (3300 - 500) / 100, 0, 400000);
    lgfx::i2c::writeRegister8(I2C_PORT, 0x34, 0x90, v.value() | 0x04, 0, 400000);
    delay(20);
}

bool LGFX::init() {
    lgfx::i2c::init(I2C_PORT, PIN_I2C_SDA, PIN_I2C_SCL);
    pmuRails();
    bool ok = LGFX_Device::init();
    // CST816: reset (activo en bajo) y aviso por INT. Dormido no contesta en el I2C, así que solo
    // se lee tras una interrupción o con el dedo puesto.
    pinMode(PIN_TP_RST, OUTPUT);
    digitalWrite(PIN_TP_RST, LOW);
    delay(10);
    digitalWrite(PIN_TP_RST, HIGH);
    delay(60);
    auto id = lgfx::i2c::readRegister8(I2C_PORT, 0x15, 0xA7, 400000);
    Serial.printf("táctil: CST816 %s (id %02x)\n", id.has_value() ? "responde" : "no responde", id.has_value() ? id.value() : 0);
    pinMode(PIN_TP_INT, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_TP_INT), onTouchIrq, FALLING);
    _touchOk = true;
    imuBegin();
    return ok;
}

bool LGFX::getTouch(lgfx::touch_point_t *tp) {
    if (!_touchOk) return false;
    static uint32_t lastPoll = 0;
    bool intLow = digitalRead(PIN_TP_INT) == LOW;
    if (!touchIrq && !_down && !(intLow && millis() - lastPoll > 30)) return false;
    lastPoll = millis();
    touchIrq = false;
    uint8_t reg = 0x01, d[6] = {};                  // gesto, dedos, XH, XL, YH, YL
    if (!lgfx::i2c::transactionWriteRead(I2C_PORT, 0x15, &reg, 1, d, sizeof(d), 400000).has_value()) {
        _down = false;
        return false;
    }
    int n = d[1] & 0x0F, ev = d[2] >> 6;            // ev 1 = se levantó
    if (n == 0 || ev == 1) { _down = false; return false; }
    int x = ((d[2] & 0x0F) << 8) | d[3], y = ((d[4] & 0x0F) << 8) | d[5];
    tp->x = constrain(x * WIDTH / PW, 0, WIDTH - 1);
    tp->y = constrain(y * HEIGHT / PH, 0, HEIGHT - 1);
    _down = true;
    return true;
}

// --- acelerómetro QMI8658: para despertar la pantalla al levantarla -------------------------
static bool imuOk = false;
bool imuBegin() {
    auto id = lgfx::i2c::readRegister8(I2C_PORT, 0x6B, 0x00, 400000);
    if (!id.has_value() || id.value() != 0x05) { Serial.println("imu: QMI8658 no responde"); return false; }
    lgfx::i2c::writeRegister8(I2C_PORT, 0x6B, 0x02, 0x40, 0, 400000);   // autoincremento, little endian
    lgfx::i2c::writeRegister8(I2C_PORT, 0x6B, 0x03, 0x16, 0, 400000);   // ±4 g, ~125 Hz
    lgfx::i2c::writeRegister8(I2C_PORT, 0x6B, 0x08, 0x01, 0, 400000);   // solo acelerómetro
    imuOk = true;
    return true;
}

bool imuMoved() {
    static int16_t last[3];
    static bool have = false;
    if (!imuOk) return false;
    uint8_t reg = 0x35, d[6];
    if (!lgfx::i2c::transactionWriteRead(I2C_PORT, 0x6B, &reg, 1, d, 6, 400000).has_value()) return false;
    int16_t a[3];
    for (int i = 0; i < 3; i++) a[i] = (int16_t)(d[2 * i] | d[2 * i + 1] << 8);
    int diff = 0;
    for (int i = 0; i < 3; i++) diff = max(diff, abs(a[i] - last[i]));
    bool moved = have && diff > 1500;                // ~0,18 g (8192 por g)
    memcpy(last, a, sizeof(a));
    have = true;
    return moved;
}

// --- del lienzo de 466 al panel de 360 ------------------------------------------------------
// Bilineal en RGB565: cada píxel se abre a 0x07E0F81F (G arriba, R y B abajo) y se mezcla con pesos de 0 a 32.
static inline uint32_t open565(uint16_t sw) {
    uint32_t v = (uint16_t)((sw << 8) | (sw >> 8));  // el sprite guarda los bytes al revés
    return (v | (v << 16)) & 0x07E0F81F;
}

#pragma GCC push_options
#pragma GCC optimize("O3")                // el reescalado es el bucle más caro de cada cuadro
void LGFX::flush(LGFX_Sprite &s, int x, int y, int w, int h) { flushRaw((const uint16_t *)s.getBuffer(), x, y, w, h); }
void LGFX::flushRaw(const uint16_t *src, int x, int y, int w, int h) {
    static uint16_t sx[PW];
    static uint8_t fx[PW];
    // dos franjas que se alternan: mientras una sale por DMA hacia el panel, se reescala la siguiente en la otra
    // Una franja por núcleo: el bucle principal y la tarea de volcado pueden reescalar a la vez; el bus se
    // reparte franja a franja con un cerrojo (el envío de cada una es corto: lo caro es reescalar).
    static uint16_t *bands[2] = {nullptr, nullptr};
    static SemaphoreHandle_t bus = nullptr;
    if (!bands[0]) {
        bus = xSemaphoreCreateMutex();
        bands[0] = (uint16_t *)heap_caps_malloc(PW * 16 * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        bands[1] = (uint16_t *)heap_caps_malloc(PW * 16 * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        for (int i = 0; i < PW; i++) {               // centro del píxel i en el lienzo, en 1/32
            int p = ((2 * i + 1) * WIDTH * 16) / PW - 16;
            p = constrain(p, 0, (WIDTH - 1) * 32);
            sx[i] = p >> 5;
            fx[i] = p & 31;
        }
    }
    // rectángulo del panel que cubre el trozo pedido, con un píxel de margen por la mezcla
    int dx0 = max(0, x * PW / WIDTH - 1), dy0 = max(0, y * PH / HEIGHT - 1);
    int dx1 = min((int)PW, ((x + w) * PW + WIDTH - 1) / WIDTH + 1);
    int dy1 = min((int)PH, ((y + h) * PH + HEIGHT - 1) / HEIGHT + 1);
    if (dx1 <= dx0 || dy1 <= dy0) return;
    const int bw = dx1 - dx0;
    extern bool fpsLog;
    uint32_t tW = 0, tS = 0, tP = 0, t0;
    uint16_t *band = bands[xPortGetCoreID() & 1];
    for (int yy = dy0; yy < dy1; yy += 16) {
        int bh = min(16, dy1 - yy);
        t0 = micros();
        for (int r = 0; r < bh; r++) {
            const int row = yy + r;
            const uint16_t *r0 = src + sx[row] * WIDTH;
            const uint16_t *r1 = sx[row] + 1 < HEIGHT ? r0 + WIDTH : r0;
            const uint32_t wy = fx[row];
            uint16_t *o = band + r * bw;
            for (int c = dx0; c < dx1; c++) {
                const int cx = sx[c], cx1 = cx + 1 < WIDTH ? cx + 1 : cx;
                const uint32_t wx = fx[c];
                uint32_t top = open565(r0[cx]), bot = open565(r1[cx]);
                if (wx) {
                    top = ((top * (32 - wx) + open565(r0[cx1]) * wx) >> 5) & 0x07E0F81F;
                    bot = ((bot * (32 - wx) + open565(r1[cx1]) * wx) >> 5) & 0x07E0F81F;
                }
                uint32_t v = wy ? ((top * (32 - wy) + bot * wy) >> 5) & 0x07E0F81F : top;
                uint16_t px = (uint16_t)(v | (v >> 16));
                *o++ = (uint16_t)((px << 8) | (px >> 8));
            }
        }
        tS += micros() - t0; t0 = micros();
        xSemaphoreTake(bus, portMAX_DELAY);
        tW += micros() - t0; t0 = micros();
        startWrite();
        pushImageDMA(dx0, yy, bw, bh, (const lgfx::swap565_t *)band);
        waitDMA();
        endWrite();
        xSemaphoreGive(bus);
        tP += micros() - t0;
    }
    if (fpsLog && bw * (dy1 - dy0) > 30000) {
        static uint32_t last = 0;
        if (millis() - last > 2000) { last = millis(); Serial.printf("flush %dx%d: escalar %u us · enviar %u us · esperar bus %u us\n", bw, dy1 - dy0, tS, tP, tW); }
    }
}
#pragma GCC pop_options
// Apagado por software: 0x10 bit 0 del AXP2101. Se enciende otra vez con el botón (o al enchufarla).
void ringPowerOff() {
    auto v = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0x10, 400000);
    lgfx::i2c::writeRegister8(I2C_PORT, 0x34, 0x10, (v.has_value() ? v.value() : 0) | 0x01, 0, 400000);
}

// Batería, del AXP2101: 0xA4 = porcentaje del medidor, 0x00 bit 5 = USB enchufado y bit 3 = hay batería,
// 0x01 bits 6:5 = 01 cargando. La primera vez se enciende el medidor (0x18 bit 3).
bool ringBattery(int &pct, bool &usb, bool &charging) {
    static bool ready = false;
    if (!ready) {
        auto g = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0x18, 400000);
        if (!g.has_value()) return false;
        if (!(g.value() & 0x08)) lgfx::i2c::writeRegister8(I2C_PORT, 0x34, 0x18, g.value() | 0x08, 0, 400000);
        ready = true;
    }
    auto s0 = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0x00, 400000);
    auto s1 = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0x01, 400000);
    auto p = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0xA4, 400000);
    if (!s0.has_value() || !s1.has_value() || !p.has_value()) return false;
    usb = s0.value() & 0x20;
    charging = ((s1.value() >> 5) & 0x03) == 0x01;
    pct = (s0.value() & 0x08) ? min<int>(p.value(), 100) : -1;      // -1 = sin batería puesta
    return true;
}

// El botón físico es la tecla de encendido del AXP2101 (no llega a ningún GPIO del ESP32).
// 0x49: bit 1 = se pulsa, bit 0 = se suelta. Se sondea por I2C cada 25 ms.
// La primera vez se activan esas dos interrupciones y se quita el apagado por pulsación larga
// (0x22 bit 1): si no, mantenerlo para hablar más de unos segundos apagaría la placa.
bool ringKeyDown() {
    static bool ready = false, down = false;
    static uint32_t tPoll = 0, tDown = 0;
    uint32_t now = millis();
    if (!ready) {
        auto en = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0x41, 400000);
        if (!en.has_value()) return false;
        lgfx::i2c::writeRegister8(I2C_PORT, 0x34, 0x41, en.value() | 0x03, 0, 400000);
        auto off = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0x22, 400000);
        if (off.has_value()) lgfx::i2c::writeRegister8(I2C_PORT, 0x34, 0x22, off.value() & ~0x02, 0, 400000);
        lgfx::i2c::writeRegister8(I2C_PORT, 0x34, 0x49, 0xFF, 0, 400000);
        Serial.printf("boton: listo (0x22 %02x -> %02x)\n", off.has_value() ? off.value() : 0xEE,
                      off.has_value() ? (off.value() & ~0x02) : 0xEE);
        ready = true;
    }
    if (now - tPoll < 25) return down;
    tPoll = now;
    auto st = lgfx::i2c::readRegister8(I2C_PORT, 0x34, 0x49, 400000);
    if (st.has_value() && (st.value() & 0x03)) {
        lgfx::i2c::writeRegister8(I2C_PORT, 0x34, 0x49, st.value(), 0, 400000);
        if (st.value() & 0x01) down = false;               // soltó (si llegan los dos juntos fue un clic)
        else { down = true; tDown = now; }
    }
    if (down && now - tDown > 90000) down = false;         // por si se pierde la suelta
    return down;
}
#endif
