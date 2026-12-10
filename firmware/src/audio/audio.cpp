#include <esp_heap_caps.h>
#include "audio.h"
#include "board.h"
#if HAS_AUDIO
#include <ESP_I2S.h>
#include <freertos/ringbuf.h>
#include <freertos/semphr.h>
#include <atomic>
#include <esp_rom_gpio.h>
#include <soc/gpio_sig_map.h>

static I2SClass i2s;
static const int RATE = 16000;
static bool playReady = false, micReady = false;

// reproducción: ring buffer de muestras mono en PSRAM (20 s)
static const size_t PLAY_CAP = RATE * 20;
static int16_t *playBuf = nullptr;
static size_t rd = 0, wr = 0;
static bool open_ = false, playing = false;
static float mouth = 0;
static uint32_t playGeneration = 0;
static std::atomic<uint8_t> volume{100};
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// micrófono
static RingbufHandle_t micRing = nullptr;
static SemaphoreHandle_t micLock = nullptr;
static std::atomic<bool> micOn{false};
static std::atomic<uint32_t> micGeneration{0};

static bool wr8(uint8_t reg, uint8_t v) {
    return lgfx::i2c::writeRegister8(I2C_PORT, 0x18, reg, v, 0, 400000).has_value();
}

static void speakerEnabled(bool enabled) {
#ifdef BOARD_WATCHER
    // The Watcher powers amp and codecs together. Mute the DAC between turns.
    wr8(0x31, enabled ? 0x00 : 0x20);
#else
    digitalWrite(PIN_PA_SHDN, enabled ? PA_ON : !PA_ON);
#endif
}

static size_t avail() { return (wr + PLAY_CAP - rd) % PLAY_CAP; }

// Misma secuencia que el YT Gadget (esp_codec_dev, MCLK = 256 x 16 kHz) con el ADC activo.
static bool codecInit() {
    bool ok = wr8(0x0D, 0xFA);
    wr8(0x44, 0x08); ok &= wr8(0x44, 0x08);
    ok &= wr8(0x01, 0x30) && wr8(0x02, 0x00) && wr8(0x03, 0x10) && wr8(0x16, 0x24)
       && wr8(0x04, 0x10) && wr8(0x05, 0x00) && wr8(0x0B, 0x00) && wr8(0x0C, 0x00)
       && wr8(0x10, 0x1F) && wr8(0x11, 0x7F) && wr8(0x00, 0x80) && wr8(0x01, 0x3F)
       && wr8(0x06, 0x00) && wr8(0x13, 0x10) && wr8(0x1B, 0x0A) && wr8(0x1C, 0x6A)
       && wr8(0x44, 0x58);
    ok &= wr8(0x09, 0x0C) && wr8(0x0A, 0x0C);
    ok &= wr8(0x02, 0x00) && wr8(0x05, 0x00) && wr8(0x03, 0x10) && wr8(0x04, 0x20)
       && wr8(0x07, 0x00) && wr8(0x08, 0xFF) && wr8(0x06, 0x03);
    // ADC: PGA al máximo (0x14) y +8 dB digitales (0x17); el servidor normaliza el resto
    ok &= wr8(0x17, 0xCF) && wr8(0x0E, 0x02) && wr8(0x12, 0x00) && wr8(0x14, 0x1A)
       && wr8(0x0D, 0x01) && wr8(0x15, 0x40) && wr8(0x37, 0x08) && wr8(0x45, 0x00);
    ok &= wr8(0x32, 0xBF) && wr8(0x31, 0x00);
    return ok;
}

