// Composición redonda de 466x466 (Waveshare AMOLED 1.75): una página a la vez, se cambia deslizando
//   0 · Erik en grande con su cartel («Buscando», «¿Me autorizas?»…) y el anillo de estado en el borde
//   1 · consola: lo que dice Hermes, la tarjeta, las herramientas o la confirmación; en reposo, el panel
//   2 · grafo de Obsidian
// Lo nuevo de Hermes salta solo a la consola y, si nadie la toca, vuelve con Erik a los 8 s (salvo con
// herramientas en marcha o una confirmación). La cuenta atrás de la confirmación es el anillo del borde.
// Un sprite de pantalla completa en PSRAM; flush() manda al CO5300 solo el trozo que cambió.
#ifdef ROUND_UI
#include <ArduinoJson.h>
#include "audio/audio.h"
#include "character/avatar.h"
#include "common.h"
#include "config.h"
#include "fonts/t43l.h"
#include "fonts/t43m.h"
#include "fonts/t43mono.h"
#include "fonts/t43s.h"
#include "fonts/t43xs.h"
#include "fonts/t175clk.h"
#include "model.h"
#include "net/net.h"
#include "ui.h"
#include <WiFi.h>
#include <algorithm>

static LGFX *lcd;
static LGFX_Sprite scr;
static Avatar face;
static const int CX = SCR_W / 2, CY = SCR_H / 2;
static const uint32_t BG = 0x05080C, INK = 0xE8EEF2, DIM = 0x3A4854, MUTED = 0x8090A0;
static const uint32_t AMBER = 0xFFB020, GREEN = 0x5CF08A, RED = 0xFF6A6A, BLUE = 0x7AA8FF;
static const uint32_t TEAL = 0x40E0C0, SEG = 0x111A22, SEG2 = 0x1A2630, LINE = 0x1E2A34, VIOLET = 0xA88BFA;
static const uint32_t CONSOLE_RUN = 0x16202A, CYAN = 0x38D0FF, ROSE = 0xFF4060, ORANGE = 0xFF9A3C, SKY = 0x5CC8FF;

// la zona útil de la consola: un rectángulo que cabe en el círculo
static const int X0 = 78, X1 = SCR_W - 78, CW = X1 - X0, Y0 = 112, Y1 = 396;
// Erik (×2,5 = 262x305) y su cartel
static const int AV_Y0 = 60, AV_H = 375;                    // avatar43 lo deja 64 px encima del final
static const int LABEL_W = 236, LABEL_H = 42, LABEL_X = CX - LABEL_W / 2, LABEL_Y = 380;
static const int DOTS_Y = 436;

static const uint8_t *fontNow = nullptr;
static void useFont(const uint8_t *f) {
    if (fontNow == f) return;
    scr.unloadFont();
    scr.loadFont(f);
    fontNow = f;
}

static void flushAll() { lcd->flush(scr, 0, 0, SCR_W, SCR_H); }

// Parte por letras (el texto mono no tiene por qué tener espacios: rutas, URLs, JSON)
static int wrapChars(const String &text, int perLine, String *out, int maxLines) {
    int n = 0;
    size_t i = 0;
    while (i < text.length() && n < maxLines) {
        size_t j = i;
        int c = 0;
        while (j < text.length() && c < perLine) {
            j++;
            while (j < text.length() && (text[j] & 0xC0) == 0x80) j++;
            c++;
        }
        if (j < text.length()) {
            int sp = text.lastIndexOf(' ', j);
            if (sp > (int)i + perLine / 2) j = sp + 1;
        }
        out[n++] = text.substring(i, j);
        i = j;
    }
    if (i < text.length() && n) {
        String &l = out[n - 1];
        while (utf8Len(l) > perLine - 1) {
            l.remove(l.length() - 1);
            while (l.length() && (l[l.length() - 1] & 0xC0) == 0x80) l.remove(l.length() - 1);
        }
        l += "…";
    }
    return n;
}

static String secsText(float s) {   // 0,4 s · 12 s · 2 min 5 s
    char b[24];
    if (s < 0.1f) return "<0,1 s";
    if (s < 10) snprintf(b, sizeof(b), "%.1f s", s);
    else if (s < 60) snprintf(b, sizeof(b), "%d s", (int)s);
    else snprintf(b, sizeof(b), "%d min %d s", (int)s / 60, (int)s % 60);
    String r = b;
    r.replace(".", ",");
    return r;
}

static String clockText() {
    time_t now = time(nullptr);
    if (now < 1700000000) return "--:--";
    struct tm t;
    localtime_r(&now, &t);
    char b[8];
    snprintf(b, sizeof(b), "%02d:%02d", t.tm_hour, t.tm_min);
    return b;
}

static String withoutHermes(String t) {
    if (t.startsWith("Hermes · ")) t = t.substring(9);
    else if (t.startsWith("Hermes ")) t = t.substring(7);
    if (t.length()) t.setCharAt(0, toupper(t[0]));
    return t;
}

struct Box { int x, y, w, h; };
static bool inside(Box b, int x, int y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }
static Box rowButton(int i, int n) {             // botones al pie de la consola
    int w = (CW - (n - 1) * 10) / n;
    return {X0 + i * (w + 10), Y1 - 60, w, 58};
}

// --- estado ------------------------------------------------------------------------------
#ifdef BOARD_RING
enum { P_TASKS = 2, P_LAB = 3, P_SET = 4, P_GRAPH = -4 };   // sin página de Obsidian (la quitó Erik el 9 dic 2026)
static const int NPAGES = 5;          // Erik · consola · tareas · homelab · ajustes
#else
enum { P_GRAPH = 2, P_SET = 3, P_TASKS = -2, P_LAB = -3 };
#ifdef HAS_TAILSCALE
static const int NPAGES = 4;          // con Tailscale hay página de ajustes
#else
static const int NPAGES = 3;
#endif
#endif
static int page = 0;                       // 0 Erik · 1 consola · luego P_*
static bool autoPage = false;              // la consola la abrió algo nuevo, no un dedo
static uint32_t tAuto = 0;
static bool pageDirty = true;
static int scroll = 0, drawnScroll = -1;
static uint32_t drawnVersion = UINT32_MAX, lastPanel = 0;
static int graphSel = -1;
static bool graphDirty = true;

static const float LETTERS_PER_S = 32;
static float revealed = 0;
static String animBubble, animCard, animConfirm;
static uint32_t tCard = 0, tConfirm = 0;

struct LogEntry { String hhmm, text; uint8_t st; };   // st: 0 empieza · 1 hecho · 2 error · 3 permiso
static LogEntry logRing[8];
static int logN = 0, tasksDone = 0;
static uint32_t logVersion = 0;

static void logPush(uint8_t st, const String &text) {
    if (logN && logRing[(logN - 1) % 8].text == text) return;
    logRing[logN % 8] = {clockText(), text, st};
    logN++;
    logVersion++;
    if (st == 1) tasksDone++;
}

static void setPage(int p, bool byHand) {
    p = (p + NPAGES) % NPAGES;
    if (p != page) { page = p; pageDirty = true; scroll = 0; graphSel = -1; graphDirty = true; }
    autoPage = !byHand && p == 1;
}

// --- marco común: anillo de estado, cápsula de título arriba y puntos de página abajo ----------
static uint32_t linkColor(Model &m) { return m.server ? CYAN : m.wifi ? AMBER : 0xE05050u; }

static uint32_t mix(uint32_t a, uint32_t b, float t) {      // de a a b, t en 0..1
    t = constrain(t, 0.0f, 1.0f);
    auto ch = [&](int sh) { return (uint32_t)(((a >> sh) & 255) * (1 - t) + ((b >> sh) & 255) * t) << sh; };
    return ch(16) | ch(8) | ch(0);
}

static const int RING_OUT = CX - 2, RING_IN = CX - 21;       // la banda del anillo (radios)

// el anillo de las páginas de consola: fino, y con la parte que queda (cuenta atrás) en su color
static void ring(Model &m, float frac, uint32_t col) {
    scr.fillArc(CX, CY, RING_OUT, RING_IN, 0, 360, BG);
    scr.fillArc(CX, CY, RING_OUT - 1, RING_OUT - 4, 0, 360, m.recording ? 0x40141Cu : mix(BG, col, 0.22f));
    if (frac > 0) scr.fillArc(CX, CY, RING_OUT - 1, RING_OUT - 4, 270, 270 + 360 * min(frac, 1.0f), col);
}

// El de la página de Erik es un HUD: una línea fina y 60 marcas fijas que se encienden según lo que hace.
// Nada gira: lo que se mueve es la luz que recorre las marcas (trabajando), su largo con el sonido (voz y
// micro), un latido (permiso) o un barrido de una vuelta (hecho, error, mantener para hablar).
enum RingMode : uint8_t { R_STATIC, R_WAVE, R_PULSE, R_VOICE, R_SWEEP };
static const int TICKS = 60;
static void ringLive(RingMode mode, uint32_t col, uint32_t now, float level, float frac) {
    static float tc[TICKS], ts[TICKS];
    static bool init = false;
    if (!init) {
        for (int k = 0; k < TICKS; k++) { float a = k * 2 * PI / TICKS - PI / 2; tc[k] = cosf(a); ts[k] = sinf(a); }
        init = true;
    }
    scr.fillArc(CX, CY, RING_OUT, RING_IN, 0, 360, BG);
    uint32_t dim = mix(BG, col, 0.22f);
    float breath = 0.5f + 0.5f * sinf(now / 900.0f);
    float pulse = 0.5f + 0.5f * sinf(now / 240.0f);
    uint32_t line = mode == R_PULSE ? mix(dim, col, 0.3f + 0.7f * pulse) : mode == R_STATIC ? mix(dim, col, 0.45f + 0.2f * breath)
                                                                                           : mix(dim, col, 0.35f);
    scr.fillArc(CX, CY, RING_OUT - 1, RING_OUT - (mode == R_PULSE ? 3 + (int)(2 * pulse) : 2), 0, 360, line);
    float head = fmodf(now * 0.022f, TICKS);                    // la ola: una vuelta cada ~2,7 s, dos cabezas
    for (int k = 0; k < TICKS; k++) {
        bool major = k % 5 == 0;
        float len = major ? 7 : 4, lit = major ? 0.55f : 0.3f;
        if (mode == R_WAVE) {
            float d = fmodf(k - head + TICKS, TICKS / 2.0f);     // distancia por detrás de la cabeza más cercana
            float glow = expf(-d * 0.17f);
            lit = 0.15f + 0.85f * glow;
            len += 8 * glow;
        } else if (mode == R_VOICE) {
            float e = level * (0.35f + 0.65f * fabsf(sinf(now / 110.0f + k * 1.7f)));
            lit = 0.3f + 0.7f * e;
            len += 8 * e;
        } else if (mode == R_SWEEP) {
            bool on = (float)k / TICKS <= frac;
            lit = on ? 1.0f : 0.2f;
            len += on ? 4 : 0;
        } else if (mode == R_PULSE) {
            lit = 0.3f + 0.6f * pulse;
        } else lit += 0.12f * breath;
        uint32_t c = mix(dim, col, lit);
        float r0 = RING_OUT - 6, r1 = r0 - len;
        int x0 = CX + (int)lroundf(tc[k] * r0), y0 = CY + (int)lroundf(ts[k] * r0);
        int x1 = CX + (int)lroundf(tc[k] * r1), y1 = CY + (int)lroundf(ts[k] * r1);
        scr.drawLine(x0, y0, x1, y1, c);
        if (fabsf(tc[k]) > fabsf(ts[k])) scr.drawLine(x0, y0 + 1, x1, y1 + 1, c);   // 2 px de grueso
        else scr.drawLine(x0 + 1, y0, x1 + 1, y1, c);
    }
}

// manda a la pantalla solo la banda del anillo: por franjas de 16 filas, los dos trozos de cada lado
static void flushRing() {
    for (int y = 0; y < SCR_H; y += 16) {
        int y1 = min(SCR_H, y + 16);
        int near = (y <= CY && CY < y1) ? 0 : min(abs(y - CY), abs(y1 - 1 - CY));
        int far = max(abs(y - CY), abs(y1 - 1 - CY));
        int ro = RING_OUT + 1, ri = RING_IN - 1;
        if (near >= ro) continue;
        int outer = (int)sqrtf((float)(ro * ro - near * near)) + 1;
        int inner = far < ri ? (int)sqrtf((float)(ri * ri - far * far)) - 1 : 0;
        if (inner <= 0) { lcd->flush(scr, CX - outer, y, 2 * outer, y1 - y); continue; }
        lcd->flush(scr, CX - outer, y, outer - inner, y1 - y);
        lcd->flush(scr, CX + inner, y, outer - inner, y1 - y);
    }
}

static void pageDots() {
    scr.fillRect(CX - 40, DOTS_Y - 6, 80, 13, BG);
    for (int i = 0; i < NPAGES; i++) {
        int x = CX - (NPAGES - 1) * 9 + i * 18;
        if (i == page) scr.fillRoundRect(x - 9, DOTS_Y - 3, 18, 7, 3, INK);
        else scr.fillCircle(x, DOTS_Y, 3, DIM);
    }
    // flechas a los lados: se pasa de página deslizando o tocando el borde
    const int ax = 32;
    scr.fillTriangle(ax, CY, ax + 9, CY - 11, ax + 9, CY + 11, DIM);
    scr.fillTriangle(SCR_W - ax, CY, SCR_W - ax - 9, CY - 11, SCR_W - ax - 9, CY + 11, DIM);
}

// medio ancho útil del círculo entre las filas y0 e y1 (lo que no pisa el anillo)
static int halfAt(int y0, int y1) {
    const int R = RING_IN - 8;
    int dy = max(abs(y0 - CY), abs(y1 - CY));
    return dy >= R ? 0 : (int)sqrtf((float)(R * R - dy * dy));
}

