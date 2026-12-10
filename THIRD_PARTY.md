# Licencias de terceros

| Qué | Dónde | Licencia |
|---|---|---|
| [Hanken Grotesk](https://github.com/marcologous/hanken-grotesk) | `tools/fonts/HankenGrotesk.ttf` y las fuentes VLW generadas en `firmware/include/fonts/` | SIL Open Font License 1.1 ([texto](tools/fonts/OFL-HankenGrotesk.txt)) |
| [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) | `tools/fonts/JetBrainsMono-Medium.ttf` y `firmware/include/fonts/t43mono.h`, `t72mono.h` | SIL Open Font License 1.1 ([texto](tools/fonts/OFL-JetBrainsMono.txt)) |
| [LovyanGFX](https://github.com/lovyan03/LovyanGFX) | dependencia de PlatformIO | FreeBSD (2-clause BSD) |
| [ArduinoJson](https://github.com/bblanchon/ArduinoJson) | dependencia de PlatformIO | MIT |
| [arduinoWebSockets](https://github.com/Links2004/arduinoWebSockets) | dependencia de PlatformIO | LGPL-2.1 |
| [WiFiManager](https://github.com/tzapu/WiFiManager) | dependencia de PlatformIO | MIT |
| Secuencias de arranque de los paneles | `firmware/include/board.h`, `firmware/include/ring_init.h` | tomadas de los BSP oficiales de Waveshare (`waveshare/esp32_s3_touch_amoled_1_75`, `waveshare/esp32_p4_wifi6_touch_lcd_xc`) |
| [TailTiny](https://github.com/tozes/tailtiny) 3.0.2 | `firmware/lib/tailtiny/` | MIT ([texto](firmware/lib/tailtiny/LICENSE)). Lleva parches locales: cambio de ruta sin renegociar (`wireguardif_switch_endpoint`), reintento del saludo con el equipo prioritario, preferencia por la ruta de la LAN y `ML_ONLY_PRIORITY_PEER` para añadir solo el equipo del servidor |
| Secuencia de arranque del ST77916 de la VIEWE Smart Ring Plus | `firmware/include/ring_init.h` | tomada del BSP oficial de VIEWE (`viewesmart/smartring_plus`) |
| [Kokoro](https://github.com/thewh1teagle/kokoro-onnx) | se instala aparte (opcional) | ver el proyecto |
| Piper, whisper.cpp, Hermes Agent | se instalan aparte | ver cada proyecto |

El avatar de ejemplo («Pana», el robot) se dibuja por código en `tools/demo_avatar.py` y es parte de este repositorio (MIT).