#ifdef HAS_ES7210
// En las redondas los micros van por un ES7210 (0x40) en esclavo: MIC1 y MIC2 en I2S de 16 bits,
// MIC1 en el canal izquierdo, que es el que se queda micTask. Secuencia de esp_codec_dev
// (es7210_open + mic_select + start) con 30 dB de PGA, como el BSP de Waveshare.
static bool w7210(uint8_t reg, uint8_t v) {
    return lgfx::i2c::writeRegister8(I2C_PORT, 0x40, reg, v, 0, 400000).has_value();
}
static uint8_t r7210(uint8_t reg) {
    auto r = lgfx::i2c::readRegister8(I2C_PORT, 0x40, reg, 400000);
    return r.has_value() ? r.value() : 0;
}
static bool micInit() {
    bool ok = w7210(0x00, 0xFF) && w7210(0x00, 0x41) && w7210(0x01, 0x3F) && w7210(0x09, 0x30)
           && w7210(0x0A, 0x30) && w7210(0x23, 0x2A) && w7210(0x22, 0x0A) && w7210(0x20, 0x0A)
           && w7210(0x21, 0x2A);
    ok &= w7210(0x08, r7210(0x08) & ~0x01);                     // esclavo
    ok &= w7210(0x40, 0x43) && w7210(0x41, 0x70) && w7210(0x42, 0x70) && w7210(0x07, 0x20)
       && w7210(0x02, 0xC1);
    for (int i = 0; i < 4; i++) ok &= w7210(0x43 + i, r7210(0x43 + i) & ~0x10);
    ok &= w7210(0x4B, 0xFF) && w7210(0x4C, 0xFF);
    ok &= w7210(0x01, r7210(0x01) & ~0x0B) && w7210(0x4B, 0x00);   // MIC1 y MIC2
    ok &= w7210(0x43, (r7210(0x43) & 0xE0) | 0x10 | 0x0A);         // 0x0A = 30 dB
    ok &= w7210(0x44, (r7210(0x44) & 0xE0) | 0x10 | 0x0A);
    ok &= w7210(0x12, 0x00);                                       // sin TDM
    ok &= w7210(0x11, (r7210(0x11) & 0x1C) | 0x60);                // I2S normal, 16 bits
    uint8_t off = r7210(0x01);
    ok &= w7210(0x01, off) && w7210(0x06, 0x00) && w7210(0x40, 0x43) && w7210(0x47, 0x08)
       && w7210(0x48, 0x08) && w7210(0x49, 0x08) && w7210(0x4A, 0x08) && w7210(0x40, 0x43)
       && w7210(0x00, 0x71) && w7210(0x00, 0x41);
    return ok;
}
#endif

#ifdef BOARD_WATCHER
static bool watcherMicInit() {
    // ES7243E in I2S slave mode. Sequence follows Espressif's esp_codec_dev.
    constexpr uint8_t setup[][2] = {
        {0x01,0x3A}, {0x00,0x80}, {0xF9,0x00}, {0x04,0x02}, {0x04,0x01}, {0xF9,0x01},
        {0x00,0x1E}, {0x01,0x00}, {0x02,0x00}, {0x03,0x20}, {0x04,0x01}, {0x0D,0x00},
        {0x05,0x00}, {0x06,0x03}, {0x07,0x00}, {0x08,0xFF}, {0x09,0xCA}, {0x0A,0x85},
        {0x0B,0x00}, {0x0E,0xBF}, {0x0F,0x80}, {0x14,0x0C}, {0x15,0x0C}, {0x17,0x02},
        {0x18,0x26}, {0x19,0x77}, {0x1A,0xF4}, {0x1B,0x66}, {0x1C,0x44}, {0x1E,0x00},
        {0x1F,0x0C}, {0x20,0x1A}, {0x21,0x1A}, {0x00,0x80}, {0x01,0x3A}, {0x16,0x3F},
        {0x16,0x00}, {0xF9,0x00}, {0x04,0x01}, {0x17,0x01}, {0x20,0x19}, {0x21,0x19},
        {0x00,0x80}, {0x01,0x3A}, {0x16,0x3F}, {0x16,0x00},
    };
    for (const auto &reg : setup)
        if (!lgfx::i2c::writeRegister8(I2C_PORT, 0x14, reg[0], reg[1], 0, 400000).has_value())
            return false;
    return true;
}
#endif

static float levelOf(const int16_t *x, int n) {
    double acc = 0;
    for (int i = 0; i < n; i++) acc += (double)x[i] * x[i];
    float rms = sqrt(acc / n) / 32768.0f;
    float db = 20 * log10f(max(rms, 1e-5f));
    return db < -38 ? 0 : db < -24 ? 0.5f : 1;   // mismo mapeo que el simulador
}