// cápsula de arriba: punto de color (o barras si suena la voz) y el título; el dato debajo, pequeño
static const uint32_t PANEL = 0x0C141B, PANEL2 = 0x141E28;
static void chip(const String &title, uint32_t accent, uint32_t now, bool speaking = false, int y = 38) {
    useFont(t43mono);
    int dy = abs(y + 16 - CY), R = RING_IN - 2;               // lo que deja el círculo a la altura del centro
    String t = ellipsize(scr, title, 2 * (int)sqrtf((float)max(0, R * R - dy * dy)) - 74);
    int w = scr.textWidth(t) + 50, x = CX - w / 2, h = 32;
    scr.fillRoundRect(x, y, w, h, h / 2, PANEL2);
    if (speaking) {
        for (int b = 0; b < 4; b++) {
            int hh = 4 + (int)(8 * (0.5f + 0.5f * sinf(now / 90.0f + b * 1.3f)));
            scr.fillRoundRect(x + 13 + b * 5, y + h / 2 - hh / 2, 3, hh, 1, accent);
        }
    } else {
        scr.fillCircle(x + 19, y + h / 2, 5, accent);
        scr.fillCircle(x + 19, y + h / 2, 8, mix(PANEL2, accent, 0.18f));
        scr.fillCircle(x + 19, y + h / 2, 4, accent);
    }
    scr.setTextDatum(textdatum_t::middle_left);
    scr.setTextColor(INK, PANEL2);
    scr.drawString(t, x + (speaking ? 38 : 34), y + h / 2 + 1);
    scr.setTextDatum(textdatum_t::top_left);
}

static void header(const String &title, uint32_t accent, const String &meta = "", uint32_t now = 0, bool speaking = false) {
    chip(title, accent, now, speaking);
    if (meta.length()) {
        useFont(t43xs);
        scr.setTextDatum(textdatum_t::middle_center);
        scr.setTextColor(MUTED, BG);
        scr.drawString(ellipsize(scr, meta, 300), CX, 86);
        scr.setTextDatum(textdatum_t::top_left);
    }
}

// --- página 0: Erik y su cartel ---------------------------------------------------------------
// El cartel ya no repite el icono (la insignia va dibujada junto a la cara): dice qué pasa ahora mismo.
// Micro abierto, herramienta en marcha con su cronómetro, lo que va diciendo (subtítulo) o el estado.
static uint32_t tBubble = 0, tSpeak = 0;

static uint32_t stateColor(Model &m, SpriteState st) {
    switch (st) {
        case S_LISTENING: return ROSE;
        case S_THINKING: case S_CONFUSED: return VIOLET;
        case S_TALKING: return CYAN;
        case S_WORKING: return ORANGE;
        case S_READING: case S_SEARCHING: return SKY;
        case S_TYPING: return TEAL;
        case S_EXECUTING: case S_SUCCESS: return GREEN;
        case S_APPROVAL: return AMBER;
        case S_ERROR: return RED;
        case S_SLEEPING: return 0x7A6CD0u;
        default: return linkColor(m);
    }
}

static const ToolRow *runningTool(Model &m) {
    for (int i = m.nTools - 1; i >= 0; i--) if (m.tools[i].st == 0) return &m.tools[i];
    return nullptr;
}

// qué pone el cartel; bars = barras de sonido en vez del punto
static String labelText(Model &m, const PackAnim &a, SpriteState st, uint32_t now, bool &bars) {
    bars = false;
    if (m.recording) { bars = true; return "Te escucho"; }
    if (st == S_RECONNECTING || st == S_APPROVAL || st == S_ERROR) return a.label;
    if (const ToolRow *r = runningTool(m)) {
        String secs = r->seenMs ? "  " + secsText((millis() - r->seenMs) / 1000.0f) : String();
        useFont(t43s);                                     // el cronómetro siempre cabe: se recorta el nombre
        return ellipsize(scr, r->name, LABEL_W - 64 - scr.textWidth(secs)) + secs;
    }
    bool speaking = audioPlaying();
    if (m.bubble && tBubble && (speaking || now - tBubble < 2500)) {      // subtítulo: va con la voz, ~15 letras/s
        bars = speaking;
        int idx = tSpeak ? 14 + (int)((now - tSpeak) * 15 / 1000) : 14;
        String vis = utf8Prefix(m.bubbleText, min(idx, utf8Len(m.bubbleText)));
        useFont(t43s);
        while (scr.textWidth(vis) > LABEL_W - 64) {                       // se queda la cola que cabe, por palabras
            int sp = vis.indexOf(' ');
            if (sp < 0) break;
            vis = vis.substring(sp + 1);
        }
        return vis;
    }
    if (st == S_IDLE && m.server) return (now / 4000) % 2 ? "Mantén para hablar" : "Listo";
    return a.label;
}

static void drawLabel(const String &text, uint32_t accent, bool bars, uint32_t now, float level) {
    scr.fillRect(LABEL_X - 2, LABEL_Y - 2, LABEL_W + 4, LABEL_H + 4, BG);
    scr.fillRoundRect(LABEL_X, LABEL_Y, LABEL_W, LABEL_H, LABEL_H / 2, SEG);
    int cy = LABEL_Y + LABEL_H / 2;
    if (bars) {
        for (int b = 0; b < 4; b++) {
            int hh = 5 + (int)(18 * level * (0.4f + 0.6f * fabsf(sinf(now / 95.0f + b * 1.4f))));
            scr.fillRoundRect(LABEL_X + 18 + b * 6, cy - hh / 2, 4, hh, 2, accent);
        }
    } else {
        scr.fillCircle(LABEL_X + 28, cy, 8, mix(SEG, accent, 0.25f));
        scr.fillCircle(LABEL_X + 28, cy, 4, accent);
    }
    useFont(t43s);
    scr.setTextColor(mix(INK, accent, 0.45f), SEG);
    scr.setTextDatum(textdatum_t::middle_left);
    scr.drawString(ellipsize(scr, text, LABEL_W - 64), LABEL_X + 50, cy + 1);
    scr.setTextDatum(textdatum_t::top_left);
}

static bool hasNews(Model &m) { return m.bubble || m.card || m.confirm; }

// arriba, la misma cápsula: «HERMES · 14:32»; con algo nuevo en la consola, un punto ámbar al lado
static void topLine(Model &m) {
    scr.fillRect(90, 24, SCR_W - 180, 52, BG);
    // en línea basta la hora (el punto ya dice el estado); si no, qué pasa
    String a = m.recording ? "suelta" : m.server ? clockText() : m.wifi ? "sin servidor" : "sin WiFi";
    uint32_t col = m.recording ? ROSE : linkColor(m);
    chip(a, col, 0, false, 32);
    if (m.unread > 0 && page == 0) {                 // avisos sin ver: globo ámbar con el número, a la derecha
        useFont(t43mono);
        int half = (scr.textWidth(a) + 50) / 2, bx = CX + half + 18, by = 48;
        scr.fillCircle(bx, by, 14, mix(BG, AMBER, 0.30f));
        scr.fillCircle(bx, by, 11, AMBER);
        useFont(t43xs);
        scr.setTextDatum(textdatum_t::middle_center);
        scr.setTextColor(0x1A1200u, AMBER);
        scr.drawString(m.unread > 9 ? String("9+") : String(m.unread), bx, by + 1);
        scr.setTextDatum(textdatum_t::top_left);
    } else if (hasNews(m) && page == 0) scr.fillCircle(CX, 71, 3, AMBER);   // algo nuevo en la consola
}

// --- popup de dato importante: sale sobre la parte baja de la cara -------------------------------
static const int DATO_W = 256, DATO_H = 116, DATO_X = CX - DATO_W / 2, DATO_Y = 300;
static uint32_t datoColor(const String &k) {
    return k == "dinero" ? GREEN : k == "alerta" ? RED : k == "fecha" ? VIOLET : k == "correo" ? SKY :
           k == "persona" ? ROSE : k == "servidor" ? TEAL : k == "tarea" ? AMBER : CYAN;
}
// icono dibujado según de qué va el dato, centrado en (x, y)
static void datoIcon(const String &k, int x, int y, uint32_t c, uint32_t bg) {
    if (k == "correo") {
        scr.drawRoundRect(x - 13, y - 9, 26, 18, 3, c); scr.drawRoundRect(x - 12, y - 8, 24, 16, 2, c);
        scr.drawLine(x - 12, y - 7, x, y + 2, c); scr.drawLine(x + 12, y - 7, x, y + 2, c);
        scr.drawLine(x - 12, y - 6, x, y + 3, c); scr.drawLine(x + 12, y - 6, x, y + 3, c);
    } else if (k == "dinero") {
        scr.drawCircle(x, y, 13, c); scr.drawCircle(x, y, 12, c);
        useFont(t43s); scr.setTextDatum(textdatum_t::middle_center); scr.setTextColor(c, bg); scr.drawString("$", x, y + 1);
    } else if (k == "fecha") {
        scr.drawRoundRect(x - 12, y - 10, 24, 22, 3, c); scr.fillRect(x - 12, y - 10, 24, 7, c);
        scr.fillRect(x - 7, y - 14, 3, 6, c); scr.fillRect(x + 4, y - 14, 3, 6, c);
        for (int i = 0; i < 6; i++) scr.fillRect(x - 8 + (i % 3) * 7, y + 1 + (i / 3) * 6, 3, 3, c);
    } else if (k == "persona") {
        scr.fillCircle(x, y - 6, 6, c); scr.fillArc(x, y + 14, 13, 0, 180, 360, c);
    } else if (k == "servidor") {
        for (int i = 0; i < 3; i++) { scr.drawRoundRect(x - 13, y - 13 + i * 9, 26, 8, 2, c); scr.fillCircle(x - 8, y - 9 + i * 9, 1, c); }
    } else if (k == "tarea") {
        scr.drawCircle(x, y, 13, c); scr.drawCircle(x, y, 12, c);
        for (int d = 0; d < 3; d++) { scr.drawLine(x - 6, y + d, x - 2, y + 4 + d, c); scr.drawLine(x - 2, y + 4 + d, x + 7, y - 5 + d, c); }
    } else if (k == "alerta") {
        scr.fillTriangle(x, y - 13, x - 14, y + 11, x + 14, y + 11, c);
        scr.fillRect(x - 1, y - 5, 3, 9, bg); scr.fillRect(x - 1, y + 6, 3, 3, bg);
    } else {
        scr.drawCircle(x, y, 12, c); scr.drawCircle(x, y, 11, c); scr.fillCircle(x, y, 5, c);
    }
}
static void drawDato(Model &m, uint32_t now, uint32_t t0) {
    uint32_t col = datoColor(m.datoKind);
    float e = min(1.0f, (now - t0) / 200.0f);
    e = 1 - (1 - e) * (1 - e);
    int w = (int)(DATO_W * (0.55f + 0.45f * e)), x = CX - w / 2;
    uint32_t bg = 0x0A1118u;
    float glow = now - t0 < 900 ? 1 - (now - t0) / 900.0f : 0;          // el borde llega encendido y se calma
    scr.fillRoundRect(x, DATO_Y, w, DATO_H, 24, bg);
    scr.drawRoundRect(x, DATO_Y, w, DATO_H, 24, mix(mix(bg, col, 0.55f), 0xFFFFFFu, glow * 0.6f));
    scr.drawRoundRect(x + 1, DATO_Y + 1, w - 2, DATO_H - 2, 23, mix(bg, col, 0.30f + glow * 0.4f));
    if (e < 1) return;
    // cabecera: icono + de qué es el dato
    scr.fillCircle(x + 40, DATO_Y + 36, 24, mix(bg, col, 0.18f));
    datoIcon(m.datoKind, x + 40, DATO_Y + 36, col, mix(bg, col, 0.18f));
    useFont(t43s);
    scr.setTextDatum(textdatum_t::middle_left);
    scr.setTextColor(mix(INK, col, 0.55f), bg);
    scr.drawString(ellipsize(scr, m.datoLabel, w - 92), x + 74, DATO_Y + 37);
    // el dato, grande y centrado; si no cabe, una letra menor
    useFont(t43l);
    if (scr.textWidth(m.datoValue) > w - 36) useFont(t43m);
    scr.setTextDatum(textdatum_t::middle_center);
    scr.setTextColor(INK, bg);
    scr.drawString(ellipsize(scr, m.datoValue, w - 36), CX, DATO_Y + 84);
    // lo que le queda en pantalla
    int left = (int32_t)(m.datoUntil - now);
    if (left > 0) scr.fillRoundRect(CX - 40, DATO_Y + DATO_H - 9, min(80, left / 100), 3, 1, mix(bg, col, 0.6f));
    scr.setTextDatum(textdatum_t::top_left);
}

// --- página 1: la consola -------------------------------------------------------------------
static void drawBubble(Model &m, uint32_t now) {
    bool speaking = audioPlaying();
    header(speaking ? "habla" : "dice", TEAL, "", now, speaking);
    useFont(t43m);
    const int LH = 34, x0 = X0 + 16;
    static String lines[40];
    int n = wrap(scr, m.bubbleText, CW - 20, lines, 40);
    const int maxL = (Y1 - Y0) / LH;
    int left = (int)revealed, last = 0;
    for (int i = 0; i < n; i++) { if (left > 0) last = i; left -= utf8Len(lines[i]) + 1; }
    scroll = constrain(max(scroll, last - maxL + 1), 0, max(0, n - maxL));
    left = (int)revealed;
    // el texto, centrado en vertical si es corto
    int shown = min(n, maxL), y0 = Y0 + max(0, (maxL - shown) * LH / 2 - 10);
    int cx = x0, cy = y0;
    for (int i = 0; i < n; i++) {
        String vis = utf8Prefix(lines[i], left);
        left -= utf8Len(lines[i]) + 1;
        if (i >= scroll && i < scroll + maxL && vis.length()) {
            int yy = y0 + (i - scroll) * LH;
            scr.setTextColor(INK, BG);
            scr.drawString(vis, x0, yy);
            cx = x0 + scr.textWidth(vis) + 4;
            cy = yy;
        }
    }
    scr.fillRoundRect(X0, y0 + 2, 4, max(24, shown * LH - 8), 2, TEAL);
    if ((int)revealed <= utf8Len(m.bubbleText) || (now / 500) % 2) scr.fillRoundRect(cx, cy + 5, 10, 22, 2, TEAL);
}

