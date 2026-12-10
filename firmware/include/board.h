#pragma once
#define LGFX_USE_V1
#include <LovyanGFX.hpp>

#ifdef BOARD_WATCHER
#include "watcher_board.h"
#elif defined(BOARD_43)
// Hosyond 4.3" (LCDWIKI ES3C43P): RGB 800x480 ST7265 y táctil GT911, en horizontal.
// Sin altavoz ni códec. Pines y tiempos probados en ~/yt-gadget/placa (board43.cpp).
//
// La imagen va por esp_lcd con UN búfer de pantalla en PSRAM, leído con bounce buffers en
// SRAM (con Panel_RGB de LovyanGFX temblaba). La UI pinta en sprites y blit() copia solo
// la zona que cambió, justo después del vsync.
#define HAS_AUDIO 0
#define PIN_I2C_SDA 19
#define PIN_I2C_SCL 20
#define I2C_PORT 0
#define PIN_BL 2

class LGFX {
public:
    static const int WIDTH = 800, HEIGHT = 480;
    bool init();
    void setBrightness(uint8_t v);
    bool getTouch(lgfx::touch_point_t *tp);
    // copia un sprite (RGB565 big-endian, el formato de LGFX_Sprite) a la pantalla en (x, y);
    // con sw/sh > 0 solo el trozo (sx, sy, sw, sh) del sprite
    void blit(LGFX_Sprite &s, int x, int y, int sx = 0, int sy = 0, int sw = 0, int sh = 0);
    const uint16_t *frameBuffer();      // RGB565 en orden nativo (capturas)

private:
    lgfx::Touch_GT911 _touch;
    bool _touchOk = false;
};

#elif defined(BOARD_175)
// Waveshare ESP32-S3-Touch-AMOLED-1.75: redonda 466x466, CO5300 por QSPI, táctil CST9217,
// ES8311 (altavoz) + ES7210 (dos micros), AXP2101. Pines y secuencia de arranque del BSP oficial
// waveshare/esp32_s3_touch_amoled_1_75 3.0.1 (y ~/TamaPoke/pin_config.h, probado en la placa).
// Los rieles del AXP2101 se quedan como vienen: DCDC1 y ALDO1 (códecs) ya salen encendidos.
#define HAS_AUDIO 1
#define HAS_ES7210 1

#define PIN_I2C_SDA 15      // compartido: CST9217 (0x5A), ES8311 (0x18), ES7210 (0x40), AXP2101, RTC
#define PIN_I2C_SCL 14
#define I2C_PORT 0
#define PIN_TP_INT 11
#define PIN_TP_RST 40

#define PIN_I2S_MCLK 42
#define PIN_I2S_MCLK2 16     // copia del MCLK para el ES7210 (ver audio.cpp)
#define PIN_I2S_BCLK 9
#define PIN_I2S_WS 45
#define PIN_I2S_DOUT 8      // al ES8311
#define PIN_I2S_DIN 10      // del ES7210
#define PIN_PA_SHDN 46      // aquí es enable: en ALTO suena (PA_ON)
#define PA_ON HIGH

// El CO5300 de esta placa: 480 columnas con 6 de margen y la secuencia de arranque del BSP
struct Panel_CO5300_175 : public lgfx::Panel_CO5300 {
    const uint8_t *getInitCommands(uint8_t listno) const override {
        static constexpr uint8_t list0[] = {
            0xFE, 1, 0x20,
            0x19, 1, 0x10,
            0x1C, 1, 0xA0,
            0xFE, 1, 0x00,
            0xC4, 1, 0x80,
            0x3A, 1, 0x55,
            0x35, 1, 0x00,
            0x53, 1, 0x20,
            0x51, 1, 0xFF,
            0x63, 1, 0xFF,
            0x2A, 4, 0x00, 0x06, 0x01, 0xD7,
            0x2B, 4, 0x00, 0x00, 0x01, 0xD1,
            0x11, 0x80, 0,
            0x29, 0x80, 0,
            0xff, 0xff,
        };
        return listno == 0 ? list0 : nullptr;
    }
};

