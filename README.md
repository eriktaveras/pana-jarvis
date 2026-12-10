<div align="center">

# Pana Jarvis

**Un «Jarvis» de bolsillo: una pantalla redonda con ESP32 para hablar con tu propio agente de IA.**

Mantén pulsado el botón, habla, y tu agente ([Hermes Agent](https://github.com/NousResearch/hermes-agent) o cualquier LLM compatible con OpenAI) te contesta en voz alta mientras ves en la pantalla lo que está haciendo.

[![Licencia MIT](https://img.shields.io/badge/licencia-MIT-40E0C0)](LICENSE)
[![PlatformIO](https://img.shields.io/badge/PlatformIO-Arduino%20ESP32-F5822A?logo=platformio&logoColor=white)](firmware/platformio.ini)
[![ESP32-S3](https://img.shields.io/badge/ESP32-S3-E7352C?logo=espressif&logoColor=white)](docs/hardware.md)
[![Python 3.11+](https://img.shields.io/badge/servidor-Python%203.11%2B-3776AB?logo=python&logoColor=white)](server/requirements.txt)

<br><br>

<img src="docs/img/placa-en-mano.gif" alt="La placa en la mano: Pana habla, lee, ejecuta y enseña el homelab" width="340">

<sub>La placa real en uso: hablando, leyendo, ejecutando y la página de homelab.</sub>

**[Guía paso a paso](https://comunidad.eriktaveras.com/resources/tu-jarvis-de-bolsillo-pana-esp32-hermes/)** · **[Prompts para Codex](PROMPTS.md)** · **[La placa](https://viewedisplay.com/product/smart-ring-plus-esp32-ai-chatbot-1-8-inch-smart-touch-display/)** · **[Hardware y pines](docs/hardware.md)** · **[Vídeo](https://www.instagram.com/reel/DgwO5ODuwDx/)**

</div>

---

## Qué es

El proyecto tiene dos partes, y conviene tenerlo claro desde el principio: **el agente no corre dentro de la pantallita**.

- **La placa** (`firmware/`): una ESP32-S3 con pantalla redonda táctil, micrófono, altavoz y batería. Es la interfaz: pinta, anima, escucha y reproduce.
- **El cerebro** (`server/`): un servidor en Python que corre en tu ordenador o en tu homelab. Recibe tu voz, la transcribe, se la pasa a tu agente, convierte la respuesta en voz y le manda a la placa lo que tiene que enseñar.

Entre los dos hablan un protocolo sencillo por WebSocket ([`protocol/PROTOCOL.md`](protocol/PROTOCOL.md)).

Es un derivado de [Pana](https://github.com/eriktaveras/pana-companion), adaptado a una placa de bolsillo con batería y pensado para aprender modificándolo con un asistente de código (Codex, Claude Code o el que uses): mira [`PROMPTS.md`](PROMPTS.md).

## Lo que hace

- **Pulsar para hablar:** mantén el botón físico (o el dedo sobre la cara), habla y suelta. Un clic mientras habla lo calla; un clic en reposo cambia de página.
- **El agente trabajando, en vivo:** la cara cambia según lo que hace (pensar, buscar, leer, escribir, ejecutar) y el cartel dice qué herramienta usa y cuánto lleva.
- **Popup de dato:** cuando la respuesta trae una cifra, una fecha o un nombre importante, sale una tarjeta con el dato en grande.
- **Permisos:** nada externo se ejecuta sin que toques *Permitir* en la pantalla.
- **Páginas:** cara · consola · tareas en curso del agente · homelab (CPU, memoria, temperatura, servicios) · ajustes (volumen, brillo, reposo, Tailscale, apagar).
- **Reposo que ahorra batería:** a los 30 s pasa a un reloj con la luz al mínimo; a batería, se apaga a los 2,5 min. Tocarla, moverla o el botón la despiertan.
- **Fuera de casa (opcional):** con [TailTiny](firmware/lib/tailtiny) la placa entra a tu red de Tailscale y habla con el cerebro desde cualquier WiFi, también el hotspot del móvil.

## Así se ve

<table>
<tr>
<td align="center" width="25%"><img src="docs/img/mano-escribiendo.gif" alt="El agente trabajando" width="200"><br><b>El agente trabajando</b><br><sub>La cara y el cartel dicen qué hace ahora</sub></td>
<td align="center" width="25%"><img src="docs/img/mano-consola.gif" alt="Consola" width="200"><br><b>Consola</b><br><sub>Cada herramienta que usa, con su tiempo</sub></td>
<td align="center" width="25%"><img src="docs/img/mano-tareas-homelab.gif" alt="Tareas y homelab" width="200"><br><b>Tareas y homelab</b><br><sub>Desliza para pasar de una página a otra</sub></td>
<td align="center" width="25%"><img src="docs/img/mano-ajustes.gif" alt="Ajustes con Tailscale" width="200"><br><b>Ajustes</b><br><sub>Conectada por Tailscale, con su IP de tailnet</sub></td>
</tr>
</table>

<sub>Grabado con la placa real en la mano.</sub>

<p align="center">
<img src="docs/img/pantallas.gif" alt="Recorrido por las pantallas de Pana" width="300">
</p>

<table>
<tr>
<td align="center" width="25%"><img src="docs/img/01-cara.png" alt="Cara" width="180"><br><b>Cara</b><br><sub>Lo que hace el agente y cuánto lleva</sub></td>
<td align="center" width="25%"><img src="docs/img/02-escucha.png" alt="Te escucho" width="180"><br><b>Te escucho</b><br><sub>Borde y barras que siguen tu voz</sub></td>
<td align="center" width="25%"><img src="docs/img/03-trabaja.png" alt="Trabajando" width="180"><br><b>Trabajando</b><br><sub>El color del borde dice el estado</sub></td>
<td align="center" width="25%"><img src="docs/img/04-popup-dato.png" alt="Popup de dato" width="180"><br><b>Popup de dato</b><br><sub>La cifra importante, en grande</sub></td>
</tr>
<tr>
<td align="center" width="25%"><img src="docs/img/05-tareas.png" alt="Tareas" width="180"><br><b>Tareas</b><br><sub>Lo que el agente hace ahora y lo último que terminó</sub></td>
<td align="center" width="25%"><img src="docs/img/06-homelab.png" alt="Homelab" width="180"><br><b>Homelab</b><br><sub>CPU, memoria, temperatura y servicios</sub></td>
<td align="center" width="25%"><img src="docs/img/07-ajustes-tailscale.png" alt="Ajustes" width="180"><br><b>Ajustes</b><br><sub>Volumen, brillo, reposo, Tailscale y apagar</sub></td>
<td align="center" width="25%"><img src="docs/img/08-reposo.png" alt="Reposo" width="180"><br><b>Reposo</b><br><sub>Reloj con la luz al mínimo y la batería</sub></td>
</tr>
</table>

<sub>Capturas del lienzo interno de la placa, sacadas con <code>tools/shot.py</code>. La cara de las capturas es un avatar propio; el repo trae uno de ejemplo que cambias con <code>tools/make_avatar.py</code>.</sub>

<p align="center">
<img src="docs/img/hablando.jpg" alt="Hablándole a la placa" width="420">
</p>

## El hardware

| Pieza | Para qué |
|---|---|
| **[VIEWE Smart Ring Plus](https://viewedisplay.com/product/smart-ring-plus-esp32-ai-chatbot-1-8-inch-smart-touch-display/)** (ESP32-S3-N16R8, LCD redonda 1,8″ de 360×360, táctil, micrófono, altavoz, batería) | La interfaz |
| Un ordenador siempre encendido en tu red (mini PC, homelab, un portátil) | El cerebro: servidor, voz y agente |
| Cable USB-C de datos | Grabar el firmware |

Los pines, el chip de energía y cómo adaptarlo a otra placa están en [`docs/hardware.md`](docs/hardware.md).

## Cómo funciona

<p align="center">
<img src="docs/img/flujo.svg" alt="La placa manda tu voz al cerebro, el cerebro habla con tu agente y devuelve la respuesta hablada" width="900">
</p>

<details>
<summary>El mismo flujo, pieza a pieza</summary>

```mermaid
flowchart LR
    subgraph placa["Placa ESP32-S3 (firmware/)"]
        BTN["Botón / táctil"]
        MIC["Micrófono"]
        UI["Pantalla redonda"]
        SPK["Altavoz"]
    end
    subgraph servidor["Tu máquina (server/)"]
        HUB["Hub WebSocket<br/>FastAPI :8770"]
        STT["Whisper<br/>voz a texto"]
        TTS["Piper o Kokoro<br/>texto a voz"]
    end
    AGENT["Tu agente<br/>(Hermes o un LLM local)"]

    BTN -- "pulsar para hablar" --> MIC
    MIC -- "audio 16 kHz" --> HUB
    HUB --> STT --> AGENT
    AGENT -- "texto, herramientas, permisos" --> HUB
    HUB --> TTS -- "voz" --> SPK
    HUB -- "estado, tareas, datos" --> UI
```

</details>

La placa llega al servidor por la WiFi de casa o, si activas el interruptor de ajustes, por Tailscale.

## Empezar

Necesitas la placa, un cable USB-C de datos, [PlatformIO](https://platformio.org/install), Python 3.11+ y la máquina que hará de cerebro (Linux o macOS).

### 1 · El cerebro

```bash
git clone https://github.com/eriktaveras/pana-jarvis && cd pana-jarvis
python3 -m venv .venv && source .venv/bin/activate
pip install -r server/requirements.txt
cp .env.example .env          # y ajústalo: zona horaria, tu nombre, dónde está tu agente…
```

- **Voz a texto:** levanta un [whisper.cpp server](https://github.com/ggml-org/whisper.cpp/tree/master/examples/server) en `:8771` (`STT_URL`).
- **Texto a voz:** descarga una voz de [Piper](https://github.com/rhasspy/piper/blob/master/VOICES.md) en `server/voices/` y ponla en `PIPER_MODEL`. Si prefieres [Kokoro](https://github.com/thewh1teagle/kokoro-onnx), instala `kokoro-onnx`, deja `kokoro-v1.0.onnx` y `voices-v1.0.bin` en `server/voices/kokoro/` y pon `TTS_ENGINE=kokoro`.
- **El agente:** con Hermes Agent, activa su API server (compatible con OpenAI, `:8642`) y guarda su clave en el archivo de `HERMES_API_KEY_FILE`. Sin Hermes, pon `COMPANION_BRAIN=local` y apunta `LLM_CHAT_URL` a tu llama-server u otra API compatible.

```bash
cd server && python main.py           # http://localhost:8770 abre un simulador web
```

Para dejarlo como servicio hay un ejemplo de systemd en [`deploy/pana.service`](deploy/pana.service).

### 2 · La placa

```bash
cd firmware
cp include/secrets.example.h include/secrets.h    # tu WiFi y la IP del cerebro
pio run -e ring -t upload
```

Si el WiFi falla, la placa abre una red llamada **`Pana-Setup`** para configurarlo desde el móvil.

### 3 · Tailscale (opcional)

1. En la consola de Tailscale, genera una clave de autenticación de un solo uso.
2. Con la placa por USB, abre el monitor serie (`pio device monitor`) y escribe `ts key <tu-clave>` y luego `ts host <IP de tailnet del cerebro>`.
3. Enciende el interruptor de Tailscale en la página de ajustes (o escribe `ts on`).

<p align="center">
<img src="docs/img/tailscale.gif" alt="El interruptor de Tailscale: de WiFi local a buscando y a Tailscale" width="300"><br>
<sub>El cartel de arriba pasa de «WiFi local» a «buscando…» y a «Tailscale».</sub>
</p>

TailTiny es código de terceros que corre dentro de tu tailnet: usa una clave con una etiqueta restringida a la máquina del cerebro. En esta placa la memoria solo da para hablar con un equipo del tailnet, el del servidor.

### 4 · Ver lo que el agente hace en otros canales (opcional)

Copia [`hermes-plugin/companion`](hermes-plugin/companion) a `~/.hermes/plugins/` y reinicia Hermes. Lo que le pidas por Telegram, la terminal o el dashboard aparecerá en la página de tareas.

## Constrúyelo con un asistente de código

No hace falta que escribas el firmware a mano. [`PROMPTS.md`](PROMPTS.md) trae los prompts con los que se fue construyendo y adaptando el proyecto, en orden, y cómo pedirle al asistente que te explique cada cambio para aprender mientras lo haces. [`AGENTS.md`](AGENTS.md) le cuenta al asistente cómo está organizado el repo.

Con honestidad: no sale a la primera. Adaptar el firmware a esta placa llevó varias sesiones de depuración (el táctil, el botón, la memoria con Tailscale). Los prompts incluyen cómo se resolvió cada tropiezo.

## Estructura

```
firmware/            la placa (PlatformIO, Arduino-ESP32 3.x + LovyanGFX)
  include/board.h      pines y pantalla
  src/boardring.cpp    arranque de la placa: energía, pantalla, táctil, botón
  src/ui/ui175.cpp     toda la interfaz
  src/net/             WebSocket, protocolo y Tailscale
  src/audio/           micrófono y altavoz
  src/character/       el avatar (generado por tools/make_avatar.py)
  lib/tailtiny/        cliente de Tailscale para ESP32 (terceros, MIT)
server/              el cerebro (FastAPI)
  brain/               conversación, agente, tareas, tablero
  voice/               Whisper, Piper y Kokoro
protocol/PROTOCOL.md el contrato entre placa y cerebro
hermes-plugin/       plugin para que Hermes avise a la placa desde cualquier canal
tools/               avatar, fuentes y capturas de pantalla
```

## Comandos por el puerto serie

Abre el monitor a 115200 (`pio device monitor`) y escribe:

| Comando | Qué hace |
|---|---|
| `s` | Captura de pantalla (`python tools/shot.py <puerto> salida.png 20`) |
| `g` | Página siguiente |
| `v` | Pulsar para hablar sin tocar la placa |
| `a` | Entrar ya en reposo |
| `ip` + Enter | Mostrar las IP de la placa en WiFi y Tailscale |
| `ts` · `ts on` · `ts off` | Estado de Tailscale · encender · apagar |
| `ts key <clave>` · `ts host <ip>` | Guardar la clave y la IP de tailnet del cerebro |
| `zbat` | Batería |
| `zfps` | Cuadros por segundo y coste de cada cuadro |

## Límites que conviene saber

- **Memoria:** la placa tiene poca RAM interna. Bluetooth, WiFi y Tailscale no caben a la vez; este firmware no lleva Bluetooth.
- **Mensajes:** el WebSocket de la placa corta la conexión con mensajes de más de 15 KB. Si añades datos al tablero, vigila el tamaño.
- **Cuadros:** la interfaz se dibuja a 466 px y se reduce a los 360 del panel; la cara va a unos 25 cuadros por segundo.
- **Nube:** la transcripción y la voz son locales. Si tu agente usa un modelo en la nube, la conversación pasa por ahí.

## Créditos y licencias

MIT (ver [`LICENSE`](LICENSE)). Lo de terceros está en [`THIRD_PARTY.md`](THIRD_PARTY.md). El avatar de ejemplo es el robot de [`tools/demo_avatar.py`](tools/demo_avatar.py); cambia el tuyo con [`tools/make_avatar.py`](tools/make_avatar.py).

Hecho por [Erik Taveras](https://github.com/eriktaveras). Comunidad: [Automatízate en Skool](https://www.skool.com/automatizate).