static void button(Box b, int oy, const String &label, uint32_t fill, uint32_t ink) {
    scr.fillRoundRect(b.x, b.y + oy, b.w, b.h, b.h / 2, fill);
    useFont(t43m);
    if (scr.textWidth(label) > b.w - 20) useFont(t43s);
    scr.setTextColor(ink);
    scr.setTextDatum(textdatum_t::middle_center);
    scr.drawString(ellipsize(scr, label, b.w - 16), b.x + b.w / 2, b.y + oy + b.h / 2 + 1);
    scr.setTextDatum(textdatum_t::top_left);
}

static void drawCard(Model &m, int oy, uint32_t now) {
    uint32_t col = kindColor(m.cardKind);
    header(m.cardTitle.startsWith("Hermes") ? "resultado" : "aviso", col, "", now);
    // la tarjeta: panel redondeado con franja de color arriba
    int bottom = m.nActions ? Y1 - 70 : Y1 + 4;
    int top = Y0 - 8 + oy;
    scr.fillRoundRect(X0 - 12, top, CW + 24, bottom - top + oy, 16, PANEL);
    scr.fillRoundRect(X0 + 20, top, CW - 40, 4, 2, col);
    // icono en un círculo del color, y el título
    int ty = top + 22;
    scr.fillCircle(X0 + 14, ty + 14, 17, mix(PANEL, col, 0.22f));
    if (!drawIcon(scr, m.cardIcon, X0 + 2, ty + 2, 1.5f)) {
        scr.fillCircle(X0 + 14, ty + 14, 6, col);
    }
    useFont(t43m);
    scr.setTextColor(col, PANEL);
    scr.drawString(ellipsize(scr, withoutHermes(m.cardTitle), CW - 44), X0 + 42, ty + 1);
    useFont(t43s);
    scr.setTextColor(0xD8E0E6u, PANEL);
    int y = ty + 46;
    for (int i = 0; i < m.nLines; i++) {
        String part[3];
        int k = wrap(scr, m.cardLines[i], CW - 8, part, 3);
        for (int j = 0; j < k && y + 26 <= bottom + oy - 8; j++, y += 26) scr.drawString(ellipsize(scr, part[j], CW - 8), X0 + 2, y);
        y += 6;
    }
    for (int i = 0; i < m.nActions; i++)
        button(rowButton(i, m.nActions), oy, m.cardActions[i].label, i == 0 ? col : PANEL2, i == 0 ? BG : INK);
}

static bool toolsRunning(Model &m) {
    if (!m.card || m.cardKind != "tools") return false;
    for (int i = 0; i < m.nTools; i++) if (m.tools[i].st == 0) return true;
    for (int i = 0; i < m.nLines; i++) if (m.cardLines[i].startsWith("run\t")) return true;
    return false;
}

static bool isTerminal(const String &n) {
    return n.indexOf("terminal") >= 0 || n.indexOf("process") >= 0 || n.indexOf("execute") >= 0;
}

static uint32_t tToolRow = 0;
static void statusMark(int cx, int cy, uint8_t st, uint32_t now) {
    if (st == 0) {
        int head = (now / 90) % 8;
        for (int k = 0; k < 8; k++) {
            int age = (head - k + 8) % 8;
            float a = k * PI / 4 - PI / 2;
            uint32_t c = age == 0 ? AMBER : age == 1 ? 0xC08418u : age == 2 ? 0x805810u : 0x3A3020u;
            scr.fillCircle(cx + cosf(a) * 7, cy + sinf(a) * 7, age < 2 ? 3 : 2, c);
        }
    } else if (st == 2) {
        scr.fillCircle(cx, cy, 10, mix(BG, RED, 0.25f));
        for (int d = -1; d <= 1; d++) {
            scr.drawLine(cx - 4 + d, cy - 4, cx + 4 + d, cy + 4, RED);
            scr.drawLine(cx - 4 + d, cy + 4, cx + 4 + d, cy - 4, RED);
        }
    } else {
        scr.fillCircle(cx, cy, 10, mix(BG, GREEN, 0.22f));
        for (int d = 0; d < 2; d++) {
            scr.drawLine(cx - 5, cy + d, cx - 2, cy + 3 + d, GREEN);
            scr.drawLine(cx - 2, cy + 3 + d, cx + 5, cy - 4 + d, GREEN);
        }
    }
}

static void drawTools(Model &m, uint32_t now) {
    static ToolRow rows[MAX_TOOLS];
    int n = 0, total = m.toolsTotal;
    if (m.nTools) {
        for (int i = 0; i < m.nTools; i++) rows[n++] = m.tools[i];
    } else {
        for (int i = 0; i < m.nLines; i++) {
            const String &l = m.cardLines[i];
            int a = l.indexOf('\t'), b = a < 0 ? -1 : l.indexOf('\t', a + 1);
            if (b < 0) continue;
            String st = l.substring(0, a);
            rows[n] = ToolRow();
            rows[n].st = st == "run" ? 0 : st == "err" ? 2 : 1;
            rows[n].name = l.substring(a + 1, b);
            rows[n].detail = l.substring(b + 1);
            n++;
        }
    }
    if (total < n) total = n;
    bool running = false;
    int done = 0, errs = 0;
    float sum = 0;
    for (int i = 0; i < n; i++) {
        running |= rows[i].st == 0;
        done += rows[i].st != 0;
        errs += rows[i].st == 2;
        if (rows[i].secs > 0) sum += rows[i].secs;
    }
    String title = withoutHermes(m.cardTitle);
    int dot = title.lastIndexOf(" · ");
    if (dot > 0 && title.substring(dot + 3).toInt() > 0) title = title.substring(0, dot);
    title.toLowerCase();
    uint32_t col = running ? AMBER : errs ? RED : GREEN;
    header(title, col, "", now);
    // barra de progreso: hechas sobre el total, y el dato al lado
    int hidden0 = total - n;
    float frac = total ? (float)(hidden0 + done) / total : 1;
    const int bw = 150, bx = CX - bw / 2 - 30, by = 86;
    scr.fillRoundRect(bx, by - 3, bw, 6, 3, PANEL2);
    static float barNow = 0;                              // la barra avanza, no salta
    barNow = frac < barNow ? frac : barNow + (frac - barNow) * 0.4f;
    scr.fillRoundRect(bx, by - 3, max(6, (int)(bw * barNow)), 6, 3, col);
    useFont(t43xs);
    scr.setTextColor(MUTED, BG);
    scr.setTextDatum(textdatum_t::middle_left);
    scr.drawString(String(hidden0 + done) + "/" + total + (sum > 0 ? " · " + secsText(sum) : ""), bx + bw + 10, by);
    scr.setTextDatum(textdatum_t::top_left);

    const int CH = 22, perLine = (CW - 34) / 11;     // JetBrains Mono 18: 11 px por letra
    static String det[MAX_TOOLS][3];
    int nd[MAX_TOOLS], hgt[MAX_TOOLS];
    for (int i = 0; i < n; i++) {
        String d = rows[i].detail;
        if (isTerminal(rows[i].name) && d.length()) d = "$ " + d;
        nd[i] = d.length() ? wrapChars(d, perLine, det[i], rows[i].st == 0 ? 2 : 1) : 0;
        hgt[i] = 38 + nd[i] * CH + 8;
    }
    int first = n, used = 0;
    while (first > 0 && used + hgt[first - 1] <= Y1 - Y0) used += hgt[--first];
    int hidden = total - (n - first);
    int y = Y0;
    if (hidden > 0) {
        useFont(t43xs);
        scr.setTextColor(DIM, BG);
        scr.setTextDatum(textdatum_t::top_center);
        scr.drawString("· · ·  " + String(hidden) + (hidden == 1 ? " anterior" : " anteriores"), CX, y - 2);
        scr.setTextDatum(textdatum_t::top_left);
        y += 22;
        while (first < n && y + used > Y1) used -= hgt[first++];
    }
    static int rowsSeen = 0;
    if (total != rowsSeen) { if (total > rowsSeen) tToolRow = now; rowsSeen = total; }
    for (int i = first; i < n; i++) {
        const ToolRow &r = rows[i];
        uint32_t ic = r.st == 0 ? AMBER : r.st == 2 ? RED : BLUE;
        uint32_t bg = r.st == 0 ? CONSOLE_RUN : PANEL;
        // cada fila tan ancha como deja el círculo a su altura
        int hw = min(CW / 2 + 10, halfAt(y, y + hgt[i] - 6));
        int rx0 = CX - hw, rx1 = CX + hw;
        if (i == n - 1 && now - tToolRow < 260) {           // la fila nueva entra desde la derecha
            float k = 1 - (now - tToolRow) / 260.0f;
            int off = (int)(70 * k * k);
            rx0 += off; rx1 += off;
        }
        scr.fillRoundRect(rx0, y, rx1 - rx0, hgt[i] - 6, 12, bg);
        if (r.st == 0) scr.fillRoundRect(rx0, y + 8, 4, hgt[i] - 22, 2, AMBER);
        statusMark(rx0 + 20, y + 18, r.st, now);
        toolIcon(scr, r.name, rx0 + 38, y + 9, ic, 1.4f);
        String tt;
        if (r.st != 0 && r.secs >= 0) tt = secsText(r.secs);
        else if (r.st == 0 && r.seenMs) tt = secsText((millis() - r.seenMs) / 1000.0f);
        useFont(t43mono);
        int tw = tt.length() ? scr.textWidth(tt) : 0;
        if (tt.length()) {
            scr.setTextColor(r.st == 0 ? AMBER : r.st == 2 ? RED : MUTED, bg);
            scr.setTextDatum(textdatum_t::middle_right);
            scr.drawString(tt, rx1 - 12, y + 19);
        }
        useFont(t43s);
        scr.setTextColor(r.st == 0 ? INK : 0xC4CED6u, bg);
        scr.setTextDatum(textdatum_t::middle_left);
        scr.drawString(ellipsize(scr, r.name, rx1 - 12 - (rx0 + 64) - tw - 10), rx0 + 64, y + 19);
        scr.setTextDatum(textdatum_t::top_left);
        useFont(t43mono);
        bool term = isTerminal(r.name);
        static String fit[3];
        int nf = 0;
        if (nd[i]) {                                   // se vuelve a partir con el ancho de esta fila
            String d = r.detail;
            if (term && d.length()) d = "$ " + d;
            nf = wrapChars(d, (rx1 - rx0 - 28) / 11, fit, nd[i]);
        }
        for (int k = 0; k < nf; k++) {
            uint32_t c = r.st == 2 ? 0xE0A0A0u : term ? (r.st == 0 ? 0xA8F0C0u : 0x8CC8A0u) : MUTED;
            scr.setTextColor(c, bg);
            scr.drawString(fit[k], rx0 + 14, y + 38 + k * CH);
        }
        y += hgt[i];
    }
}

static String uptimeText() {
    uint32_t m = millis() / 60000;
    if (m < 60) return String(m) + " min";
    return String(m / 60) + " h " + String(m % 60) + " min";
}

static String dateText() {
    time_t now = time(nullptr);
    if (now < 1700000000) return "sin hora todavía";
    static const char *dias[] = {"domingo", "lunes", "martes", "miércoles", "jueves", "viernes", "sábado"};
    static const char *meses[] = {"ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sep", "oct", "nov", "dic"};
    struct tm t;
    localtime_r(&now, &t);
    return String(dias[t.tm_wday]) + " " + t.tm_mday + " " + meses[t.tm_mon];
}

// cápsula pequeña con punto de color, para el estado en reposo
static int pill(int x, int y, const String &text, uint32_t col) {
    useFont(t43xs);
    int w = scr.textWidth(text) + 34;
    scr.fillRoundRect(x, y, w, 28, 14, PANEL2);
    scr.fillCircle(x + 15, y + 14, 4, col);
    scr.setTextColor(0xC4CED6u, PANEL2);
    scr.setTextDatum(textdatum_t::middle_left);
    scr.drawString(text, x + 26, y + 15);
    scr.setTextDatum(textdatum_t::top_left);
    return w;
}

static int cursorX = 0, cursorY = 0;

// reposo: esfera de reloj con el estado y lo último que hizo Hermes
static void drawIdle(Model &m) {
    useFont(t175clk);
    scr.setTextDatum(textdatum_t::middle_center);
    scr.setTextColor(INK, BG);
    scr.drawString(clockText(), CX, 112);
    useFont(t43s);
    scr.setTextColor(MUTED, BG);
    scr.drawString(dateText(), CX, 170);
    scr.setTextDatum(textdatum_t::top_left);
    // estado en dos cápsulas centradas
    useFont(t43xs);
    String a = m.server ? "en línea" : m.wifi ? "sin servidor" : "sin red";
    String b = String(tasksDone) + (tasksDone == 1 ? " tarea" : " tareas");
    int wa = scr.textWidth(a) + 34, wb = scr.textWidth(b) + 34, x = CX - (wa + 8 + wb) / 2;
    x += pill(x, 196, a, m.server ? TEAL : m.wifi ? AMBER : RED) + 8;
    pill(x, 196, b, GREEN);
    // actividad: las tres últimas
    int y = 244;
    scr.drawFastHLine(X0 + 30, y - 8, CW - 60, LINE);
    useFont(t43mono);
    if (logN == 0) {
        scr.setTextColor(DIM, BG);
        scr.setTextDatum(textdatum_t::top_center);
        scr.drawString("sin actividad todavía", CX, y + 6);
        scr.setTextDatum(textdatum_t::top_left);
    }
    for (int i = max(0, logN - 3); i < logN; i++, y += 28) {
        const LogEntry &e = logRing[i % 8];
        uint32_t c = e.st == 0 ? AMBER : e.st == 1 ? GREEN : e.st == 2 ? RED : 0xFFD780u;
        scr.setTextColor(DIM, BG);
        scr.drawString(e.hhmm, X0 + 4, y + 4);
        scr.fillCircle(X0 + 72, y + 13, 4, c);
        scr.setTextColor(e.st == 1 ? 0xC4CED6u : c, BG);
        scr.drawString(ellipsize(scr, e.text, CW - 92), X0 + 86, y + 4);
    }
    // el prompt al pie, con cursor que parpadea
    int py = Y1 - 26;
    String pr = "hermes --watch";
    int pw = scr.textWidth("$ " + pr);
    int px = CX - pw / 2 - 6;
    scr.setTextColor(GREEN, BG);
    scr.drawString("$", px, py);
    scr.setTextColor(DIM, BG);
    scr.drawString(" " + pr, px + scr.textWidth("$"), py);
    cursorX = px + pw + 6;
    cursorY = py;
}