class LGFX : public lgfx::LGFX_Device {
    Panel_CO5300_175 _panel;
    lgfx::Bus_SPI _bus;
    bool _touchOk = false;
    volatile bool _down = false;

public:
    static const int WIDTH = 466, HEIGHT = 466;
    LGFX() {
        auto b = _bus.config();
        b.spi_host = SPI2_HOST;
        b.spi_mode = 0;
        b.freq_write = 80000000;
        b.freq_read = 20000000;
        b.spi_3wire = true;
        b.use_lock = true;
        b.dma_channel = SPI_DMA_CH_AUTO;
        b.pin_sclk = 38;
        b.pin_io0 = 4;
        b.pin_io1 = 5;
        b.pin_io2 = 6;
        b.pin_io3 = 7;
        _bus.config(b);
        _panel.setBus(&_bus);

        auto p = _panel.config();
        p.pin_cs = 12;
        p.pin_rst = 39;
        p.pin_busy = -1;
        p.panel_width = WIDTH;
        p.panel_height = HEIGHT;
        p.memory_width = 480;
        p.memory_height = HEIGHT;
        p.offset_x = 6;
        p.offset_y = 0;
        p.readable = false;
        p.bus_shared = false;
        _panel.config(p);
        setPanel(&_panel);
    }
    bool init();                                   // pantalla + I2C + táctil (board175.cpp)
    bool getTouch(lgfx::touch_point_t *tp);        // CST9217 leído a mano: LovyanGFX no lo trae
    // copia el trozo (x, y, w, h) del sprite de pantalla completa, alineado a pares como pide el CO5300
    void flush(LGFX_Sprite &s, int x, int y, int w, int h);
};
bool imuBegin();        // QMI8658 (0x6B): solo acelerómetro, ±4 g
bool imuMoved();        // ¿se movió desde la última lectura? (levantarla, girarla)

#elif defined(BOARD_RING)
// VIEWE Smart Ring Plus (V2): redonda 1,8" 360x360, ST77916 por QSPI, táctil CST816 (0x15),
// ES8311 (altavoz y micro), AXP2101 (0x34), QMI8658 (0x6B). Pines del BSP oficial
// viewesmart/smartring_plus 1.1.2 (board_config.h). GPIO47 apaga la placa si se sube ~3,5 s: no se toca.
// La UI redonda está dibujada a 466x466 (ui175.cpp): se pinta en ese lienzo y flush() lo reduce a 360.
#include "ring_init.h"
#define HAS_AUDIO 1

#define PIN_I2C_SDA 8       // compartido: CST816, ES8311 (0x18), AXP2101, QMI8658
#define PIN_I2C_SCL 9
#define I2C_PORT 0
#define PIN_TP_INT 41
#define PIN_TP_RST 40

#define PIN_I2S_MCLK 48
#define PIN_I2S_BCLK 21
#define PIN_I2S_WS 17
#define PIN_I2S_DOUT 16
#define PIN_I2S_DIN 18
#define PIN_PA_SHDN 45      // enable del NS4150B: en ALTO suena
#define PA_ON HIGH

struct Panel_ST77916_Ring : public lgfx::Panel_ST77916 {
    const uint8_t *getInitCommands(uint8_t listno) const override { return listno == 0 ? RING_ST77916_INIT : nullptr; }
};

class LGFX : public lgfx::LGFX_Device {
    Panel_ST77916_Ring _panel;
    lgfx::Bus_SPI _bus;
    lgfx::Light_PWM _light;
    bool _touchOk = false;
    volatile bool _down = false;

public:
    static const int WIDTH = 466, HEIGHT = 466;    // lienzo de la UI
    static const int PW = 360, PH = 360;           // píxeles reales
    LGFX() {
        auto b = _bus.config();
        b.spi_host = SPI2_HOST;
        b.spi_mode = 0;
        b.freq_write = 40000000;
        b.freq_read = 16000000;
        b.spi_3wire = true;
        b.use_lock = true;
        b.dma_channel = SPI_DMA_CH_AUTO;
        b.pin_sclk = 10;
        b.pin_io0 = 12;
        b.pin_io1 = 13;
        b.pin_io2 = 15;
        b.pin_io3 = 14;
        _bus.config(b);
        _panel.setBus(&_bus);

        auto p = _panel.config();
        p.pin_cs = 11;
        p.pin_rst = 39;
        p.pin_busy = -1;
        p.panel_width = PW;
        p.panel_height = PH;
        p.memory_width = PW;
        p.memory_height = PH;
        p.readable = false;
        p.invert = true;            // la secuencia del BSP acaba en 0x21
        p.rgb_order = true;         // MADCTL 0x00 en el BSP
        p.bus_shared = false;
        _panel.config(p);

        auto l = _light.config();
        l.pin_bl = 46;
        l.invert = false;
        l.freq = 4000;
        l.pwm_channel = 7;
        _light.config(l);
        _panel.setLight(&_light);
        setPanel(&_panel);
    }
    bool init();                                   // rieles + pantalla + táctil (boardring.cpp)
    bool getTouch(lgfx::touch_point_t *tp);        // CST816 leído a mano, en coordenadas del lienzo
    // reduce el trozo (x, y, w, h) del lienzo de 466 a los 360 del panel (bilineal) y lo manda
    void flush(LGFX_Sprite &s, int x, int y, int w, int h);
    void flushRaw(const uint16_t *src, int x, int y, int w, int h);   // lo mismo desde un búfer suelto (otra tarea)
};
bool imuBegin();
bool imuMoved();