static void flushSpeaker(int16_t *silence, size_t bytes) {
    memset(silence, 0, bytes);
    for (int k = 0; k < 6; k++) i2s.write((uint8_t *)silence, bytes);
}

static void playTask(void *) {
    static int16_t mono[256], st[512];
    bool speaker = false;
    uint32_t generation = 0;
    for (;;) {
        portENTER_CRITICAL(&mux);
        const auto nextGeneration = playGeneration;
        const size_t buffered = avail();
        const bool ended = !open_;
        portEXIT_CRITICAL(&mux);

        if (generation != nextGeneration) {
            // Vacía el DMA con el DAC silenciado antes de habilitar la voz siguiente.
            if (speaker) {
                speakerEnabled(false);
                speaker = false;
                flushSpeaker(st, sizeof(st));
            }
            generation = nextGeneration;
            continue;
        }
        if (!speaker && (buffered > RATE / 4 || (ended && buffered))) {
            speakerEnabled(true);
            speaker = true;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (!speaker || !buffered) {
            if (speaker && ended) {
                flushSpeaker(st, sizeof(st));
                speakerEnabled(false);
                speaker = false;
            }
            portENTER_CRITICAL(&mux);
            if (generation == playGeneration) {
                playing = speaker;
                mouth = 0;
            }
            portEXIT_CRITICAL(&mux);
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }

        size_t n = 0;
        portENTER_CRITICAL(&mux);
        if (generation == playGeneration) {
            n = min(sizeof(mono) / sizeof(mono[0]), avail());
            for (size_t i = 0; i < n; i++) {
                mono[i] = playBuf[rd];
                rd = (rd + 1) % PLAY_CAP;
            }
        }
        portEXIT_CRITICAL(&mux);
        if (!n) continue;

        const int gain = audioVolume();
        for (size_t i = 0; i < n; i++) st[2 * i] = st[2 * i + 1] = (int32_t)mono[i] * gain / 100;
        const float level = gain ? levelOf(mono, n) : 0;
        portENTER_CRITICAL(&mux);
        const bool current = generation == playGeneration;
        if (current) {
            mouth = level;
            playing = true;
        }
        portEXIT_CRITICAL(&mux);
        if (current) i2s.write((uint8_t *)st, n * 4);
    }
}

// diagnóstico (serie m): un segundo de micro, nivel de cada canal por separado
static volatile int testLeft = 0;
static double testSum[2];
static int32_t testPeak[2], testN = 0;

static volatile float micLevelNow = 0;
float audioMicLevel() { return micOn ? micLevelNow : 0; }

static void micTask(void *) {
#ifdef BOARD_WATCHER
    constexpr int samples = 512;
#else
    constexpr int samples = 1024;
#endif
    static int16_t st[samples * 2], mono[samples];
    for (;;) {
        const auto generation = micGeneration.load();
        size_t got = i2s.readBytes((char *)st, sizeof(st));   // siempre se lee: si no, el DMA se desborda
        int n = got / 4;
        if (testLeft > 0) {
            for (int i = 0; i < n; i++)
                for (int c = 0; c < 2; c++) {
                    int32_t v = st[2 * i + c];
                    testSum[c] += (double)v * v;
                    testPeak[c] = max(testPeak[c], abs(v));
                }
            testN += n;
            testLeft -= n;
        }
        if (!micOn || n == 0) continue;
#ifdef BOARD_WATCHER
        for (int i = 0; i < n; i++) mono[i] = st[2 * i + 1];
#else
        for (int i = 0; i < n; i++) mono[i] = st[2 * i];
#endif
        {   // pico del bloque en dB: el micro entra bajito, de -60 a -20 dBFS se reparte en 0..1
            int pk = 1;
            for (int i = 0; i < n; i++) pk = max(pk, abs((int)mono[i]));
            float db = 20.0f * log10f(pk / 32768.0f);
            micLevelNow = constrain((db + 60.0f) / 40.0f, 0.0f, 1.0f);
        }
        xSemaphoreTake(micLock, portMAX_DELAY);
        if (micOn && generation == micGeneration.load())
            xRingbufferSend(micRing, mono, n * 2, 0);
        xSemaphoreGive(micLock);
    }
}

bool audioBegin() {
#ifndef BOARD_WATCHER
    pinMode(PIN_PA_SHDN, OUTPUT);
    speakerEnabled(false);
#endif
    playBuf = (int16_t *)ps_malloc(PLAY_CAP * 2);
    micRing = xRingbufferCreateWithCaps(64 * 1024, RINGBUF_TYPE_BYTEBUF, MALLOC_CAP_SPIRAM);
    micLock = xSemaphoreCreateMutex();
    i2s.setPins(PIN_I2S_BCLK, PIN_I2S_WS, PIN_I2S_DOUT, PIN_I2S_DIN, PIN_I2S_MCLK);
    if (!playBuf || !micRing || !micLock || !i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO))
        return false;
#ifdef BOARD_175
    // el MCLK sale también por GPIO16: el PDF dice 42, pero en el foro de Spotpear el micro (ES7210)
    // solo funcionó con el 16; el ES8311 sigue en el 42
    pinMode(PIN_I2S_MCLK2, OUTPUT);
    esp_rom_gpio_connect_out_signal(PIN_I2S_MCLK2, I2S0_MCLK_OUT_IDX, false, false);
#endif
    delay(10);
    playReady = codecInit();
#ifdef BOARD_WATCHER
    micReady = watcherMicInit();
    Serial.printf("Watcher: ES8311 %s, ES7243E %s\n", playReady ? "OK" : "FAIL", micReady ? "OK" : "FAIL");
    speakerEnabled(false);
#elif defined(HAS_ES7210)
    micReady = micInit();
    if (!micReady) Serial.println("ES7210: no responde");
#else
    micReady = playReady;
#endif
    if (playReady)
        playReady = xTaskCreatePinnedToCore(playTask, "play", 4096, nullptr, 5, nullptr, 0) == pdPASS;
    if (micReady)
        micReady = xTaskCreatePinnedToCore(micTask, "mic", 4096, nullptr, 4, nullptr, 0) == pdPASS;
    return playReady && micReady;
}