static void drawConfirm(Model &m, uint32_t now) {
    header("permiso", AMBER, String((int)((m.confirmUntil > now ? m.confirmUntil - now : 0) / 1000)) + " s para decidir", now);
    useFont(t43m);
    static String q[3];
    int nq = wrap(scr, m.question, CW, q, 2);
    scr.setTextColor(AMBER, BG);
    scr.setTextDatum(textdatum_t::top_center);
    for (int i = 0; i < nq; i++) scr.drawString(q[i], CX, Y0 + i * 32);
    scr.setTextDatum(textdatum_t::top_left);
    int py = Y0 + nq * 32 + 8;
    const int bottom = Y1 - 72;
    scr.fillRoundRect(X0 - 10, py, CW + 20, bottom - py, 12, PANEL);
    useFont(t43mono);
    static String lines[40];
    int n = 0;
    const int perLine = (CW - 30) / 11;
    int from = 0;
    String p = m.preview;
    while (from <= (int)p.length() && n < 40) {
        int nl = p.indexOf('\n', from);
        if (nl < 0) nl = p.length();
        String part = p.substring(from, nl);
        if (!part.length()) lines[n++] = "";
        else n += wrapChars(part, perLine, lines + n, 40 - n);
        from = nl + 1;
    }
    const int maxL = (bottom - py - 16) / 22;
    scroll = constrain(scroll, 0, max(0, n - maxL));
    for (int i = 0; i < maxL && scroll + i < n; i++) {
        if (scroll + i == 0) { scr.setTextColor(GREEN, PANEL); scr.drawString("$", X0 + 2, py + 8); }
        scr.setTextColor(INK, PANEL);
        scr.drawString(lines[scroll + i], X0 + 20, py + 8 + i * 22);
    }
    for (int i = 0; i < m.nOptions; i++) button(rowButton(i, m.nOptions), 0, m.options[i], optionColor(m.options[i]), 0xFFFFFFu);
}

// --- página 2: el grafo de Obsidian --------------------------------------------------------
static const uint32_t GROUP_COL[] = {0x7AA8FF, 0x5CF08A, 0xFFB020, 0xFF7AA8, 0x40E0C0, 0xC4CED6, 0xFFD780, 0xFF8C5A};
static int16_t gsx[MAX_GNODES], gsy[MAX_GNODES];
static const int G_X0 = 88, G_X1 = SCR_W - 88, G_Y0 = 112, G_Y1 = 374;

static uint32_t groupCol(int g) { return g < 0 ? 0x3A4854u : GROUP_COL[g % 8]; }
static int nodeR(const GraphNode &n) { return 3 + min((int)n.deg, 14) / 2; }

#ifdef BOARD_RING
// El grafo como un globo 3D que gira: cada nota es un punto en una esfera (las más enlazadas, hacia el núcleo),
// con profundidad (tamaño y brillo), meridianos de fondo y la nota más conectada que pasa por delante rotulada.
static const Box GLOBE = {62, 76, 342, 348};      // lo único que cambia cuadro a cuadro en la página del globo
// Dos lienzos: mientras el segundo núcleo reescala y manda al panel el cuadro recién dibujado, aquí se dibuja
// el siguiente en el otro. Solo lo usa el globo; el resto de páginas pinta y manda como siempre.
static uint16_t *cv[2] = {nullptr, nullptr};
static uint8_t cvCur = 0;
static bool cvStale = true;                       // el otro lienzo no tiene lo fijo de esta página (cápsula, borde, puntos)
static volatile bool flushBusy = false;
static const uint16_t *volatile flushSrc = nullptr;
static TaskHandle_t flushTask = nullptr;
static volatile uint8_t flushJob = 0;             // 0: recuadro del globo · 1: el anillo del borde
static void flushRing();
static void flushWorker(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (flushJob == 1) flushRing();
        else lcd->flushRaw(flushSrc, GLOBE.x, GLOBE.y, GLOBE.w, GLOBE.h);
        flushBusy = false;
    }
}
static inline void flushWait() { while (flushBusy) delay(1); }
static void drawGraph3D(Model &m, uint32_t now, bool withChip = true) {
    if (withChip) chip("obsidian", VIOLET, now);
    if (!m.gN) {
        useFont(t43mono);
        scr.setTextColor(DIM, BG);
        scr.setTextDatum(textdatum_t::middle_center);
        scr.drawString("esperando el grafo…", CX, CY);
        scr.setTextDatum(textdatum_t::top_left);
        return;
    }
    auto ext = [](size_t n) { return heap_caps_calloc(n, 1, MALLOC_CAP_SPIRAM); };      // tablas en PSRAM
    static float *ux = (float *)ext(4 * MAX_GNODES * sizeof(float)), *uy = ux + MAX_GNODES, *uz = uy + MAX_GNODES, *pz = uz + MAX_GNODES;
    static float *fx = (float *)ext(3 * 150 * sizeof(float)), *fy = fx + 150, *fz = fy + 150;
    static int *order = (int *)ext(2 * MAX_GNODES * sizeof(int)), *byDeg = order + MAX_GNODES;
    static bool *nb = (bool *)ext(MAX_GNODES);
    if (!ux || !fx || !order || !nb) return;
    static uint32_t built = UINT32_MAX;
    if (built != m.gVersion) {                         // la posición en la esfera sale del plano que manda el servidor
        built = m.gVersion;
        for (int i = 0; i < m.gN; i++) {
            float lon = m.gNodes[i].x / 1000.0f * 6.2832f, lat = (0.5f - m.gNodes[i].y / 1000.0f) * 2.67f;
            float r = 1.0f - 0.42f * min((int)m.gNodes[i].deg, 14) / 14.0f;
            ux[i] = r * cosf(lat) * cosf(lon); uy[i] = r * sinf(lat); uz[i] = r * cosf(lat) * sinf(lon);
        }
    }
    static float yaw = 0;
    static uint32_t tPrev = 0;
    yaw += (tPrev ? min<uint32_t>(now - tPrev, 200) : 0) * (graphSel >= 0 ? 0.00006f : 0.00026f);   // tocada, casi quieta
    static uint32_t tEnter = 0;
    if (!tPrev || now - tPrev > 600) tEnter = now;      // se acaba de abrir la página: el grafo estalla desde el centro
    tPrev = now;
    float in = min(1.0f, (now - tEnter) / 900.0f);
    const float grow = easeOutBack(in), fade = min(1.0f, in * 1.6f);
    const float cy_ = cosf(yaw), sy_ = sinf(yaw), ct = cosf(0.38f), st = sinf(0.38f);
    const int R = 132, OY = CY + 6;
    // esfera holográfica: 150 puntos repartidos (espiral de Fibonacci) que giran con el grafo y le dan volumen
    static bool fib = false;
    if (!fib) {
        fib = true;
        for (int i = 0; i < 150; i++) {
            float y = 1 - 2 * (i + 0.5f) / 150, r = sqrtf(1 - y * y), a = i * 2.39996f;
            fx[i] = r * cosf(a); fy[i] = y; fz[i] = r * sinf(a);
        }
    }
    const float yawS = yaw * 0.6f, cs = cosf(yawS), ss = sinf(yawS);          // la cáscara gira más lenta: paralaje
    for (int i = 0; i < 150; i++) {
        float x = fx[i] * cs + fz[i] * ss, z = -fx[i] * ss + fz[i] * cs;
        float y = fy[i] * ct - z * st;
        z = fy[i] * st + z * ct;
        float k = 1.0f / (1.0f - z * 0.26f), f = (0.5f + 0.5f * z) * fade;
        int px = CX + (int)(x * (R + 10) * k * grow), py = OY - (int)(y * (R + 10) * k * grow);
        uint32_t c = mix(BG, i % 5 == 0 ? VIOLET : 0x3C9AC8u, 0.16f + 0.84f * f * f);
        if (z > 0.2f) scr.fillRect(px, py, 2, 2, c); else scr.drawPixel(px, py, c);
    }
    // paralelos de la esfera (tres) y dos arcos que orbitan por fuera
    for (int k = -1; k <= 1; k++) {
        float lat = k * 0.72f, rr = (R + 10) * cosf(lat) * grow;
        scr.drawEllipse(CX, OY - (int)((R + 10) * sinf(lat) * ct * grow), (int)rr, max(1, (int)(rr * st)), mix(BG, 0x2A6C98u, 0.70f * fade));
    }
    float orb = fmodf(now / 22.0f, 360.0f);
    for (int k = 0; k < 2; k++) {
        float a0 = fmodf(orb + k * 180, 360.0f);
        uint32_t c = mix(BG, k ? CYAN : VIOLET, 0.75f * fade);
        if (a0 + 46 <= 360) scr.fillArc(CX, OY, R + 25, R + 21, a0, a0 + 46, c);
        else { scr.fillArc(CX, OY, R + 24, R + 22, a0, 360, c); scr.fillArc(CX, OY, R + 24, R + 22, 0, a0 + 46 - 360, c); }
    }
    for (int k = 0; k < 3; k++) {                       // meridianos que giran con el grafo
        int w = (int)((R + 10) * fabsf(cosf(yaw + k * 1.0472f)) * grow);
        if (w > 3) scr.drawEllipse(CX, OY, w, (int)((R + 10) * grow), mix(BG, 0x2A6C98u, 0.50f * fade));
    }
    for (int i = 0; i < m.gN; i++) {
        float x = ux[i] * cy_ + uz[i] * sy_, z = -ux[i] * sy_ + uz[i] * cy_;
        float y = uy[i] * ct - z * st;
        z = uy[i] * st + z * ct;
        float k = 1.0f / (1.0f - z * 0.26f);
        gsx[i] = CX + (int)(x * R * k * grow);
        gsy[i] = OY - (int)(y * R * k * grow);
        pz[i] = z;
    }
    for (int i = 0; i < m.gN; i++) nb[i] = false;
    if (graphSel >= 0)
        for (int e = 0; e < m.gE; e++) {
            if (m.gEdges[e][0] == graphSel) nb[m.gEdges[e][1]] = true;
            if (m.gEdges[e][1] == graphSel) nb[m.gEdges[e][0]] = true;
        }
    for (int pass = 0; pass < 2; pass++)
        for (int e = 0; e < m.gE; e++) {
            int a = m.gEdges[e][0], b = m.gEdges[e][1];
            bool hot = graphSel >= 0 && (a == graphSel || b == graphSel);
            if (hot != (pass == 1)) continue;
            float f = 0.5f + 0.25f * (pz[a] + pz[b]);                  // 0 al fondo, 1 delante
            if (!hot && f < 0.18f) continue;
            scr.drawLine(gsx[a], gsy[a], gsx[b], gsy[b],
                         hot ? mix(BG, VIOLET, 0.45f + 0.55f * f) : mix(BG, e % 3 ? 0x4C6E88u : 0x6A5CB0u, (graphSel >= 0 ? 0.25f : 0.80f) * f * fade));
            // un pulso de luz que viaja por el enlace (cada uno a su ritmo); por los de la nota tocada, todos
            if (in >= 1 && (hot || (graphSel < 0 && f > 0.35f && e % 2 == 0))) {
                float t = fmodf(now / (hot ? 900.0f : 1700.0f) + e * 0.377f, 1.0f);
                int qx = gsx[a] + (int)((gsx[b] - gsx[a]) * t), qy = gsy[a] + (int)((gsy[b] - gsy[a]) * t);
                uint32_t c = hot ? 0xE8DCFFu : mix(BG, 0xA8E8FFu, 0.35f + 0.65f * f);
                scr.fillCircle(qx, qy, hot ? 3 : 2, mix(BG, c, 0.35f));
                scr.fillRect(qx - 1, qy - 1, hot ? 3 : 2, hot ? 3 : 2, c);
            }
        }
    // nodos, de atrás hacia delante
    for (int i = 0; i < m.gN; i++) order[i] = i;
    std::sort(order, order + m.gN, [&](int a, int b) { return pz[a] < pz[b]; });
    int focus = -1;                                     // la más enlazada de las que están delante
    for (int k = 0; k < m.gN; k++) {
        int i = order[k];
        float f = 0.5f + 0.5f * pz[i], sc = 1.0f / (1.0f - pz[i] * 0.26f);
        int r = max(2, (int)lroundf(nodeR(m.gNodes[i]) * sc * 0.9f));
        bool dim = graphSel >= 0 && i != graphSel && !nb[i];
        uint32_t c = mix(BG, dim ? 0x34424Eu : groupCol(m.gNodes[i].group), 0.22f + 0.78f * f);
        if (i == graphSel) scr.fillCircle(gsx[i], gsy[i], r + 5, 0x3A2E5Cu);
        else if (!dim && f > 0.45f) {                   // halo: dos capas, y las muy enlazadas laten
            float beat = m.gNodes[i].deg >= 6 ? 0.5f + 0.5f * sinf(now / 380.0f + i) : 0;
            scr.fillCircle(gsx[i], gsy[i], r + 5 + (int)(3 * beat), mix(BG, c, 0.10f + 0.08f * beat));
            scr.fillCircle(gsx[i], gsy[i], r + 2, mix(BG, c, 0.32f));
        }
        scr.fillCircle(gsx[i], gsy[i], r, c);
        if (!dim && f > 0.6f && r >= 4) scr.fillCircle(gsx[i] - r / 3, gsy[i] - r / 3, max(1, r / 3), mix(c, 0xFFFFFFu, 0.55f));   // brillo
        if (pz[i] > 0.25f && m.gNodes[i].deg > 0 && (focus < 0 || m.gNodes[i].deg * (0.5f + pz[i]) > m.gNodes[focus].deg * (0.5f + pz[focus])))
            focus = i;
        if (pz[i] < -0.1f) gsx[i] = -1000;              // las de detrás no se pueden tocar
    }
    // rótulos: la tocada y sus vecinas de delante, o las más enlazadas que pasan por delante
    for (int i = 0; i < m.gN; i++) byDeg[i] = i;
    std::sort(byDeg, byDeg + m.gN, [&](int a, int b) { return m.gNodes[a].deg > m.gNodes[b].deg; });
    useFont(t43xs);
    static Box placed[8];
    int np = 0;
    for (int k = 0; k < m.gN && np < 5; k++) {
        int i = byDeg[k];
        if (gsx[i] < 0 || pz[i] < 0.3f || !m.gNodes[i].deg) continue;
        if (graphSel >= 0 && i != graphSel && !nb[i]) continue;
        String l = m.gNodes[i].label;
        if (utf8Len(l) > 14) l = utf8Prefix(l, 13) + "…";
        int w = scr.textWidth(l) + 8, h = 18, r = nodeR(m.gNodes[i]);
        Box b = {constrain(gsx[i] - w / 2, X0 - 14, X1 + 14 - w), gsy[i] + r + 4, w, h};
        if (b.y + h > 392) b.y = gsy[i] - r - 4 - h;
        bool clash = b.y < 82;
        for (int q = 0; q < np && !clash; q++)
            clash = b.x < placed[q].x + placed[q].w && placed[q].x < b.x + b.w && b.y < placed[q].y + placed[q].h && placed[q].y < b.y + b.h;
        if (clash && i != graphSel) continue;
        placed[np++] = b;
        float f = min(1.0f, (pz[i] - 0.3f) * 3);        // aparece al venir hacia delante
        scr.fillRoundRect(b.x, b.y, b.w, b.h, 4, i == graphSel ? 0x2A2248u : 0x0A1118u);
        scr.setTextColor(mix(0x0A1118u, i == graphSel ? INK : 0xB4C0CAu, f));
        scr.drawString(l, b.x + 4, b.y + 1);
    }
    // datos: abajo, la nota en foco (o la tocada) con sus enlaces y su carpeta; debajo, el total
    int show = graphSel >= 0 ? graphSel : focus;
    scr.setTextDatum(textdatum_t::middle_center);
    if (show >= 0) {
        const GraphNode &n = m.gNodes[show];
        String g = n.group >= 0 && n.group < m.gG ? m.gGroups[n.group] : String();
        useFont(t43s);
        scr.setTextColor(graphSel >= 0 ? INK : 0xC8D2DAu, BG);
        scr.drawString(ellipsize(scr, n.label, 210), CX, 392);
        useFont(t43xs);
        scr.setTextColor(groupCol(n.group), BG);
        scr.drawString(ellipsize(scr, String(n.deg) + (n.deg == 1 ? " enlace" : " enlaces") + (g.length() ? " · " + g : String()), 190), CX, 412);
    }
    useFont(t43xs);
    scr.setTextColor(MUTED, BG);
    scr.drawString(String((int)(m.gNotes * min(1.0f, in * 1.2f))) + " notas · " + (int)(m.gLinks * min(1.0f, in * 1.2f)) + " enlaces", CX, 84);
    scr.setTextDatum(textdatum_t::top_left);
}
#endif