#elif defined(BOARD_P4)
#include <lgfx/v1/platforms/esp32p4/Bus_DSI.hpp>
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>
// Waveshare ESP32-P4-WIFI6-Touch-LCD-4C: redonda 720x720 por MIPI-DSI (JD9365, 2 carriles),
// táctil GT911, ES8311 + ES7210 y Wi-Fi por el ESP32-C6 (esp_hosted, pines por defecto del core).
// Pines, tiempos y secuencia del perfil ws-p4-touch-lcd-4c de ~/hermes-gadget-p4, probado en la placa.
//
// UI propia a 720 nativos (ui720.cpp): pinta en un sprite de pantalla completa y flush() copia con el
// PPA (que de paso da la vuelta a los bytes) solo lo que cambió al framebuffer que escanea el DPI.
// Copiarlo entero en cada cuadro le quitaba al DPI su ancho de PSRAM: rayas y fondo que palpitaba.
#define HAS_AUDIO 1
#define HAS_ES7210 1

#define PIN_I2C_SDA 7       // compartido: GT911 (0x5D), ES8311 (0x18), ES7210 (0x40)
#define PIN_I2C_SCL 8
#define I2C_PORT 0
#define PIN_LCD_RST 27
#define PIN_LCD_BL 26       // PWM, invertido
#define PIN_LCD_BL_EN 33    // habilita el elevador de tensión de los LED, activo en alto

#define PIN_I2S_MCLK 13     // los dos códecs
#define PIN_I2S_BCLK 12
#define PIN_I2S_WS 10
#define PIN_I2S_DOUT 9      // al ES8311
#define PIN_I2S_DIN 11      // del ES7210
#define PIN_PA_SHDN 53      // enable del amplificador: en ALTO suena
#define PA_ON HIGH

struct Panel_JD9365_4C : public lgfx::Panel_DSI {
    esp_lcd_panel_handle_t dpi() const { return _disp_panel_handle; }
protected:
    const uint8_t *getInitParams(size_t listno) const override;   // boardp4.cpp
    size_t getInitDelay(size_t listno) const override { return listno == 0 ? 120 : listno == 1 ? 20 : 0; }
};

// Luz de la 4C (activa en bajo). Con el Light_PWM de LovyanGFX a 5 kHz el brillo palpitaba ~1 vez por
// segundo (29 oct; con el pin fijo no). Al 100 % y apagada: pin fijo, sin PWM; en medio, PWM a 20 kHz
class Light_P4 : public lgfx::ILight {
public:
    bool init(uint8_t brightness) override;
    void setBrightness(uint8_t brightness) override;
    void firstFrameReady();
    void logState() const;
private:
    void applyBrightness();
    uint8_t _brightness = 0;
    bool _pwm = false;
    bool _frameReady = false;
};