static void resetPlayback(bool acceptingPcm) {
    // El llamante mantiene el mux.
    ++playGeneration;
    rd = wr = 0;
    open_ = acceptingPcm;
    playing = false;
    mouth = 0;
}

void audioOpen() {
    if (!playReady) return;
    portENTER_CRITICAL(&mux);
    resetPlayback(true);
    portEXIT_CRITICAL(&mux);
}

bool audioPush(const uint8_t *pcm, size_t n) {
    bool accepted = false;
    portENTER_CRITICAL(&mux);
    const auto generation = playGeneration;
    portEXIT_CRITICAL(&mux);
    for (size_t offset = 0; offset + 1 < n;) {
        portENTER_CRITICAL(&mux);
        if (!open_ || generation != playGeneration) {
            portEXIT_CRITICAL(&mux);
            break;
        }
        const size_t space = PLAY_CAP - 1 - avail();
        const size_t count = min(min(space, (n - offset) / 2), (size_t)256);
        for (size_t i = 0; i < count; i++) {
            int16_t sample;
            memcpy(&sample, pcm + offset, sizeof(sample));
            playBuf[wr] = sample;
            wr = (wr + 1) % PLAY_CAP;
            offset += sizeof(sample);
        }
        portEXIT_CRITICAL(&mux);
        if (!count) break;
        accepted = true;
    }
    return accepted;
}

void audioClose() {
    portENTER_CRITICAL(&mux);
    open_ = false;
    portEXIT_CRITICAL(&mux);
}

void audioStop() {
    portENTER_CRITICAL(&mux);
    resetPlayback(false);
    portEXIT_CRITICAL(&mux);
}

bool audioPlaying() {
    portENTER_CRITICAL(&mux);
    const bool active = playing || open_ || avail();
    portEXIT_CRITICAL(&mux);
    return active;
}

float audioMouth() {
    portENTER_CRITICAL(&mux);
    const float level = mouth;
    portEXIT_CRITICAL(&mux);
    return level;
}

uint8_t audioVolume() { return volume.load(); }
void audioSetVolume(uint8_t percent) { volume.store(min<uint8_t>(percent, 100)); }