static void drawGraph(Model &m) {
#ifdef BOARD_RING
    drawGraph3D(m, millis());
    return;
#endif
    header("obsidian", VIOLET, m.gN ? String(m.gNotes) + " notas · " + m.gLinks + " enlaces" : "");
    if (!m.gN) {
        useFont(t43mono);
        scr.setTextColor(DIM, BG);
        scr.setTextDatum(textdatum_t::middle_center);
        scr.drawString("esperando el grafo…", CX, CY);
        scr.setTextDatum(textdatum_t::top_left);
        return;
    }
    for (int i = 0; i < m.gN; i++) {
        gsx[i] = G_X0 + (int32_t)m.gNodes[i].x * (G_X1 - G_X0) / 1000;
        gsy[i] = G_Y0 + (int32_t)m.gNodes[i].y * (G_Y1 - G_Y0) / 1000;
    }
    static bool nb[MAX_GNODES];
    for (int i = 0; i < m.gN; i++) nb[i] = false;
    if (graphSel >= 0)
        for (int e = 0; e < m.gE; e++) {
            if (m.gEdges[e][0] == graphSel) nb[m.gEdges[e][1]] = true;
            if (m.gEdges[e][1] == graphSel) nb[m.gEdges[e][0]] = true;
        }
    for (int pass = 0; pass < 2; pass++)
        for (int e = 0; e < m.gE; e++) {
            int a = m.gEdges[e][0], b = m.gEdges[e][1];
            bool hot = graphSel >= 0 && (a == graphSel || b == graphSel);
            if (hot != (pass == 1)) continue;
            scr.drawLine(gsx[a], gsy[a], gsx[b], gsy[b], hot ? VIOLET : graphSel >= 0 ? 0x141E28u : 0x2A3A48u);
        }
    for (int i = 0; i < m.gN; i++) {
        int r = nodeR(m.gNodes[i]);
        bool dim = graphSel >= 0 && i != graphSel && !nb[i];
        if (i == graphSel) scr.fillCircle(gsx[i], gsy[i], r + 4, 0x3A2E5Cu);
        scr.fillCircle(gsx[i], gsy[i], r, dim ? 0x26323Cu : groupCol(m.gNodes[i].group));
    }
    // nombres: los más conectados (o la nota tocada y sus vecinas), sin pisarse
    static int order[MAX_GNODES];
    for (int i = 0; i < m.gN; i++) order[i] = i;
    std::sort(order, order + m.gN, [&](int a, int b) { return m.gNodes[a].deg > m.gNodes[b].deg; });
    if (graphSel >= 0) std::stable_partition(order, order + m.gN, [&](int i) { return i == graphSel; });
    useFont(t43xs);
    static Box placed[MAX_GNODES];
    int np = 0, shown = 0;
    for (int k = 0; k < m.gN; k++) {
        int i = order[k];
        bool want = graphSel >= 0 ? (i == graphSel || nb[i]) : shown < 8 && m.gNodes[i].deg > 0;
        if (!want) continue;
        String l = m.gNodes[i].label;
        if (utf8Len(l) > 16) l = utf8Prefix(l, 15) + "…";
        int w = scr.textWidth(l) + 8, h = 18, r = nodeR(m.gNodes[i]);
        int lx = constrain(gsx[i] - w / 2, X0 - 10, X1 + 10 - w);
        Box cand[2] = {{lx, gsy[i] + r + 2, w, h}, {lx, gsy[i] - r - 2 - h, w, h}};
        int pick = -1;
        for (int c = 0; c < 2 && pick < 0; c++) {
            Box b = cand[c];
            if (b.y < 96 || b.y + b.h > 400) continue;
            bool clash = false;
            for (int q = 0; q < np && !clash; q++)
                clash = b.x < placed[q].x + placed[q].w && placed[q].x < b.x + b.w &&
                        b.y < placed[q].y + placed[q].h && placed[q].y < b.y + b.h;
            if (!clash) pick = c;
        }
        if (pick < 0 && i == graphSel) pick = 0;
        if (pick < 0) continue;
        Box b = cand[pick];
        placed[np++] = b;
        shown++;
        scr.fillRoundRect(b.x, b.y, b.w, b.h, 4, i == graphSel ? 0x2A2248u : 0x0D151Cu);
        scr.setTextColor(i == graphSel ? INK : 0xAEBAC4u);
        scr.drawString(l, b.x + 4, b.y + 1);
    }
    if (graphSel >= 0) {                              // pie: la nota tocada
        const GraphNode &n = m.gNodes[graphSel];
        useFont(t43s);
        scr.setTextColor(INK, BG);
        scr.setTextDatum(textdatum_t::middle_center);
        scr.drawString(ellipsize(scr, n.label, 250), CX, 410);
        scr.setTextDatum(textdatum_t::top_left);
    }
}