class LGFX : public lgfx::LGFX_Device {
    lgfx::Bus_DSI _bus;
    Panel_JD9365_4C _panel;
    Light_P4 _light;
    lgfx::Touch_GT911 _touch;

public:
    static const int PHYS = 720;
    static const int WIDTH = PHYS, HEIGHT = PHYS;
    LGFX() {
        auto b = _bus.config();
        b.bus_id = 0;
        b.lane_num = 2;
        b.lane_mbps = 1500;
        b.ldo_chan_id = 3;
        b.ldo_voltage_mv = 2500;
        _bus.config(b);

        auto d = _panel.config_detail();
        // 80 MHz (lo del BSP) = 131 Hz y ~136 MB/s de PSRAM solo para escanear: rayas verticales y palpito
        // al pintar (29 oct). 40 MHz = 66 Hz
        d.dpi_freq_mhz = 40;
        d.hsync_pulse_width = 20;
        d.hsync_back_porch = 20;
        d.hsync_front_porch = 40;
        d.vsync_pulse_width = 4;
        d.vsync_back_porch = 12;
        d.vsync_front_porch = 24;
        _panel.config_detail(d);
        auto p = _panel.config();
        p.panel_width = p.memory_width = PHYS;
        p.panel_height = p.memory_height = PHYS;
        p.offset_x = p.offset_y = 0;
        p.readable = true;
        p.rgb_order = true;
        p.bus_shared = false;
        p.pin_cs = -1;
        p.pin_rst = -1;              // el reset lo da init() a mano
        _panel.config(p);
        _panel.setBus(&_bus);

        _panel.setLight(&_light);

        auto t = _touch.config();
        t.x_min = 0; t.x_max = PHYS - 1;
        t.y_min = 0; t.y_max = PHYS - 1;
        t.pin_int = -1;
        t.pin_rst = -1;
        t.bus_shared = true;
        t.i2c_port = I2C_PORT;
        t.i2c_addr = 0x5D;
        t.pin_sda = PIN_I2C_SDA;
        t.pin_scl = PIN_I2C_SCL;
        t.freq = 400000;
        _touch.config(t);
        _panel.setTouch(&_touch);
        setPanel(&_panel);
    }
    bool init();                                   // reset del panel, DSI, PPA y táctil (boardp4.cpp)
    bool getTouch(lgfx::touch_point_t *tp);
    void present(LGFX_Sprite &s);                  // el sprite de 720x720 entero a la pantalla
    bool dcs(uint8_t cmd, uint8_t v) { return _bus.writeParams(cmd, &v, 1); }   // un registro del JD9365
    bool flush(LGFX_Sprite &s, int x, int y, int w, int h);   // solo ese trozo
    void logBacklight() const { _light.logState(); }
};
inline bool imuBegin() { return false; }   // la 4C no trae acelerómetro
inline bool imuMoved() { return false; }

#else
// Hosyond 2.8" (LCDWIKI ES3C28P). Pines sacados del port de Muse
// (~/muse-gadget/esp32/components/muse/boards/board_lcdwiki_es3c28p.c).
#define HAS_AUDIO 1

#define PIN_I2C_SDA 16      // compartido: táctil FT6336G (0x38) y códec ES8311 (0x18)
#define PIN_I2C_SCL 15
#define I2C_PORT 0

#define PIN_I2S_MCLK 4
#define PIN_I2S_BCLK 5
#define PIN_I2S_WS 7
#define PIN_I2S_DOUT 8
#define PIN_I2S_DIN 6
#define PIN_PA_SHDN 1       // amplificador FM8002E: en bajo suena
#define PA_ON LOW

class LGFX : public lgfx::LGFX_Device {
    lgfx::Panel_ILI9341 _panel;
    lgfx::Bus_SPI _bus;
    lgfx::Light_PWM _light;
    lgfx::Touch_FT5x06 _touch;

public:
    LGFX() {
        auto b = _bus.config();
        b.spi_host = SPI2_HOST;
        b.spi_mode = 0;
        b.freq_write = 80000000;   // pines IOMUX de SPI2: aguanta 80 MHz; si hay basura, volver a 40
        b.freq_read = 16000000;
        b.spi_3wire = false;
        b.use_lock = true;
        b.dma_channel = SPI_DMA_CH_AUTO;
        b.pin_sclk = 12;
        b.pin_mosi = 11;
        b.pin_miso = 13;
        b.pin_dc = 46;
        _bus.config(b);
        _panel.setBus(&_bus);

        auto p = _panel.config();
        p.pin_cs = 10;
        p.pin_rst = -1;             // el reset del panel es el EN del chip
        p.pin_busy = -1;
        p.panel_width = 240;
        p.panel_height = 320;
        p.readable = true;
        p.invert = true;            // IPS ILI9341V
        p.rgb_order = false;        // BGR
        p.bus_shared = false;
        _panel.config(p);

        auto l = _light.config();
        l.pin_bl = 45;
        l.invert = false;
        l.freq = 20000;
        l.pwm_channel = 7;
        _light.config(l);
        _panel.setLight(&_light);

        auto t = _touch.config();
        // en vertical (rotación 0) el táctil va girado 180° respecto al panel: ejes invertidos
        // (medido tocando las 4 esquinas el 16 oct 2026)
        t.x_min = 239; t.x_max = 0;
        t.y_min = 319; t.y_max = 0;
        t.pin_int = 17;
        t.pin_rst = 18;
        t.bus_shared = false;
        t.i2c_port = I2C_PORT;
        t.i2c_addr = 0x38;
        t.pin_sda = PIN_I2C_SDA;
        t.pin_scl = PIN_I2C_SCL;
        t.freq = 400000;
        _touch.config(t);
        _panel.setTouch(&_touch);

        setPanel(&_panel);
    }
};
#endif
