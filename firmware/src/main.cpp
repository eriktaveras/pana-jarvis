// Pana · cuerpo. La placa es tonta a propósito: pinta, anima, captura toques y audio.
// Todo lo demás vive en el servidor (server/). Ver protocol/PROTOCOL.md.
//
// Tareas: UI en el núcleo 1 (este loop, ~30 fps) · red, reproducción y micro en el núcleo 0.
// Serie: s = captura de pantalla · b = pitido · v = push-to-talk on/off · n = nota del grafo · host <ip> · port <n> · wifi reset · ip · info
#include <Arduino.h>
#include <WiFi.h>
#include <driver/gpio.h>
#include <soc/io_mux_reg.h>
#include <soc/gpio_periph.h>
#include "audio/audio.h"
#include "board.h"
#include "config.h"
#include "net/net.h"
#include "ui/model.h"
#include "ui/ui.h"

#ifdef BOARD_P4
// las fuentes suaves grandes (el reloj de noche, 150 px) desbordan los 8 KB de pila del loop (29 oct)
SET_LOOP_TASK_STACK_SIZE(32 * 1024);
#endif

static LGFX lcd;
Model model;
static SemaphoreHandle_t mtx;
void modelLock() { xSemaphoreTake(mtx, portMAX_DELAY); }
void modelUnlock() { xSemaphoreGive(mtx); }

