# AGENTS.md · pana-jarvis

Un asistente de voz de bolsillo: una placa ESP32-S3 con pantalla redonda (`firmware/`) que hace de interfaz de un agente de IA que corre en otra máquina (`server/`). Hablan por WebSocket según `protocol/PROTOCOL.md`. La placa solo pinta, anima, escucha y reproduce; toda la lógica está en el servidor.

## Stack

- Firmware: C++ con Arduino-ESP32 3.x (PlatformIO/pioarduino), LovyanGFX, ArduinoJson, WebSockets, WiFiManager. Placa: VIEWE Smart Ring Plus (ESP32-S3-N16R8). Detalles en `docs/hardware.md`.
- Servidor: Python 3.11+ (FastAPI, uvicorn, pydantic 2, httpx).

## Comandos

- Instalar el servidor: `python3 -m venv .venv && .venv/bin/pip install -r server/requirements.txt`
- Tests del servidor: `cd server && ../.venv/bin/python -m pytest -q`
- Compilar el firmware: `cd firmware && pio run -e ring`
- Grabar: `cd firmware && pio run -e ring -t upload`
- Captura de la pantalla: `python tools/shot.py <puerto> salida.png 20`

## Dónde está cada cosa

- `firmware/src/ui/ui175.cpp`: toda la interfaz (páginas, cartel, anillo, popup de dato, reposo, ajustes).
- `firmware/src/boardring.cpp`: energía, botón, batería y volcado al panel.
- `firmware/src/net/net.cpp`: WebSocket y protocolo. `tailnet.cpp`: Tailscale.
- `firmware/src/audio/audio.cpp`: micrófono y altavoz.
- `server/brain/`: conversación (`core.py`), agente Hermes (`hermes.py`), tareas (`avisos_hermes.py`), tablero (`tablero.py`).
- `server/voice/voz.py`: Whisper, Piper y Kokoro.

## Reglas

- Todo va en español: código, comentarios e interfaz.
- Antes de dar por bueno un cambio de interfaz, compílalo, grábalo y saca una captura con `tools/shot.py`. La captura sale del lienzo interno, no del panel: lo que se ve en el cristal lo confirma la persona.
- La RAM interna es escasa. Los búferes grandes van a la PSRAM. Con Tailscale activo quedan unos 70 KB libres.
- Un mensaje del servidor a la placa no puede pasar de 15 KB: el WebSocket corta la conexión.
- `firmware/include/secrets.h` no se sube. No pongas claves, IPs ni datos personales en el código.
- `firmware/lib/tailtiny/` es de terceros y lleva parches locales (mira `THIRD_PARTY.md`); si lo actualizas, hay que reaplicarlos.
- Explica cada cambio en lenguaje llano al terminar: qué archivo tocaste, por qué y cómo comprobarlo.