void audioMic(bool on) {
    if (!micReady) return;
    xSemaphoreTake(micLock, portMAX_DELAY);
    if (on) {
        size_t sz;
        void *it;
        while ((it = xRingbufferReceiveUpTo(micRing, &sz, 0, 64 * 1024))) vRingbufferReturnItem(micRing, it);
    }
    if (micOn.load() != on) {
        ++micGeneration;
        micOn.store(on);
    }
    xSemaphoreGive(micLock);
}

size_t audioMicPop(uint8_t *dst, size_t max) {
    if (!micReady) return 0;
    size_t sz = 0;
    void *it = xRingbufferReceiveUpTo(micRing, &sz, 0, max);
    if (!it) return 0;
    if (dst) memcpy(dst, it, sz);
    vRingbufferReturnItem(micRing, it);
    return sz;
}

static void playTone(const int16_t *samples, size_t count) {
    portENTER_CRITICAL(&mux);
    resetPlayback(false);
    memcpy(playBuf, samples, count * sizeof(samples[0]));
    wr = count;
    portEXIT_CRITICAL(&mux);
}

// barrido corto al abrir (sube) y cerrar (baja) el micro; corta lo que estuviera sonando
void audioChirp(bool up) {
    if (!playReady) return;
    static int16_t *x = (int16_t *)heap_caps_malloc(RATE / 10 * 2, MALLOC_CAP_SPIRAM);
    if (!x) return;
    const int n = RATE / 10;
    float ph = 0;
    for (int i = 0; i < n; i++) {
        float t = (float)i / n, f = up ? 700 + 500 * t : 1200 - 500 * t;
        ph += 2 * PI * f / RATE;
        x[i] = sinf(ph) * 5000 * sinf(PI * t);
    }
    playTone(x, RATE / 10);
}

void audioMicTest() {
    if (!micReady) { Serial.println("Micrófono no inicializado"); return; }
    testSum[0] = testSum[1] = 0;
    testPeak[0] = testPeak[1] = 0;
    testN = 0;
    testLeft = RATE;
    const uint32_t started = millis();
    while (testLeft > 0 && millis() - started < 2000) delay(20);
    testLeft = 0;
    for (int c = 0; c < 2; c++) {
        float rms = testN ? sqrt(testSum[c] / testN) : 0;
        Serial.printf("micro %s: rms %.0f (%.1f dBFS) · pico %d\n", c ? "der" : "izq", rms,
                      20 * log10f(max(rms, 1.0f) / 32768.0f), (int)testPeak[c]);
    }
#ifdef HAS_ES7210
    Serial.print("es7210:");
    static const uint8_t regs[] = {0x00, 0x01, 0x02, 0x06, 0x07, 0x08, 0x11, 0x12, 0x40, 0x41, 0x43, 0x44, 0x47, 0x48, 0x4B, 0x4C};
    for (uint8_t r : regs) Serial.printf(" %02x=%02x", r, r7210(r));
    Serial.println();
#endif
}

void audioBeep() {
    if (!playReady) return;
    static int16_t *x = (int16_t *)heap_caps_malloc(RATE / 5 * 2, MALLOC_CAP_SPIRAM);
    if (!x) return;
    for (int i = 0; i < RATE / 5; i++) x[i] = sinf(2 * PI * 1100 * i / RATE) * 6000 * expf(-(float)i / RATE * 12);
    playTone(x, RATE / 5);
}
#else
// Placa sin códec: no suena ni escucha. El hello lo dice (has_mic/has_speaker) y el
// servidor no le manda audio.
bool audioBegin() { return false; }
void audioOpen() {}
bool audioPush(const uint8_t *, size_t) { return false; }
void audioClose() {}
void audioStop() {}
uint8_t audioVolume() { return 0; }
void audioSetVolume(uint8_t) {}
bool audioPlaying() { return false; }
float audioMouth() { return 0; }
void audioMic(bool) {}
size_t audioMicPop(uint8_t *, size_t) { return 0; }
void audioBeep() {}
void audioMicTest() {}
void audioChirp(bool) {}
#endif