static int graphHit(Model &m, int px, int py) {
    int best = -1, bd = 26 * 26;
    for (int i = 0; i < m.gN; i++) {
        int dx = gsx[i] - px, dy = gsy[i] - py, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

// --- splash ---------------------------------------------------------------------------------
// --- ajustes: por dónde habla con el servidor y el interruptor de Tailscale ------------------
static uint8_t BRIGHT = 200;                  // ajustable (ajustes → brillo)
static struct { int pct = -1; bool usb = true, chg = false, ok = false; } batt;
// --- ajustes: volumen, brillo, reposo, Tailscale y apagar. Se guardan en la placa ----------------
#include <Preferences.h>
static Preferences uiPrefs;
static uint16_t sleepS = 30;                   // segundos sin uso hasta el reloj de reposo
static void settingsLoad() {
    static bool done = false;
    if (done) return;
    done = true;
    uiPrefs.begin("ui", false);
    BRIGHT = uiPrefs.getUChar("bri", 200);
    sleepS = uiPrefs.getUShort("sleep", 30);
    if (uiPrefs.isKey("vol")) audioSetVolume(uiPrefs.getUChar("vol", 70));
}
static const Box VOL_ROW = {X0 - 4, 104, CW + 8, 52}, BRI_ROW = {X0 - 4, 162, CW + 8, 52},
                 SLP_ROW = {X0 - 4, 220, CW + 8, 46}, TS_ROW = {X0 - 4, 272, CW + 8, 50}, OFF_ROW = {CX - 86, 332, 172, 40};
static uint32_t tOffHint = 0;
static String settingsSig() {
    return String(netTsOn()) + netTsState() + netViaTs() + netViaBle() + model.wifi + model.server + netTsIp() +
           audioVolume() + "|" + BRIGHT + "|" + sleepS + "|" + (millis() - tOffHint < 2500);
}
static void slider(const Box &b, const char *name, int pct, uint32_t col) {
    useFont(t43xs);
    scr.setTextDatum(textdatum_t::top_left);
    scr.setTextColor(MUTED, BG);
    scr.drawString(name, b.x + 6, b.y + 2);
    scr.setTextDatum(textdatum_t::top_right);
    scr.setTextColor(INK, BG);
    scr.drawString(String(pct) + " %", b.x + b.w - 6, b.y + 2);
    int ty = b.y + 34, tw = b.w - 12, fx = b.x + 6 + tw * pct / 100;
    scr.fillRoundRect(b.x + 6, ty - 4, tw, 8, 4, SEG2);
    scr.fillRoundRect(b.x + 6, ty - 4, max(8, fx - b.x - 6), 8, 4, col);
    scr.fillCircle(fx, ty, 11, BG);
    scr.fillCircle(fx, ty, 9, col);
    scr.setTextDatum(textdatum_t::top_left);
}
static void drawSettings(Model &m, uint32_t now) {
    // arriba, por dónde habla con Hermes
    const bool ts = netViaTs();
    String via = netViaBle() ? "Bluetooth" : !m.wifi ? "sin WiFi" : !m.server ? "buscando…" : ts ? "Tailscale" : "WiFi local";
    chip(via, m.server ? (netViaBle() ? BLUE : ts ? VIOLET : TEAL) : AMBER, now);
    slider(VOL_ROW, "VOLUMEN", audioVolume(), CYAN);
    slider(BRI_ROW, "BRILLO", (int)lroundf(BRIGHT * 100 / 255.0f), AMBER);
    // reposo: tres opciones
    useFont(t43xs);
    scr.setTextDatum(textdatum_t::middle_left);
    scr.setTextColor(MUTED, BG);
    scr.drawString("REPOSO", SLP_ROW.x + 6, SLP_ROW.y + SLP_ROW.h / 2);
    static const uint16_t opt[] = {30, 60, 300};
    static const char *lab[] = {"30 s", "1 min", "5 min"};
    scr.setTextDatum(textdatum_t::middle_center);
    for (int i = 0; i < 3; i++) {
        int w = 66, x = SLP_ROW.x + SLP_ROW.w - 6 - (3 - i) * (w + 6) + 6, y = SLP_ROW.y + 6;
        bool on = sleepS == opt[i];
        scr.fillRoundRect(x, y, w, 34, 17, on ? mix(BG, VIOLET, 0.55f) : SEG);
        scr.setTextColor(on ? INK : MUTED, on ? mix(BG, VIOLET, 0.55f) : SEG);
        scr.drawString(lab[i], x + w / 2, y + 18);
    }
    // Tailscale
    const int st = netTsState();                       // 0 apagado · 1 sin clave · 2 conectando · 3 dentro
    const Box b = TS_ROW;
    scr.fillRoundRect(b.x, b.y, b.w, b.h, 16, PANEL);
    useFont(t43s);
    scr.setTextDatum(textdatum_t::middle_left);
    scr.setTextColor(INK, PANEL);
    scr.drawString("Tailscale", b.x + 16, b.y + 17);
    useFont(t43xs);
    static const char *txt[] = {"solo en casa", "falta la clave", "entrando…", ""};
    String sub = st == 3 ? netTsIp() : String(txt[st]);
    scr.setTextColor(st == 3 ? VIOLET : st == 0 ? MUTED : AMBER, PANEL);
    scr.drawString(ellipsize(scr, sub, b.w - 120), b.x + 16, b.y + 37);
    const int sw = 64, sh = 32, sx = b.x + b.w - sw - 14, sy = b.y + (b.h - sh) / 2;
    const bool on = netTsOn();
    scr.fillRoundRect(sx, sy, sw, sh, sh / 2, on ? (st == 3 ? VIOLET : AMBER) : SEG2);
    scr.fillCircle(on ? sx + sw - sh / 2 : sx + sh / 2, sy + sh / 2, sh / 2 - 5, on ? BG : MUTED);
    // apagar: hay que mantenerlo, un toque solo lo recuerda
    const bool hint = now - tOffHint < 2500;
    scr.drawRoundRect(OFF_ROW.x, OFF_ROW.y, OFF_ROW.w, OFF_ROW.h, OFF_ROW.h / 2, hint ? RED : mix(BG, RED, 0.5f));
    useFont(hint ? t43xs : t43s);
    scr.setTextDatum(textdatum_t::middle_center);
    scr.setTextColor(hint ? RED : mix(INK, RED, 0.5f), BG);
    scr.drawString(hint ? "mantén para apagar" : "Apagar", CX, OFF_ROW.y + OFF_ROW.h / 2 + 1);
    useFont(t43xs);
    scr.setTextColor(DIM, BG);
#ifdef BOARD_RING
    String foot = String("Pana ") + FW_VERSION + (batt.pct >= 0 ? String(" · ") + batt.pct + " %" : String());
#else
    String foot = String("Pana ") + FW_VERSION;
#endif
    scr.drawString(foot, CX, 392);
    scr.setTextDatum(textdatum_t::top_left);
}
static void settingsTap(int x, int y, uint32_t dt) {
    auto pctAt = [&](const Box &b) { return constrain((x - b.x - 6) * 100 / (b.w - 12), 0, 100); };
    if (inside(VOL_ROW, x, y)) {
        int v = (pctAt(VOL_ROW) + 2) / 5 * 5;
        audioSetVolume(v);
        uiPrefs.putUChar("vol", v);
        audioBeep();                                   // se oye a cuánto queda
    } else if (inside(BRI_ROW, x, y)) {
        BRIGHT = (uint8_t)constrain(pctAt(BRI_ROW) * 255 / 100, 25, 255);      // nunca a oscuras del todo
        uiPrefs.putUChar("bri", BRIGHT);
        lcd->setBrightness(BRIGHT);
    } else if (inside(SLP_ROW, x, y)) {
        int rel = x - (SLP_ROW.x + SLP_ROW.w - 3 * 72);
        if (rel >= 0) {
            static const uint16_t opt[] = {30, 60, 300};
            sleepS = opt[min(2, rel / 72)];
            uiPrefs.putUShort("sleep", sleepS);
        }
    } else if (inside(TS_ROW, x, y)) {
        netTsSet(!netTsOn());
    } else if (inside(OFF_ROW, x, y)) {
        if (dt > 900) {
#ifdef BOARD_RING
            extern void ringPowerOff();
            uiSplash("Apagando…", "Pulsa el botón para encenderla");
            delay(900);
            ringPowerOff();
#endif
        } else tOffHint = millis();
    }
    pageDirty = true;
}

// --- tareas: lo que Hermes tiene entre manos y lo último que terminó ----------------------------
static String ageText(uint32_t secs) {
    if (secs < 60) return String(secs) + " s";
    if (secs < 3600) return String(secs / 60) + " min";
    return String(secs / 3600) + " h";
}
static void drawTasks(Model &m, uint32_t now) {
    chip(m.nTasksRun ? String(m.nTasksRun) + (m.nTasksRun == 1 ? " en curso" : " en curso") : String("tareas"),
         m.nTasksRun ? AMBER : MUTED, now);
    if (!m.nTasks) {
        scr.setTextDatum(textdatum_t::middle_center);
        scr.drawCircle(CX, CY - 20, 26, DIM);
        for (int d = 0; d < 3; d++) { scr.drawLine(CX - 11, CY - 20 + d, CX - 3, CY - 12 + d, DIM); scr.drawLine(CX - 3, CY - 12 + d, CX + 12, CY - 28 + d, DIM); }
        useFont(t43s);
        scr.setTextColor(MUTED, BG);
        scr.drawString("Hermes está libre", CX, CY + 36);
        scr.setTextDatum(textdatum_t::top_left);
        return;
    }
    const int rowH = 64, x = X0 - 6, w = CW + 12;
    int y = 92;
    for (int i = 0; i < m.nTasks && i < 4; i++, y += rowH + 6) {
        TaskRow &k = m.tasks[i];
        uint32_t col = k.run ? AMBER : k.ok ? GREEN : RED;
        scr.fillRoundRect(x, y, w, rowH, 14, k.run ? PANEL2 : PANEL);
        if (k.run) {
            scr.fillRoundRect(x, y + 10, 4, rowH - 20, 2, col);
            float ph = 0.5f + 0.5f * sinf(now / 300.0f);
            scr.fillCircle(x + 24, y + 20, 8, mix(PANEL2, col, 0.20f + 0.25f * ph));
            scr.fillCircle(x + 24, y + 20, 4, col);
        } else {
            scr.drawCircle(x + 24, y + 20, 8, col);
            if (k.ok) { scr.drawLine(x + 20, y + 20, x + 23, y + 23, col); scr.drawLine(x + 23, y + 23, x + 28, y + 16, col); }
            else { scr.drawLine(x + 21, y + 17, x + 27, y + 23, col); scr.drawLine(x + 27, y + 17, x + 21, y + 23, col); }
        }
        uint32_t bg = k.run ? PANEL2 : PANEL;
        useFont(t43mono);
        scr.setTextDatum(textdatum_t::middle_right);
        scr.setTextColor(k.run ? col : MUTED, bg);
        String when = k.run ? ageText((now - k.t0ms) / 1000) : "hace " + ageText((now - k.t0ms) / 1000);
        scr.drawString(when, x + w - 14, y + 21);
        int wWhen = scr.textWidth(when);
        useFont(t43s);
        scr.setTextDatum(textdatum_t::middle_left);
        scr.setTextColor(k.run ? INK : 0xB8C4CCu, bg);
        scr.drawString(ellipsize(scr, k.canal, w - 64 - wWhen), x + 42, y + 21);
        useFont(t43xs);
        scr.setTextColor(MUTED, bg);
        String sub = k.run && k.last.length() ? k.last + (k.n > 1 ? String(" · ") + k.n + " pasos" : String()) : k.msg;
        if (!k.run && k.secs >= 1) sub = ageText((uint32_t)k.secs) + " · " + sub;
        scr.drawString(ellipsize(scr, sub, w - 40), x + 20, y + 46);
    }
    scr.setTextDatum(textdatum_t::top_left);
}

// --- homelab: la EVO (donde vive Pana) y el Beelink (donde corren los contenedores) ----------------
static uint32_t loadColor(float v, float warn, float bad) { return v >= bad ? RED : v >= warn ? AMBER : TEAL; }
static void gauge(int x, int y, int w, const char *name, float v, const String &txt, uint32_t col) {
    useFont(t43xs);
    scr.setTextDatum(textdatum_t::top_left);
    scr.setTextColor(MUTED, BG);
    scr.drawString(name, x, y);
    useFont(t43s);
    scr.setTextColor(INK, BG);
    scr.drawString(txt, x, y + 16);
    scr.fillRoundRect(x, y + 40, w, 5, 2, SEG2);
    scr.fillRoundRect(x, y + 40, max(4, (int)(w * constrain(v, 0.0f, 100.0f) / 100)), 5, 2, col);
}
static void hostHead(int y, const String &name, const String &up, bool ok) {
    scr.fillCircle(X0 + 8, y + 10, 5, ok ? GREEN : RED);
    scr.fillCircle(X0 + 8, y + 10, 8, mix(BG, ok ? GREEN : RED, 0.25f));
    scr.fillCircle(X0 + 8, y + 10, 4, ok ? GREEN : RED);
    useFont(t43s);
    scr.setTextDatum(textdatum_t::top_left);
    scr.setTextColor(INK, BG);
    scr.drawString(name, X0 + 24, y);
    useFont(t43xs);
    scr.setTextDatum(textdatum_t::top_right);
    scr.setTextColor(MUTED, BG);
    scr.drawString(up, X1 - 4, y + 3);
    scr.setTextDatum(textdatum_t::top_left);
}
static void drawLab(Model &m, uint32_t now) {
    Dash &d = m.dash;
    int down = 0;
    for (int i = 0; i < d.nSvc; i++) down += !d.svcOk[i];
    bool allOk = d.have && !down && d.labOk && d.labRun == d.labTotal;
    chip("homelab", !d.have ? MUTED : allOk ? GREEN : AMBER, now);
    if (!d.have) {
        useFont(t43s);
        scr.setTextDatum(textdatum_t::middle_center);
        scr.setTextColor(MUTED, BG);
        scr.drawString("sin datos del servidor", CX, CY);
        scr.setTextDatum(textdatum_t::top_left);
        return;
    }
    const int gw = (CW - 8 - 28) / 3;
    auto row = [&](int y, float cpu, float ram, float temp) {
        gauge(X0 + 4, y, gw, "CPU", cpu, String((int)lroundf(cpu)) + " %", loadColor(cpu, 75, 92));
        gauge(X0 + 4 + gw + 14, y, gw, "MEMORIA", ram, String((int)lroundf(ram)) + " %", loadColor(ram, 85, 95));
        if (temp >= 0) gauge(X0 + 4 + 2 * (gw + 14), y, gw, "TEMP", temp, String((int)lroundf(temp)) + " °C", loadColor(temp, 75, 88));
    };
    // EVO-X2
    hostHead(90, d.host.length() ? d.host : String("EVO-X2"), d.up, !down);
    row(118, d.cpu, d.ram, d.temp);
    useFont(t43xs);
    scr.setTextColor(down ? AMBER : MUTED, BG);
    String svc = down ? String() : String(d.nSvc) + " servicios en marcha";
    if (down) for (int i = 0; i < d.nSvc; i++) if (!d.svcOk[i]) svc += (svc.length() ? ", " : "caído: ") + d.svcName[i];
    scr.drawString(ellipsize(scr, svc, CW - 8 - d.nSvc * 13), X0 + 4, 172);
    for (int i = 0; i < d.nSvc; i++) scr.fillCircle(X1 - 8 - (d.nSvc - 1 - i) * 13, 180, 4, d.svcOk[i] ? GREEN : RED);
    scr.drawFastHLine(X0 + 4, 200, CW - 8, LINE);
    // Beelink
    if (!d.labOk) {
        hostHead(212, "Beelink", "", false);
        useFont(t43xs);
        scr.setTextColor(MUTED, BG);
        scr.drawString("sin respuesta del homelab", X0 + 4, 244);
        return;
    }
    bool contOk = d.labRun == d.labTotal;
    hostHead(212, "Beelink", d.labUp, true);
    row(240, d.labCpu, d.labRam, d.labTemp);
    useFont(t43xs);
    scr.setTextColor(MUTED, BG);
    scr.drawString("CONTENEDORES", X0 + 4, 298);
    useFont(t43s);
    scr.setTextColor(INK, BG);
    scr.drawString(String(d.labRun) + " / " + d.labTotal, X0 + 4, 314);
    int bx = X0 + 110, bw = X1 - 4 - bx;
    scr.fillRoundRect(bx, 324, bw, 6, 3, mix(BG, RED, contOk ? 0.0f : 0.45f));
    if (contOk) scr.fillRoundRect(bx, 324, bw, 6, 3, SEG2);
    if (d.labTotal) scr.fillRoundRect(bx, 324, max(4, bw * d.labRun / d.labTotal), 6, 3, contOk ? GREEN : TEAL);
    useFont(t43xs);
    String parados;
    for (int i = 0; i < d.nLabDown; i++) parados += (i ? " · " : "parados: ") + d.labDown[i];
    scr.setTextColor(contOk ? GREEN : AMBER, BG);
    scr.setTextDatum(textdatum_t::top_center);
    scr.drawString(ellipsize(scr, contOk ? String("todo en marcha") : parados, CW - 30), CX, 346);
    if (d.labBk >= 0) {
        scr.setTextColor(d.labBk ? RED : MUTED, BG);
        scr.drawString(d.labBk ? String("respaldos: ") + d.labBk + " fallos en 7 días" : String("respaldos del NAS al día"), CX, 368);
    }
    scr.setTextDatum(textdatum_t::top_left);
}

void uiSplash(const char *l1, const char *l2) {
    scr.fillScreen(BG);
    face.disconnected = true;
    face.step(33, millis());
    face.redrawAll();
    face.draw(scr, AV_Y0, AV_H);
    scr.fillArc(CX, CY, CX - 1, CX - 5, 0, 360, SEG2);
    useFont(t43s);
    scr.setTextColor(TEAL, BG);
    scr.setTextDatum(textdatum_t::middle_center);
    scr.drawString(ellipsize(scr, l1, 260), CX, 40);
    scr.fillRect(60, LABEL_Y - 6, SCR_W - 120, 70, BG);
    useFont(t43xs);
    scr.setTextColor(MUTED, BG);
    static String ls[3];
    int n = wrap(scr, l2, 270, ls, 3);
    for (int i = 0; i < n; i++) scr.drawString(ls[i], CX, LABEL_Y + 8 + i * 20);
    scr.setTextDatum(textdatum_t::top_left);
    flushAll();
    drawnVersion = UINT32_MAX;
    pageDirty = true;
}

// --- toques y botón BOOT ---------------------------------------------------------------------
static struct { bool down = false; int x0, y0, x, y; uint32_t t0; bool ptt = false; bool swallow = false; } tch;
static bool bootPtt = false;

// --- pantalla que duerme: baja el brillo a los 45 s sin nada, se apaga a los 2 min --------------
enum Screen : uint8_t { SCR_ON, SCR_DIM, SCR_OFF };
static Screen screen = SCR_ON;
static const uint8_t DIMMED = 40;
static uint32_t lastActive = 0;

#ifdef BOARD_RING
// --- standby de la VIEWE (LCD con retroiluminación: lo que gasta es la luz, luego la CPU y la radio) ---
//   ambiente: reloj a oscuras con la luz al mínimo, CPU a 80 MHz, WiFi en ahorro máximo; se repinta una vez por minuto
//   apagada:  sin luz (solo a batería); sigue conectada, así que un aviso, la voz, un toque, el botón o moverla la despiertan
#include <esp_wifi.h>
extern bool ringBattery(int &pct, bool &usb, bool &charging);
static const uint8_t AMBIENT = 14;
static void lowPower(bool on) {
    setCpuFrequencyMhz(on ? 80 : 240);
    esp_wifi_set_ps(on ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM);
}
static void drawAmbient(Model &m) {
    scr.fillScreen(0x000000u);
    // el borde es la batería: un arco desde las 12
    const int r0 = RING_OUT - 3, r1 = RING_OUT - 8;
    scr.fillArc(CX, CY, r0, r1, 0, 360, 0x0C1216u);
    if (batt.pct >= 0) {
        uint32_t c = batt.chg ? 0x2C8A50u : batt.pct < 20 ? 0xA03038u : 0x1C6C88u;
        float end = 270 + 360.0f * batt.pct / 100;
        if (end <= 360) scr.fillArc(CX, CY, r0, r1, 270, end, c);
        else { scr.fillArc(CX, CY, r0, r1, 270, 360, c); scr.fillArc(CX, CY, r0, r1, 0, end - 360, c); }
    }
    scr.setTextDatum(textdatum_t::middle_center);
    time_t tt = time(nullptr);
    if (tt > 1700000000) {
        static const char *D[] = {"dom", "lun", "mar", "mié", "jue", "vie", "sáb"};
        static const char *M[] = {"ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sep", "oct", "nov", "dic"};
        struct tm t;
        localtime_r(&tt, &t);
        useFont(t43s);
        scr.setTextColor(0x5A6874u, 0x000000u);
        scr.drawString(String(D[t.tm_wday]) + " " + t.tm_mday + " " + M[t.tm_mon], CX, CY - 92);
    }
    useFont(t43l);
    scr.setTextSize(2.6f);
    scr.setTextColor(0xC4D0D8u, 0x000000u);
    scr.drawString(clockText(), CX, CY - 8);
    scr.setTextSize(1);
    useFont(t43s);
    String b = batt.pct < 0 ? String("USB") : String(batt.pct) + " %" + (batt.chg ? " · cargando" : "");
    scr.setTextColor(batt.pct >= 0 && batt.pct < 20 && !batt.chg ? 0xC04048u : 0x5A6874u, 0x000000u);
    scr.drawString(b, CX, CY + 84);
    if (!m.server) {
        useFont(t43xs);
        scr.setTextColor(0x8A5A20u, 0x000000u);
        scr.drawString(m.wifi ? "sin servidor" : "sin WiFi", CX, CY + 132);
    } else if (m.unread > 0) {
        scr.fillCircle(CX, CY + 134, 15, 0xB07A10u);
        useFont(t43xs);
        scr.setTextColor(0x000000u, 0xB07A10u);
        scr.drawString(m.unread > 9 ? String("9+") : String(m.unread), CX, CY + 135);
    }
    scr.setTextDatum(textdatum_t::top_left);
}
#endif

static bool wake() {                 // devuelve true si estaba apagada (ese toque no cuenta)
#ifdef BOARD_RING
    bool wasOff = screen != SCR_ON;                  // en ambiente tampoco cuenta: el reloj tapa lo que había
    if (wasOff) lowPower(false);
#else
    bool wasOff = screen == SCR_OFF;
#endif
    if (wasOff) pageDirty = true;                    // el panel nunca duerme: solo vuelve el brillo y se repinta
    if (screen != SCR_ON) lcd->setBrightness(BRIGHT);
    screen = SCR_ON;
    lastActive = millis();
    return wasOff;
}

static void send(JsonDocument &d) {
    String s;
    serializeJson(d, s);
    netSend(s);
}

static void sendTouch(const char *target, int x, int y, const char *gesture) {
    JsonDocument d;
    d["type"] = "touch"; d["target"] = target; d["x"] = x; d["y"] = y; d["gesture"] = gesture;
    send(d);
}

static bool onFace(int x, int y) { return page == 0 && y > 60 && y < LABEL_Y + LABEL_H && abs(x - CX) < 160; }

static void handleTouch(Model &m, uint32_t now) {
    // botón físico: mantener = hablar; clic = callar la voz, encender la pantalla o pasar de página
#ifdef BOARD_RING
    extern bool ringKeyDown();
    bool boot = ringKeyDown();
#else
    bool boot = digitalRead(0) == LOW;
#endif
    static uint32_t tKey = 0;
    static bool keyWas = false, keyWoke = false;
    if (boot && !keyWas) { keyWas = true; tKey = now; keyWoke = wake(); }
    if (boot && keyWas && !bootPtt && !m.recording && !m.confirm && now - tKey > 280) {
        bootPtt = true;
        m.recording = true;
        audioStop();
        audioChirp(true);
        netMicStart();
        if (page != 0) setPage(0, true);
    }
    if (!boot && keyWas) {
        keyWas = false;
        if (bootPtt) {
            bootPtt = false;
            m.recording = false;
            netMicStop();
            audioChirp(false);
        } else if (audioPlaying()) audioStop();            // clic: se calla
        else if (!keyWoke && !m.confirm) setPage(page + 1, true);   // clic: otra página
        lastActive = millis();
    }
    lgfx::touch_point_t tp;
    if (lcd->getTouch(&tp)) {
        if (!tch.down) {
            bool woke = wake();
            tch = {true, tp.x, tp.y, tp.x, tp.y, now, false, woke};
            Serial.printf("toque x=%d y=%d\n", tp.x, tp.y);
        }
        tch.x = tp.x; tch.y = tp.y;
        lastActive = millis();
        if (!tch.swallow && onFace(tch.x0, tch.y0) && !m.confirm && !tch.ptt && !bootPtt && now - tch.t0 > PTT_MS &&
            abs(tch.x - tch.x0) < 20 && abs(tch.y - tch.y0) < 20) {
            tch.ptt = true;
            m.recording = true;
            audioChirp(true);
            netMicStart();
            face.set(m.emotion.c_str(), "look_left");
        }
        return;
    }
    if (!tch.down) return;
    tch.down = false;
    int x = tch.x, y = tch.y, dx = x - tch.x0, dy = y - tch.y0;
    uint32_t dt = now - tch.t0;
    if (tch.ptt) { m.recording = false; netMicStop(); audioChirp(false); return; }
    if (tch.swallow) return;                             // solo despertó la pantalla
    if (abs(dx) > 60 && abs(dx) > abs(dy)) {            // desliza: otra página
        if (!m.confirm) setPage(page + (dx < 0 ? 1 : -1), true);
        return;
    }
    if (abs(dx) < 20 && abs(dy) < 20 && !m.confirm && abs(y - CY) < 120 && (x < 72 || x > SCR_W - 72)) {
        setPage(page + (x > CX ? 1 : -1), true);         // toque en el borde, donde están las flechas
        return;
    }
    if (abs(dy) > 40) {                                  // en vertical: scroll de la consola
        scroll = max(0, scroll + (dy < 0 ? 3 : -3));
        return;
    }
    if (page == 1 && m.confirm) {
        for (int i = 0; i < m.nOptions; i++)
            if (inside(rowButton(i, m.nOptions), x, y)) {
                JsonDocument d;
                d["type"] = "confirm_reply"; d["id"] = m.confirmId; d["choice"] = m.options[i];
                send(d);
                return;
            }
        return;
    }
    if (page == P_SET) { settingsTap(x, y, dt); return; }
    if (page == P_TASKS || page == P_LAB) return;
    if (page == P_GRAPH) {
        int hit = graphHit(m, x, y);
        graphSel = hit == graphSel ? -1 : hit;
        graphDirty = true;
        return;
    }
    const char *gesture = dt > 600 ? "long_press" : "tap";
    if (page == 0) {
        if (m.dato && x > DATO_X && x < DATO_X + DATO_W && y > DATO_Y && y < DATO_Y + DATO_H) {
            m.dato = false;                                   // tocar el popup lo cierra
            m.version++;
        } else if (onFace(tch.x0, tch.y0)) {
            face.play(S_WAVE, 1);
            sendTouch("face", x, y, gesture);
        } else if (y < 70 && (hasNews(m) || m.unread)) setPage(1, true);   // el aviso de arriba lleva a la consola
        return;
    }
    if (m.bubble) { m.bubble = false; m.version++; sendTouch("bubble", x, y, gesture); return; }
    if (m.card)
        for (int i = 0; i < m.nActions; i++)
            if (inside(rowButton(i, m.nActions), x, y)) {
                String t = "card:" + m.cardId + ":" + m.cardActions[i].id;
                sendTouch(t.c_str(), x, y, "tap");
                return;
            }
}

// --- bucle ------------------------------------------------------------------------------------
void uiBegin(LGFX &l) {
    lcd = &l;
    pinMode(0, INPUT_PULLUP);
#ifdef BOARD_RING
    cv[0] = (uint16_t *)heap_caps_malloc(SCR_W * SCR_H * 2, MALLOC_CAP_SPIRAM);
    cv[1] = (uint16_t *)heap_caps_malloc(SCR_W * SCR_H * 2, MALLOC_CAP_SPIRAM);
    scr.setColorDepth(16);
    scr.setBuffer(cv[0], SCR_W, SCR_H, 16);
    xTaskCreatePinnedToCore(flushWorker, "flush", 4096, nullptr, 2, &flushTask, 0);
#else
    scr.setPsram(true);
    scr.setColorDepth(16);
    scr.createSprite(SCR_W, SCR_H);
#endif
    scr.fillScreen(BG);
}

bool uiFrozen = false;          // diagnóstico (serie x): no se manda nada a la pantalla

void uiFrame(uint32_t now) {
    if (uiFrozen) return;
#ifdef BOARD_RING
    if (page != P_GRAPH || screen != SCR_ON) { flushWait(); cvStale = true; }   // fuera del globo nadie más toca el panel
#endif
    static uint32_t last = now;
    static bool wasServer = false;
    uint32_t dtFrame = now - last;
    modelLock();
    Model &m = model;
    handleTouch(m, now);
    face.listening = m.recording;
    face.confirming = m.confirm;
    // lo que se ve manda sobre la emoción que llegó: si suena la voz, habla; con una herramienta en marcha, trabaja
    String emo = m.emotion;
    if (audioPlaying()) emo = "talking";
    else if (toolsRunning(m) && (emo == "idle" || emo == "happy" || emo == "" || emo == "talking")) emo = "working";
    face.set(emo.c_str(), m.animation.c_str());
    m.lookNew = false;
    m.animation = "";
    face.disconnected = !m.server;
    if (m.server && !wasServer) face.play(S_WAVE, 2);
    wasServer = m.server;
    face.step(now - last, now);
    last = now;

    if (m.splash1.length()) {
        String a = m.splash1, b = m.splash2;
        modelUnlock();
        uiSplash(a.c_str(), b.c_str());
        return;
    }
    // actividad: algo nuevo, micro, voz, herramientas, confirmación o moverla
    static uint32_t seenVersion = 0, lastImu = 0;
    bool active = m.version != seenVersion || m.recording || audioPlaying() || m.confirm || toolsRunning(m) || tch.down;
    seenVersion = m.version;
#ifdef BOARD_RING
    // a batería, el trabajo de Hermes en otros canales (tarjetas de progreso que no son de esta placa) no la
    // despierta: solo lo que va para Erik aquí (voz, permiso, dato, un resultado) o que él la toque
    if (batt.ok && !batt.usb) {
        static String seenSig;
        bool bg = m.card && (m.cardKind == "tools" || m.cardKind == "noshow") && !m.cardId.endsWith("-placa");
        String sig = m.bubbleId + "|" + m.confirmId + "|" + m.datoSeq + "|" + (bg ? String() : m.cardId + m.cardKind);
        active = sig != seenSig || m.recording || audioPlaying() || m.confirm || (toolsRunning(m) && !bg) || tch.down;
        seenSig = sig;
    }
#endif
    if (now - lastImu >= 100) { lastImu = now; active |= imuMoved(); }
    if (active) wake();
    // con millis(), no con now: wake() acaba de poner lastActive = millis(), que va por delante de now,
    // y la resta sin signo daba la vuelta (se apagaba y encendía en cada cuadro mientras hablaba)
    uint32_t quieta = millis() - lastActive;
#ifdef BOARD_RING
    settingsLoad();
    static uint32_t tBatt = 0;
    static bool lowWarned = false;
    if (!tBatt || now - tBatt > 20000) {
        tBatt = now | 1;
        batt.ok = ringBattery(batt.pct, batt.usb, batt.chg);
        if (batt.ok && batt.pct >= 0 && batt.pct < 15 && !batt.usb && !lowWarned) {      // una vez por descarga
            lowWarned = true;
            m.dato = true; m.datoKind = "alerta"; m.datoLabel = "Batería baja"; m.datoValue = String(batt.pct) + " %";
            m.datoUntil = millis() + 12000; m.datoSeq++; m.version++;
        }
        if (batt.usb || batt.pct > 25) lowWarned = false;
    }
    static String ambKey;
    const bool onBatt = batt.ok && !batt.usb;
    if (screen == SCR_ON && quieta > sleepS * 1000u) {
        screen = SCR_DIM;
        lcd->setBrightness(AMBIENT);
        lowPower(true);
        ambKey = "";
    }
    if (screen == SCR_DIM && onBatt && quieta > 150000) {            // enchufada se queda de reloj de mesa
        screen = SCR_OFF;
        lcd->setBrightness(0);
        setPage(0, false);
    }
    if (screen == SCR_DIM) {
        String k = clockText() + batt.pct + batt.chg + batt.usb + m.unread + m.server + m.wifi;
        if (k != ambKey) { ambKey = k; drawAmbient(m); flushAll(); }
        modelUnlock();
        return;
    }
#else
    if (screen == SCR_ON && quieta > 45000) { screen = SCR_DIM; lcd->setBrightness(DIMMED); }
#endif
    if (screen == SCR_DIM && quieta > 120000) {
        screen = SCR_OFF;
        lcd->setBrightness(0);                          // sin sleep(): el CO5300 pierde lo que llega en sus 120 ms de despertar
        setPage(0, false);                              // al despertar, con Erik
    }
    if (screen == SCR_OFF) { modelUnlock(); return; }

    // lo nuevo de Hermes abre la consola
    bool fresh = false;
    if (m.bubble && m.bubbleId != animBubble) { animBubble = m.bubbleId; revealed = 0; scroll = 0; fresh = true; tBubble = now; tSpeak = 0; }
    if (m.bubble && !tSpeak && audioPlaying()) tSpeak = now;
    if (m.card && m.cardId != animCard) { animCard = m.cardId; tCard = now; fresh = true; }
    if (m.confirm && m.confirmId != animConfirm) { animConfirm = m.confirmId; tConfirm = now; scroll = 0; fresh = true; }
    // Erik se queda en pantalla mientras trabaja y habla (el cartel dice qué hace); la consola solo se abre
    // sola cuando hace falta tocar algo: un permiso o una tarjeta con botones
    bool needsTouch = m.confirm || (m.card && m.cardKind != "tools" && m.nActions > 0);
    if (fresh && !m.recording && needsTouch) { setPage(1, false); tAuto = now; }
    if (m.version != drawnVersion) tAuto = now;
    if (m.bubble) revealed += dtFrame / 1000.0f * LETTERS_PER_S;
    if (m.confirm && now > m.confirmUntil) { m.confirm = false; m.version++; }
    if (m.confirm && page != 1) setPage(1, false);
    // vuelta sola con Erik: sin nada que enseñar, o 8 s quieta (si no hay nada en marcha)
    bool typing = m.bubble && (int)revealed <= utf8Len(m.bubbleText) + 1;
    if (page == 1 && autoPage && !m.confirm && !toolsRunning(m) && !typing &&
        (!hasNews(m) || now - tAuto > 8000))
        setPage(0, false);

    static String loggedCard, loggedConfirm;
    if (m.card && m.cardId != "oido" && m.cardId + m.cardKind + m.cardTitle != loggedCard) {   // «Te entendí» no es una tarea
        loggedCard = m.cardId + m.cardKind + m.cardTitle;
        bool err = false;
        for (int i = 0; i < m.nTools; i++) err |= m.tools[i].st == 2;
        String t = withoutHermes(m.cardTitle);
        if (m.cardKind == "tools") {
            int dot = t.lastIndexOf(" · ");
            if (dot > 0 && t.substring(dot + 3).toInt() > 0) t = t.substring(0, dot);
            logPush(0, t);
        } else if (t.indexOf("listo") >= 0) logPush(err ? 2 : 1, t);
        else logPush(1, t);
    }
    if (m.confirm && m.confirmId != loggedConfirm) { loggedConfirm = m.confirmId; logPush(3, "permiso: " + m.question); }

    bool changed = m.version != drawnVersion || scroll != drawnScroll;
    bool full = pageDirty;
    if (page == 1 && m.unread) m.unread = 0;                 // en la consola ya se vieron
    if (page == 0) {
        // anillo y línea de arriba: al cambiar el enlace, el micro, el reloj o el aviso
        static String topKey;
        String key = String(m.server) + m.wifi + m.recording + clockText() + hasNews(m) + m.unread;
        // popup de dato: al acabarse su tiempo se va y se repinta lo que tapaba
        static bool datoWas = false;
        static uint32_t datoSeen = 0, tDato = 0;
        bool datoOn = m.dato && (int32_t)(m.datoUntil - now) > 0;
        if (m.dato && !datoOn) m.dato = false;
        if (datoOn && m.datoSeq != datoSeen) { datoSeen = m.datoSeq; tDato = now; }
        if (datoWas && !datoOn) full = true;
        datoWas = datoOn;
        if (full) {
            scr.fillScreen(BG);
            face.redrawAll();
        }
        bool topDirty = full || key != topKey;
        if (topDirty) {
            topKey = key;
            topLine(m);
            pageDots();
        }
        // el anillo según lo que hace Erik
        SpriteState st = face.current();
        uint32_t rcol = m.recording ? ROSE : stateColor(m, st);
        RingMode mode = R_STATIC;
        float frac = 0;
        static SpriteState sweepSt = S_COUNT;
        static uint32_t tSweep = 0;
        if ((st == S_SUCCESS || st == S_ERROR) && st != sweepSt) tSweep = now;      // barrido de cierre
        sweepSt = st;
        bool holding = tch.down && !tch.ptt && !tch.swallow && onFace(tch.x0, tch.y0) && !m.confirm &&
                       abs(tch.x - tch.x0) < 20 && abs(tch.y - tch.y0) < 20;
        static float level = 0;
        float in = m.recording ? audioMicLevel() : audioMouth();
        level += (in - level) * (in > level ? 0.35f : 0.08f);
        if (holding) { mode = R_SWEEP; rcol = ROSE; frac = (float)(now - tch.t0) / PTT_MS; }
        else if (m.recording || st == S_LISTENING) mode = R_VOICE;
        else if (st == S_APPROVAL) mode = R_PULSE;
        else if (st == S_TALKING || audioPlaying()) { mode = R_VOICE; if (st != S_TALKING) rcol = CYAN; }
        else if (st == S_THINKING || st == S_WORKING || st == S_READING || st == S_TYPING || st == S_SEARCHING ||
                 st == S_EXECUTING || st == S_RECONNECTING) mode = R_WAVE;
        else if ((st == S_SUCCESS || st == S_ERROR) && now - tSweep < 700) { mode = R_SWEEP; frac = (now - tSweep) / 600.0f; }
        static uint32_t lastRing = 0;
        static String ringKey;
        String rk = String(mode) + rcol;
        uint32_t every = mode == R_STATIC ? 120 : 33;                              // en reposo solo respira
        static int ringMode = -1;
        // el color respira cuadro a cuadro: no cuenta como cambio, solo el modo
        bool ringDirty = full || topDirty || (int)mode != ringMode || now - lastRing >= every;
        ringMode = mode;
        // la cara se dibuja primero: mientras tanto el otro núcleo termina de mandar el anillo anterior
        bool faceDirty = face.dirty() || full;
        uint32_t tA0 = micros();
        if (faceDirty) face.draw(scr, AV_Y0, AV_H);
        uint32_t tFace = micros() - tA0;
        if (ringDirty) flushWait();
        extern bool fpsLog;
        uint32_t tA = micros(), tRing = 0;
        if (ringDirty) {
            ringKey = rk;
            lastRing = now;
            ringLive(mode, rcol, now, level, frac);
            tRing = micros() - tA;
        }
        static String labelKey;
        bool bars = false;
        String ltext = holding ? String("Mantén…") : labelText(m, face.anim(), st, now, bars);
        String lk = ltext + rcol + (bars ? String(now / 80) : String());
        bool labelDirty = (full || lk != labelKey) && !datoOn;
        if (labelDirty) {
            labelKey = lk;
            drawLabel(ltext, rcol, bars, now, level);
        }
        // el popup va encima de la cara: se repinta si ella cambió debajo, mientras entra y cada 0,5 s (la barra)
        static uint32_t lastDato = 0;
        bool datoDirty = datoOn && (full || faceDirty || now - tDato < 1000 || now - lastDato >= 500);
        if (datoDirty) { lastDato = now; labelKey = ""; drawDato(m, now, tDato); }
        drawnVersion = m.version;
        modelUnlock();
        uint32_t tB = micros(), tFF = 0;
        if (full) { flushWait(); flushAll(); }
        else {
            // el anillo lo reescala y lo manda el otro núcleo mientras aquí salen la cara y el cartel
            if (ringDirty) { flushJob = 1; flushBusy = true; xTaskNotifyGive(flushTask); }
            if (faceDirty && face.changed.w) {
                const Avatar::Rect &r = face.changed;
                lcd->flush(scr, r.x, r.y, r.w, r.h);
            }
            tFF = micros() - tB;
            if (labelDirty) lcd->flush(scr, LABEL_X - 2, LABEL_Y - 2, LABEL_W + 4, LABEL_H + 4);
            if (datoDirty) lcd->flush(scr, DATO_X, DATO_Y, DATO_W, DATO_H);
            if (topDirty) {
                lcd->flush(scr, 90, 24, SCR_W - 180, 52);
                lcd->flush(scr, CX - 40, DOTS_Y - 6, 80, 13);
            }
            tB = micros();
            static uint32_t tRep = 0;
            if (fpsLog && faceDirty && ringDirty && now - tRep > 2000) { tRep = now; Serial.printf("cara: dibujar anillo %u · dibujar cara %u · enviar cara %u · enviar anillo %u us\n", tRing, tFace, tFF, (unsigned)(micros() - tB)); }
        }
        pageDirty = false;
        return;
    }

    bool dirty = full || changed, chipOnly = false;
    if (page == P_TASKS) {
        static uint32_t drawnTasks = UINT32_MAX;
        dirty |= m.tasksVersion != drawnTasks || (m.nTasksRun && now - lastPanel >= 1000) || now - lastPanel >= 20000;
        drawnTasks = m.tasksVersion;
    } else if (page == P_LAB) {
        static uint32_t drawnDash = UINT32_MAX;
        dirty |= m.dash.version != drawnDash;
        drawnDash = m.dash.version;
    } else if (page == P_SET) {
        static String drawnSig;
        String sig = settingsSig();
        dirty |= sig != drawnSig || (netTsState() == 2 && now - lastPanel >= 300);
        drawnSig = sig;
    } else if (page == P_GRAPH) {
        static uint32_t drawnGraph = UINT32_MAX;
        dirty |= graphDirty || m.gVersion != drawnGraph;
#ifdef BOARD_RING
        dirty |= now - lastPanel >= 33;                 // el globo gira (30 por segundo)
#endif
        if (dirty) { drawnGraph = m.gVersion; graphDirty = false; }
    } else if (m.confirm) {
        dirty |= now - lastPanel >= 250;                              // la cuenta atrás
    } else {
        bool sliding = m.card && !m.bubble && (now - tCard < 400 || now - tToolRow < 300);
        bool spinning = !m.bubble && toolsRunning(m);
        static uint32_t drawnLog = UINT32_MAX;
        if (!hasNews(m) && (logVersion != drawnLog || now - lastPanel >= 5000)) { dirty = true; drawnLog = logVersion; }
        bool speaking = m.bubble && audioPlaying();                  // las barras de la cápsula
        static bool wasSpeaking = false;
        dirty |= ((typing || sliding) && now - lastPanel >= 60) || (spinning && now - lastPanel >= 100) ||
                 speaking != wasSpeaking;
        wasSpeaking = speaking;
        // mientras habla solo se mueven las barras de la cápsula: se repinta ella sola, no la pantalla
        static uint32_t lastChip = 0;
        if (speaking && !dirty && now - lastChip >= 80) {
            lastChip = now;
            chip("habla", TEAL, now, true);
            chipOnly = true;
        }
    }
    bool globeOnly = false;
#ifdef BOARD_RING
    // el globo gira 30 veces por segundo: se repinta y se manda solo su recuadro, no la pantalla entera
    if (dirty && page == P_GRAPH && !full && !changed) {   // se dibuja en el lienzo libre mientras el otro sale hacia el panel
        uint32_t t0 = micros();
        if (cvStale) { memcpy(cv[cvCur ^ 1], cv[cvCur], SCR_W * SCR_H * 2); cvStale = false; }
        cvCur ^= 1;
        scr.setBuffer(cv[cvCur], SCR_W, SCR_H, 16);
        scr.setClipRect(GLOBE.x, GLOBE.y, GLOBE.w, GLOBE.h);
        scr.fillCircle(CX, CY, RING_IN - 2, BG);
        drawGraph3D(m, now, false);
        scr.clearClipRect();
        extern bool fpsLog;
        static uint32_t tRep = 0;
        if (fpsLog && now - tRep > 2000) { tRep = now; Serial.printf("globo: dibujar %u us\n", (unsigned)(micros() - t0)); }
        lastPanel = now;
        flushWait();                                 // el cuadro anterior termina de salir antes de entregar este
        flushSrc = cv[cvCur];
        flushJob = 0;
        flushBusy = true;
        xTaskNotifyGive(flushTask);                  // lo manda el otro núcleo
        dirty = false;
    }
    if (dirty) { flushWait(); cvStale = true; }
#endif
    if (dirty) {
        scr.fillScreen(BG);
        float frac = 1;
        uint32_t ringCol = linkColor(m);
        if (page == P_SET) drawSettings(m, now);
        else if (page == P_GRAPH) drawGraph(m);
        else if (page == P_TASKS) drawTasks(m, now);
        else if (page == P_LAB) drawLab(m, now);
        else if (m.confirm) {
            drawConfirm(m, now);
            frac = m.confirmUntil > now ? (float)(m.confirmUntil - now) / m.confirmTotal : 0;
            ringCol = AMBER;
        } else if (m.bubble) drawBubble(m, now);
        else if (m.card) {
            int oy = (int)(80 * (1 - easeOutBack((now - tCard) / 340.0f)));
            if (m.cardKind == "tools") drawTools(m, now);
            else drawCard(m, oy, now);
        } else drawIdle(m);
        ring(m, frac, ringCol);
        pageDots();
        lastPanel = now;
        drawnVersion = m.version;
        drawnScroll = scroll;
    }
    // el cursor del prompt en reposo parpadea solo
    bool cursorDirty = false;
    if (page == 1 && !hasNews(m) && cursorX) {
        static bool on = false;
        bool want = (now / 500) % 2 == 0;
        if (want != on || dirty) {
            on = want;
            scr.fillRect(cursorX, cursorY + 1, 10, 20, on ? GREEN : BG);
            cursorDirty = !dirty;
        }
    }
    modelUnlock();
    if (dirty) flushAll();
    else if (chipOnly) lcd->flush(scr, CX - 120, 36, 240, 36);
    else if (cursorDirty) lcd->flush(scr, cursorX, cursorY + 1, 10, 20);
    pageDirty = false;
}

void uiKey(char c) {
    if (c == 'a') lastActive = millis() - 200000;         // prueba: entra ya en reposo
    if (c == 'g') setPage(page + 1, true);                // otra página
    else if (c == 'n') {                                  // tocar la nota más conectada (o soltarla)
        if (page != P_GRAPH) setPage(P_GRAPH, true);
        int best = -1;
        for (int i = 0; i < model.gN; i++) if (best < 0 || model.gNodes[i].deg > model.gNodes[best].deg) best = i;
        graphSel = graphSel >= 0 ? -1 : best;
        graphDirty = true;
    }
}

void uiDump() {
    // el sprite ya guarda big-endian, como espera tools/shot.py
    Serial.printf("SHOT %d %d\n", SCR_W, SCR_H);
    const uint8_t *p = (const uint8_t *)scr.getBuffer();
    for (int y = 0; y < SCR_H; y++) Serial.write(p + y * SCR_W * 2, SCR_W * 2);
    Serial.flush();
}
#endif