static void serialCommands() {
    static String line;
    while (Serial.available()) {
        char c = Serial.read();
        if (line.isEmpty() && c == 's') { uiDump(); continue; }
        if (line.isEmpty() && c == 'b') { audioBeep(); continue; }
        if (line.isEmpty() && c == 'm') { audioMicTest(); continue; }
#ifdef BOARD_WATCHER
        if (line.isEmpty() && (c == 'c' || c == 'k' || c == '+' || c == '-' || c == '<' || c == '>' || c == '~')) {
            uiKey(c);
            continue;
        }
#endif
#ifdef BOARD_P4
        if (line.isEmpty() && c == 'W') {               // palpito, 2.ª prueba (29 oct): ¿redibujado o Wi-Fi?
            xTaskCreatePinnedToCore([](void *) {
                extern String uiTestLabel;
                extern bool uiFrozen;
                auto fase = [](const char *t) { uiTestLabel = t; Serial.println(t); delay(600); };
                fase("1 · normal");                    delay(25000);
                fase("2 · quieta");   uiFrozen = true;  delay(25000); uiFrozen = false;
                fase("3 · sin wifi"); WiFi.mode(WIFI_OFF); delay(25000);
                fase("4 · sin wifi, quieta"); uiFrozen = true; delay(25000); uiFrozen = false;
                fase("FIN · reiniciando"); delay(3000);
                ESP.restart();
            }, "pruebaW", 4096, nullptr, 1, nullptr, 0);
            continue;
        }
        if (line.isEmpty() && c == 'C') {               // CABC apagado/encendido cada 5 s, rotulado (prueba del palpito)
            xTaskCreatePinnedToCore([](void *) {
                extern String uiTestLabel;
                for (int i = 0; i < 6; i++) {
                    bool on = i & 1;
                    lcd.dcs(0x55, on ? 0x03 : 0x00);
                    uiTestLabel = on ? "CABC ENCENDIDO" : "CABC APAGADO";
                    Serial.println(uiTestLabel);
                    delay(5000);
                }
                lcd.dcs(0x55, 0x00);
                uiTestLabel = "";
                vTaskDelete(nullptr);
            }, "cabc", 3072, nullptr, 1, nullptr, 0);
            continue;
        }
        if (line.isEmpty() && c == 'P') { extern void uiTestPattern(); uiTestPattern(); Serial.println("carta de ajuste"); continue; }
        if (line.isEmpty() && c == 'U') {               // ¿el detector de underruns ve algo? machaca la PSRAM 3 s
            static uint8_t *a = (uint8_t *)ps_malloc(2 << 20), *b = (uint8_t *)ps_malloc(2 << 20);
            static volatile bool run;
            run = true;
            xTaskCreatePinnedToCore([](void *) { while (run) memcpy(b, a, 2 << 20); vTaskDelete(nullptr); }, "psram", 2048, nullptr, 1, nullptr, 0);
            extern volatile uint32_t dsiUnderruns;
            uint32_t u0 = dsiUnderruns, t0 = millis();
            while (millis() - t0 < 3000) memcpy(a, b, 2 << 20);
            run = false;
            Serial.printf("estrés PSRAM: %u underruns en 3 s\n", dsiUnderruns - u0);
            continue;
        }
        if (line.isEmpty() && c == 'T') {               // prueba guiada del palpito: fases rotuladas en pantalla
            xTaskCreatePinnedToCore([](void *) {
                extern String uiTestLabel;
                extern bool uiFrozen;
                auto fase = [](const char *t, uint32_t ms) { uiTestLabel = t; Serial.println(t); delay(ms); };
                fase("PRUEBA 1 · normal", 40000);
                fase("PRUEBA 2 · quieta", 600);       // se pinta el rótulo y luego nada más
                uiFrozen = true;
                delay(40000);
                uiFrozen = false;
                fase("PRUEBA 3 · luz sin PWM", 400);
                lcd.setBrightness(255);
                delay(40000);
                fase("PRUEBA 4 · estrés de memoria", 400);
                {
                    static uint8_t *a = (uint8_t *)ps_malloc(2 << 20), *b = (uint8_t *)ps_malloc(2 << 20);
                    uint32_t t0 = millis();
                    while (millis() - t0 < 25000) { memcpy(b, a, 2 << 20); vTaskDelay(1); }
                }
                fase("FIN · reiniciando", 3000);
                ESP.restart();
            }, "prueba", 4096, nullptr, 1, nullptr, 0);
            continue;
        }
        if (line.isEmpty() && (c == 'L' || c == 'H')) {   // luz sin PWM: L = pin en bajo (encendida), H = en alto
            lcd.setBrightness(c == 'L' ? 255 : 0);
            lcd.logBacklight();
            continue;
        }
#endif
#if defined(ROUND_UI) || defined(BOARD_P4)
        if (line.isEmpty() && c == 'x') {               // congela la pantalla (diagnóstico de parpadeo)
            extern bool uiFrozen;
            uiFrozen = !uiFrozen;
            Serial.println(uiFrozen ? "pantalla congelada" : "pantalla viva");
            continue;
        }
#endif
#if HAS_AUDIO
        if (line.isEmpty() && c == 'q') {               // ¿se mueven los pines del I2S? (cambios en 20000 muestras)
            const int pins[] = {PIN_I2S_BCLK, PIN_I2S_WS, PIN_I2S_MCLK, PIN_I2S_DOUT, PIN_I2S_DIN};
            for (int p : pins) {
                PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[p]);
                int ones = 0, flips = 0, last = gpio_get_level((gpio_num_t)p);
                for (int i = 0; i < 20000; i++) {
                    int v = gpio_get_level((gpio_num_t)p);
                    ones += v; flips += v != last; last = v;
                }
                Serial.printf("gpio %d: %d a 1, %d cambios\n", p, ones, flips);
            }
            continue;
        }
#endif
#ifdef BOARD_175
        if (line.isEmpty() && c == 't') { extern void touchProbe(); touchProbe(); continue; }
#endif
        if (line.isEmpty() && (c == 'g' || c == 'n' || c == 'e' || c == 'N' || c == 'D' || c == 'a')) { uiKey(c); continue; }
        if (line.isEmpty() && c == 'v') {            // push-to-talk por serie (pruebas; «p» se comía «port»)
#ifdef BOARD_WATCHER
            modelLock();
            const bool on = !model.recording;
            const bool allowed = !on || (model.server && !model.confirm);
            if (allowed) model.recording = on;
            modelUnlock();
            if (!allowed) {
                Serial.println("ptt no disponible");
                continue;
            }
#else
            static bool on = false;
            on = !on;
            modelLock(); model.recording = on; modelUnlock();
#endif
            if (on) netMicStart(); else netMicStop();
            Serial.println(on ? "ptt on" : "ptt off");
            continue;
        }
        if (c == '\n' || c == '\r') {
            line.trim();
            if (line.startsWith("host ")) {
                netSetHost(line.substring(5));
            } else if (line.startsWith("port ")) {
                netSetPort(line.substring(5).toInt());
            } else if (line == "ip") {
                const IPAddress ipWifi = WiFi.localIP();
                const String ipTailscale = netTsIp();
                Serial.printf("WiFi: %s\nTailscale: %s\n",
                              ipWifi == IPAddress() ? "sin IP" : ipWifi.toString().c_str(),
                              ipTailscale.isEmpty() ? "sin IP" : ipTailscale.c_str());
#ifdef HAS_TAILSCALE
            } else if (line == "ts on" || line == "ts off") {
                netTsSet(line == "ts on");
            } else if (line.startsWith("ts key ")) {
                netTsKey(line.substring(7));
            } else if (line.startsWith("ts host ")) {
                netTsHost(line.substring(8));
#ifdef BOARD_RING
            } else if (line == "zbat") {
                extern bool ringBattery(int &, bool &, bool &);
                int p = 0; bool u = false, c = false;
                bool ok = ringBattery(p, u, c);
                Serial.printf("bateria: ok=%d %d %% usb=%d cargando=%d · cpu %u MHz\n", ok, p, u, c, (unsigned)getCpuFrequencyMhz());
#endif
            } else if (line == "zfps") {
                extern bool fpsLog;
                fpsLog = !fpsLog;
            } else if (line == "ts") {
                static const char *st[] = {"apagado", "sin clave", "conectando", "en el tailnet"};
                Serial.printf("tailscale: %s · ip %s · servidor %s\n", st[netTsState()], netTsIp().c_str(),
                              netViaTs() ? "por tailscale" : "por wifi local");
#endif
            } else if (line == "wifi reset") {
                netResetWifi();
#ifdef BOARD_WATCHER
            } else if (line == "wifi reconnect") {
                // Exercise the normal recovery path without erasing NVS credentials.
                WiFi.disconnect(false, false);
                Serial.println("WiFi interrumpido para probar reconexión");
#elif defined(BOARD_P4)
            } else if (line.startsWith("tap ")) {
                int x, y;
                if (sscanf(line.c_str(), "tap %d %d", &x, &y) == 2) uiP4Tap(x, y);
#endif
            } else if (line.startsWith("w ") || line.startsWith("r ")) {   // w <dir> <reg> <val> · r <dir> <reg> (hex)
                int a = strtol(line.c_str() + 2, nullptr, 16);
                int sp = line.indexOf(' ', 2), sp2 = line.indexOf(' ', sp + 1);
                int reg = strtol(line.c_str() + sp + 1, nullptr, 16);
                if (line[0] == 'w' && sp2 > 0)
                    lgfx::i2c::writeRegister8(I2C_PORT, a, reg, strtol(line.c_str() + sp2 + 1, nullptr, 16), 0, 400000);
                auto v = lgfx::i2c::readRegister8(I2C_PORT, a, reg, 400000);
                Serial.printf("i2c %02x[%02x] = %02x\n", a, reg, v.has_value() ? v.value() : 0xEE);
            } else if (line == "info") {
                Serial.printf("fw %s · heap %u · psram libre %u · uptime %lus\n", FW_VERSION, ESP.getFreeHeap(),
                              ESP.getFreePsram(), millis() / 1000);
#ifdef BOARD_WATCHER
                modelLock();
                Serial.printf("watcher wifi=%u servidor=%u reconectando=%u grabando=%u reproduciendo=%u volumen=%u\n",
                              model.wifi, model.server, model.reconnecting, model.recording, audioPlaying(), audioVolume());
                uiWatcherStats();
                modelUnlock();
                lcd.logDisplayStats();
#elif defined(BOARD_P4)
                modelLock();
                uiP4Stats();
                modelUnlock();
                lcd.logBacklight();
#endif
            }
            line = "";
        } else {
            line += c;
        }
    }
}

