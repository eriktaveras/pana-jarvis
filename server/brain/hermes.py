"""Cliente del API server de Hermes (HERMES_URL, por defecto 127.0.0.1:8642).

Con COMPANION_BRAIN=hermes la conversación no va al llama-server directo sino a Hermes:
sus herramientas, su memoria y sus skills. Una sesión fija (X-Hermes-Session-Id) da
continuidad entre turnos. Del stream SSE salen tres cosas:
  - texto (delta.content) → se va diciendo por frases
  - event: hermes.tool.progress → el cuerpo se pone a «trabajar» (sprite con laptop)
  - event: approval.request → confirm en la pantalla; la respuesta vuelve a /v1/runs/{id}/approval
"""
import json
import logging
import re
import time
from pathlib import Path
from typing import AsyncIterator, Awaitable, Callable

import httpx

from config import cfg

log = logging.getLogger("hermes")

# Va delante del mensaje del usuario en cada turno: lo que sale se lee en 240 px y se oye con Piper
_INSTRUCCION = ("[Te hablan por voz desde un companion de escritorio; lo que contestes se dice en voz alta. "
                "Haz el trabajo completo con tus herramientas antes de contestar: si te piden revisar algo, revísalo y "
                "di lo que encontraste y lo que hace falta, en vez de preguntar qué mirar. "
                "Pregunta solo si de verdad falta un dato que no puedes averiguar. No digas que hiciste algo que no hiciste. "
                "Contesta en español, en 1 a 3 frases cortas (unas 40 palabras), sin markdown, sin listas, "
                "sin emojis ni URLs; las cifras, redondeadas. "
                "Si la respuesta tiene un dato clave (una cifra, una fecha u hora, un nombre o un estado), termina con una "
                "línea aparte que no se lee en voz alta y sale en la pantalla, con este formato exacto: "
                "DATO: tipo | etiqueta de 2 o 3 palabras | valor de hasta 14 caracteres. "
                "El tipo es uno de: correo, dinero, fecha, persona, servidor, tarea, alerta, dato. "
                "Como mucho una línea DATO, y solo si de verdad hay un dato importante.]\n\n")

_cliente: httpx.AsyncClient | None = None


def _clave() -> str:
    p = Path(cfg.hermes_key_file).expanduser()
    return p.read_text().strip() if p.exists() else ""


def _http() -> httpx.AsyncClient:
    global _cliente
    if _cliente is None:
        # Hermes manda «: keepalive» cada 10 s: el plazo de lectura cubre herramientas largas
        _cliente = httpx.AsyncClient(timeout=httpx.Timeout(cfg.hermes_timeout_s, connect=5),
                                     headers={"Authorization": f"Bearer {_clave()}"})
    return _cliente


def para_voz(texto: str) -> str:
    """Quita lo que Piper leería mal o que no cabe en la burbuja (markdown, URLs)."""
    t = re.sub(r"```.*?```", " ", texto, flags=re.S)
    t = re.sub(r"`([^`]*)`", r"\1", t)
    t = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", t)
    t = re.sub(r"https?://\S+", "", t)
    t = re.sub(r"[*_#>]+", "", t)
    return t


async def responder(texto: str,
                    al_usar_herramienta: Callable[[str, str, str, str], Awaitable[None]],
                    al_pedir_aprobacion: Callable[[dict], Awaitable[str]]) -> AsyncIterator[str]:
    """Trozos de la respuesta de Hermes según llegan.
    `al_usar_herramienta(nombre, etiqueta, estado, id)` se llama al empezar (running) y al acabar cada herramienta.
    `al_pedir_aprobacion(evento)` devuelve once | session | deny y se reenvía a Hermes."""
    body = {"model": "hermes-agent", "stream": True,
            "messages": [{"role": "user", "content": _INSTRUCCION + texto}]}
    headers = {"X-Hermes-Session-Id": cfg.hermes_session}
    t0 = time.perf_counter()
    primero = True
    evento = None
    async with _http().stream("POST", f"{cfg.hermes_url}/chat/completions", json=body, headers=headers) as r:
        r.raise_for_status()
        async for linea in r.aiter_lines():
            if not linea or linea.startswith(":"):
                if not linea:
                    evento = None
                continue
            if linea.startswith("event: "):
                evento = linea[7:].strip()
                continue
            if not linea.startswith("data: ") or linea == "data: [DONE]":
                continue
            datos = json.loads(linea[6:])
            if evento == "hermes.tool.progress":
                estado = datos.get("status", "")
                if estado == "running":
                    log.info("herramienta %s: %s", datos.get("tool"), datos.get("label", "")[:80])
                await al_usar_herramienta(datos.get("tool", ""), datos.get("label", ""), estado,
                                          datos.get("toolCallId", ""))
                continue
            if evento == "approval.request":
                eleccion = await al_pedir_aprobacion(datos)
                run_id = datos.get("run_id")
                pedido = {"choice": eleccion}
                if datos.get("request_id"):
                    pedido["request_id"] = datos["request_id"]
                a = await _http().post(f"{cfg.hermes_url}/runs/{run_id}/approval", json=pedido)
                log.info("aprobación %s → %s (%s)", run_id, eleccion, a.status_code)
                continue
            delta = (datos.get("choices") or [{}])[0].get("delta", {}).get("content")
            if delta:
                if primero:
                    log.info("hermes primer token %.2fs", time.perf_counter() - t0)
                    primero = False
                yield para_voz(delta)
    log.info("hermes turno %.2fs", time.perf_counter() - t0)


_TIPOS_DATO = ("correo", "dinero", "fecha", "persona", "servidor", "tarea", "alerta", "dato")


async def sin_dato(trozos: AsyncIterator[str], al_dato: Callable[[str, str, str], Awaitable[None]]) -> AsyncIterator[str]:
    """Deja pasar lo que se dice y aparta la línea «DATO: tipo | etiqueta | valor» del final:
    esa no se lee, se manda a la pantalla. Retiene unos caracteres por si la marca llega partida."""
    buf, dato = "", None
    async for t in trozos:
        if dato is not None:
            dato += t
            continue
        buf += t
        i = buf.find("DATO:")
        if i >= 0:
            if buf[:i].strip():
                yield buf[:i]
            dato, buf = buf[i + 5:], ""
        elif len(buf) > 5:
            yield buf[:-5]
            buf = buf[-5:]
    if buf.strip():
        yield buf
    if dato:
        partes = [x.strip(" .\n") for x in dato.strip().split("\n")[0].split("|")]
        if len(partes) >= 3 and partes[2]:
            tipo = partes[0].lower() if partes[0].lower() in _TIPOS_DATO else "dato"
            log.info("dato para la pantalla: %s | %s | %s", tipo, partes[1], partes[2])
            await al_dato(tipo, partes[1][:28], partes[2][:22])
