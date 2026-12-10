# Hardware

Todo lo que el firmware sabe de la placa está en [`firmware/include/board.h`](../firmware/include/board.h) (pines, pantalla, táctil) y en [`firmware/src/boardring.cpp`](../firmware/src/boardring.cpp) (arranque, energía, botón, volcado al panel).

## VIEWE Smart Ring Plus · `ring`

Página del producto: https://viewedisplay.com/product/smart-ring-plus-esp32-ai-chatbot-1-8-inch-smart-touch-display/

ESP32-S3-N16R8: 16 MB de flash y 8 MB de PSRAM.

| Parte | Chip | Conexión |
|---|---|---|
| Pantalla | ST77916, LCD redonda 1,8″ de 360×360, retroiluminada | QSPI |
| Táctil | CST816 (0x15) | I2C SDA 8 / SCL 9, INT 41, RST 40 |
| Audio | ES8311 (0x18), micrófono y altavoz · amplificador NS4150B | I2S: MCLK 48, BCLK 21, WS 17, DOUT 16, DIN 18 · PA en GPIO 45 (alto = suena) |
| Energía y botón | AXP2101 (0x34) | mismo I2C |
| Movimiento | QMI8658 (0x6B) | despierta la pantalla al moverla |

Cosas que costó averiguar:

- **El botón físico no va a ningún GPIO.** Es la tecla de encendido del AXP2101: se lee por I2C en el registro de interrupciones `0x49` (bit 1 = pulsado, bit 0 = soltado), con las interrupciones habilitadas en `0x41`. Mira `ringKeyDown()`.
- **Batería:** porcentaje en `0xA4`; USB presente en el bit 5 de `0x00`; cargando si los bits 6:5 de `0x01` valen `01`. Mira `ringBattery()`.
- **Apagado por software:** bit 0 del registro `0x10` (`ringPowerOff()`). GPIO 47 apaga la placa si se mantiene alto unos 3,5 s: el firmware no lo toca.
- **La interfaz se dibuja a 466×466** y `LGFX::flushRaw()` la reduce a 360 con un reescalado bilineal, por franjas de 16 filas enviadas con DMA. Es lo más caro de cada cuadro; el borde animado se reescala en el segundo núcleo.
- **RAM interna:** es el recurso escaso. Los búferes grandes (lienzo, avatar, tonos) van a la PSRAM con `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`.
- **Abrir el puerto serie reinicia la placa.** Espera unos 15 s antes de mandarle comandos.

## Añadir una placa

1. Añade un bloque `#elif defined(BOARD_TUPLACA)` en `board.h` con sus pines y su clase `LGFX`.
2. Crea su `boardtuplaca.cpp` con el arranque (energía, pantalla, táctil).
3. Añade un entorno en `platformio.ini` con su `-DBOARD_TUPLACA`.
4. Compila, graba y saca una captura con `tools/shot.py` antes de dar nada por bueno.

En [`PROMPTS.md`](../PROMPTS.md) está el prompt con el que se hizo esta adaptación.