void setup() {
    Serial.begin(115200);
    mtx = xSemaphoreCreateMutex();
    if (!lcd.init()) {
        Serial.println("Pana: fallo al inicializar la pantalla");
#ifdef BOARD_WATCHER
        return;
#endif
    }
#if !defined(BOARD_43) && !defined(BOARD_WATCHER)
    lcd.setRotation(0);
#endif
#ifdef BOARD_P4
    lcd.setBrightness(255);
#elif !defined(BOARD_WATCHER)
    lcd.setBrightness(200);
#endif
    uiBegin(lcd);
    uiSplash("Pana", "despertando…");
    bool audio = audioBegin();
    Serial.printf("\nPana fw %s · audio %s · PSRAM libre %u\n", FW_VERSION, !HAS_AUDIO ? "no tiene" : audio ? "OK" : "FALLA",
                  ESP.getFreePsram());
    netBegin();
}

bool fpsLog = false;
void loop() {
#ifdef BOARD_WATCHER
    if (!lcd.ready()) {
        delay(250);
        return;
    }
#endif
    static uint32_t next = 0;
#ifdef BOARD_P4
    static uint32_t lastU = 0, prevU = 0;
    extern volatile uint32_t dsiUnderruns;
    if (millis() - lastU >= 5000) {
        lastU = millis();
        Serial.printf("dsi: %u underruns en 5 s (total %u)\n", dsiUnderruns - prevU, dsiUnderruns);
        prevU = dsiUnderruns;
    }
#endif
    serialCommands();
    uint32_t now = millis();
    if ((int32_t)(now - next) >= 0) {
        next = now + FRAME_MS;
        extern bool fpsLog;
        uint32_t t0 = micros();
        uiFrame(now);
        if (fpsLog) {                                    // serie «zfps»: cuánto cuesta cada cuadro
            static uint32_t n = 0, sum = 0, mx = 0, busy = 0, tRep = 0;
            uint32_t d = micros() - t0;
            n++; sum += d; mx = max(mx, d); if (d > 3000) busy++;
            if (now - tRep >= 2000) {
                Serial.printf("fps: %u vueltas/s · %u con pintado/s · media %u us · max %u us\n", n * 1000 / (now - tRep), busy * 1000 / (now - tRep), sum / (n ? n : 1), mx);
                n = sum = mx = busy = 0; tRep = now;
            }
        }
    }
    delay(1);
}
