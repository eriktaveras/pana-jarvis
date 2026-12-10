// Tarea de red: WiFi (portal «Pana-Setup» si no conecta), WebSocket con reconexión
// exponencial, protocolo (ver protocol/PROTOCOL.md), envío del micro y OTA.
// Toda llamada al WebSocket ocurre en esta tarea: la librería no es thread-safe.
#include "net.h"
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <Preferences.h>
#include <new>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <sys/time.h>
#include <atomic>
#include "audio/audio.h"
#include "board.h"
#include "config.h"
#include "secrets.h"
#include "ui/model.h"

static WebSocketsClient ws;
struct Outgoing {
    String *text;
    uint32_t socket;
};
static QueueHandle_t outQ;
static Preferences prefs;
static String host;
static uint16_t port;
static uint32_t backoff = 1000;
static uint32_t lastStatus = 0;
static String otaUrl;

enum class MicPhase { Idle, Start, Capture, Finish, Cancel };
static std::atomic<MicPhase> micPhase{MicPhase::Idle};
static std::atomic<uint32_t> micStartRejected{0};
static std::atomic<uint32_t> micPhoto{0};
static bool micStarted = false;
static constexpr size_t MIC_FRAME_BYTES = 2048;
static std::atomic<uint32_t> socketGeneration{0};   // impar mientras hay una sesión conectada
// por dónde va la sesión: WebSocket (WiFi de casa o Tailscale) o el respaldo por Bluetooth
static volatile bool linkBle = false;
#ifdef HAS_BLE
#include "blelink.h"
#endif
static bool txText(const char *t) {
#ifdef HAS_BLE
    if (linkBle) return bleSend(1, (const uint8_t *)t, strlen(t));
#endif
    return ws.sendTXT(t);
}
static bool txText(const String &t) { return txText(t.c_str()); }
static bool txBin(const uint8_t *p, size_t n) {
#ifdef HAS_BLE
    if (linkBle) return bleSend(2, p, n);
#endif
    return ws.sendBIN(p, n);
}
bool netViaBle() { return linkBle; }
#ifdef BOARD_WATCHER
struct PhotoRequest {
    uint8_t *jpeg;
    size_t size;
    uint32_t id, socket;
};
static std::atomic<PhotoRequest *> queuedPhoto{nullptr};
static uint32_t readingPhoto, photoSentAt, askingPhoto, questionSentAt;

bool netReadPhoto(const uint8_t *jpeg, size_t length, uint32_t id) {
    const uint32_t socket = socketGeneration.load();
    if (!jpeg || length < 4 || length > 240 * 1024 || !(socket & 1) || micPhase.load() != MicPhase::Idle)
        return false;
    auto *copy = static_cast<uint8_t *>(heap_caps_malloc(length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!copy) return false;
    memcpy(copy, jpeg, length);
    auto *request = new (std::nothrow) PhotoRequest{copy, length, id, socket};
    PhotoRequest *empty = nullptr;
    if (request && queuedPhoto.compare_exchange_strong(empty, request)) return true;
    heap_caps_free(copy);
    delete request;
    return false;
}

static void photoResult(uint32_t id, bool ok, const char *text) {
    if (!model.photoReading || id != model.photoId) return;
    model.photoReading = false;
    model.photoOk = ok;
    model.photoCanAsk = ok;
    model.photoText = text;
    model.photoVersion++;
}

static void photoAnswer(uint32_t id, const char *text) {
    if (!model.photoAsking || id != model.photoId) return;
    model.photoAsking = false;
    model.photoAnswer = text;
    model.photoVersion++;
}
#endif

static String playbackId;
static bool playbackOpen = false;
static bool timingVoice = false, timingSay = false;
static String timingId;
static uint32_t sentAudioEnd = 0;

void netSend(const String &json) {
    const uint32_t socket = socketGeneration.load();
    if (!outQ || !(socket & 1)) return;
    Outgoing out{new String(json), socket};
    if (xQueueSend(outQ, &out, 0) != pdTRUE) delete out.text;
}

void netMicStart(uint32_t photoId) {
    const uint32_t socket = socketGeneration.load();
    MicPhase idle = MicPhase::Idle;
    if (!(socket & 1) || micPhase.load() != MicPhase::Idle) {
        micStartRejected = 1;
        return;
    }
    micPhoto.store(photoId);
    if (!micPhase.compare_exchange_strong(idle, MicPhase::Start)) {
        micStartRejected = 1;
    } else if (socket != socketGeneration.load()) {
        netMicCancel();
    }
}

void netMicStop() {
    MicPhase phase = micPhase.load();
    while (phase == MicPhase::Start || phase == MicPhase::Capture)
        if (micPhase.compare_exchange_weak(phase, MicPhase::Finish)) break;
}

void netMicCancel() {
    MicPhase phase = micPhase.load();
    while (phase != MicPhase::Idle && phase != MicPhase::Cancel)
        if (micPhase.compare_exchange_weak(phase, MicPhase::Cancel)) break;
}

void netSetHost(const String &h) {
    prefs.putString("host", h);
    Serial.printf("servidor → %s (reinicia para aplicar)\n", h.c_str());
}

void netSetPort(uint16_t p) {
    prefs.putUShort("port", p);
    Serial.printf("puerto → %u (reinicia para aplicar)\n", p);
}

void netResetWifi() {
    WiFiManager wm;
    wm.resetSettings();
    ESP.restart();
}

// --- mensajes del servidor -----------------------------------------------------------
static void onText(const char *txt, size_t len) {
    JsonDocument d;
    if (deserializeJson(d, txt, len)) return;
    const char *t = d["type"] | "";
    if (!strcmp(t, "ping")) {
        // la hora sale del servidor: así no hace falta SNTP
        struct timeval tv = {(time_t)(d["t"] | 0), 0};
        if (tv.tv_sec > 1700000000) settimeofday(&tv, nullptr);
        String r = "{\"type\":\"pong\",\"t\":" + String((long)tv.tv_sec) + "}";
        txText(r);
        return;
    }
    if (!strcmp(t, "mood")) return;
    modelLock();
    Model &m = model;
    if (!strcmp(t, "state")) {
        m.emotion = d["emotion"] | "idle";
        m.animation = d["animation"] | "";
        if (d["look"].is<JsonArray>()) {
            m.lookX = d["look"][0] | 0.0f;
            m.lookY = d["look"][1] | 0.0f;
            m.lookNew = true;
        }
    } else if (!strcmp(t, "say")) {
        String id = d["id"] | "";
        const bool withAudio = d["audio"] | false;
        if (!id.isEmpty() && id != m.bubbleId && timingVoice && !timingSay) {
            timingSay = true;
            timingId = id;
            Serial.printf("Pana voz: primer say %lu ms\n", (unsigned long)(millis() - sentAudioEnd));
            if (!withAudio) timingVoice = false;
        }
        if (!id.isEmpty() && id != playbackId) {
            // El repintado llega con audio=false. Más texto de ese id no reinicia el turno.
            if (playbackOpen) audioClose();
            playbackId = id;
            playbackOpen = withAudio && micPhase.load() == MicPhase::Idle;
            if (playbackOpen) audioOpen();
        }
        m.bubble = true;
        m.bubbleId = id;
        m.bubbleText = d["text"] | "";
        m.version++;
    } else if (!strcmp(t, "audio_end")) {
        if (playbackOpen && playbackId == (d["id"] | "")) {
            playbackOpen = false;
            audioClose();
        }
        if (timingSay && timingId == (d["id"] | "")) timingVoice = false;
    } else if (!strcmp(t, "tasks")) {
        m.nTasks = m.nTasksRun = 0;
        uint32_t nowMs = millis();
        for (JsonObject r : d["run"].as<JsonArray>()) {
            if (m.nTasks == MAX_TASKS) break;
            TaskRow &k = m.tasks[m.nTasks++];
            k.run = true; k.ok = true;
            k.canal = r["canal"] | ""; k.msg = r["msg"] | ""; k.last = r["last"] | ""; k.n = r["n"] | 0;
            k.t0ms = nowMs - (uint32_t)((r["age"] | 0.0f) * 1000);
            m.nTasksRun++;
        }
        for (JsonObject r : d["done"].as<JsonArray>()) {
            if (m.nTasks == MAX_TASKS) break;
            TaskRow &k = m.tasks[m.nTasks++];
            k.run = false; k.ok = r["ok"] | true;
            k.canal = r["canal"] | ""; k.msg = r["msg"] | ""; k.last = ""; k.n = r["n"] | 0;
            k.secs = r["secs"] | 0.0f;
            k.t0ms = nowMs - (uint32_t)((r["ago"] | 0.0f) * 1000);          // cuándo terminó
        }
        m.tasksVersion++;
    } else if (!strcmp(t, "dato")) {
        m.dato = true;
        m.datoKind = d["kind"] | "dato";
        m.datoLabel = d["label"] | "";
        m.datoValue = d["value"] | "";
        m.datoUntil = millis() + (uint32_t)((d["ttl"] | 9.0f) * 1000);
        m.datoSeq++;
        m.unread++;
        m.version++;
    } else if (!strcmp(t, "card")) {
        {
            String nid = d["id"] | "", nk = d["kind"] | "system";
            if (nk != "tools" && (!m.card || nid != m.cardId)) m.unread++;      // un aviso nuevo, no un repintado
        }
        m.card = true;
        m.cardId = d["id"] | "";
        m.cardKind = d["kind"] | "system";
        m.cardTitle = d["title"] | "";
        m.cardIcon = d["icon"] | "";
        m.nLines = 0;
        for (JsonVariant l : d["lines"].as<JsonArray>()) if (m.nLines < 4) m.cardLines[m.nLines++] = l.as<String>();
        ToolRow prev[MAX_TOOLS];
        int nPrev = m.nTools;
        for (int i = 0; i < nPrev; i++) prev[i] = m.tools[i];
        m.nTools = 0;
        m.toolsTotal = d["tools_total"] | 0;
        for (JsonObject r : d["tools"].as<JsonArray>()) {
            if (m.nTools == MAX_TOOLS) break;
            ToolRow &t = m.tools[m.nTools++];
            const char *st = r["st"] | "ok";
            t.st = !strcmp(st, "run") ? 0 : !strcmp(st, "err") ? 2 : 1;
            t.name = r["name"] | "";
            t.detail = r["detail"] | "";
            t.t0 = r["t0"] | 0.0;
            t.secs = r["secs"].isNull() ? -1.0f : r["secs"].as<float>();
            t.seenMs = millis();
            for (int i = 0; i < nPrev; i++)          // la misma llamada que ya estaba: conserva su reloj
                if (prev[i].t0 == t.t0 && prev[i].name == t.name) { t.seenMs = prev[i].seenMs; break; }
        }
        m.nActions = 0;
        for (JsonObject a : d["actions"].as<JsonArray>())
            if (m.nActions < 3) m.cardActions[m.nActions++] = {a["id"] | "", a["label"] | ""};
        m.version++;
    } else if (!strcmp(t, "clear")) {
        String w = d["what"] | "all";
        if (w != "bubble") m.card = false;
        if (w != "card") m.bubble = false;
        m.version++;
    } else if (!strcmp(t, "confirm")) {
        m.confirm = true;
        m.confirmId = d["id"] | "";
        m.question = d["question"] | "";
        m.preview = d["preview"] | "";
        m.nOptions = 0;
        for (JsonVariant o : d["options"].as<JsonArray>()) if (m.nOptions < 3) m.options[m.nOptions++] = o.as<String>();
        m.confirmTotal = (uint32_t)(d["expires_in"] | 300) * 1000;
        m.confirmUntil = millis() + m.confirmTotal;
        m.version++;
    } else if (!strcmp(t, "confirm_close")) {
        if (m.confirmId == (d["id"] | "")) { m.confirm = false; m.version++; }
#ifndef BOARD_RING                                   // la VIEWE ya no tiene página de Obsidian: no gasta memoria en el grafo
    } else if (!strcmp(t, "graph")) {
        m.gTitle = d["title"] | "";
        m.gNotes = d["notes"] | 0;
        m.gLinks = d["links"] | 0;
        m.gN = m.gE = m.gG = 0;
        for (JsonObject n : d["nodes"].as<JsonArray>()) {
            if (m.gN == MAX_GNODES) break;
            GraphNode &g = m.gNodes[m.gN++];
            g.x = n["x"] | 0; g.y = n["y"] | 0;
            g.deg = min(255, (int)(n["deg"] | 0));
            g.group = n["group"] | -1;
            g.label = n["label"] | "";
        }
        for (JsonArray e : d["edges"].as<JsonArray>()) {
            if (m.gE == MAX_GEDGES) break;
            int a = e[0] | 0, b = e[1] | 0;
            if (a < m.gN && b < m.gN) { m.gEdges[m.gE][0] = a; m.gEdges[m.gE][1] = b; m.gE++; }
        }
        for (JsonVariant g : d["groups"].as<JsonArray>()) if (m.gG < MAX_GGROUPS) m.gGroups[m.gG++] = g.as<String>();
        m.gVersion++;
#endif
    } else if (!strcmp(t, "dash")) {
        Dash &x = m.dash;
        JsonObject s = d["sys"];
        x.cpu = s["cpu"] | 0.0f;
        x.gpu = s["gpu"].isNull() ? -1.0f : s["gpu"].as<float>();
        x.ram = s["ram"] | 0.0f;
        x.ramGb = s["ram_gb"] | 0.0f;
        x.ramTotal = s["ram_total"] | 0.0f;
        x.temp = s["temp"].isNull() ? -1.0f : s["temp"].as<float>();
        x.up = s["up"] | "";
        x.host = s["host"] | "";
        x.nSvc = 0;
        for (JsonArray v : d["svc"].as<JsonArray>()) {
            if (x.nSvc == 6) break;
            x.svcName[x.nSvc] = v[0] | "";
            x.svcOk[x.nSvc++] = (v[1] | 0) != 0;
        }
        JsonObject a = d["agenda"];
        x.agendaOk = a["ok"] | false;
        x.agendaWhy = a["why"] | "";
        x.agendaLeft = a["left"] | 0;
        x.nAgenda = 0;
        for (JsonObject e : a["items"].as<JsonArray>()) {
            if (x.nAgenda == 6) break;
            AgendaItem &it = x.agenda[x.nAgenda++];
            it.h = e["h"] | "";
            it.fin = e["fin"] | "";
            it.title = e["t"] | "";
            it.now = e["now"] | false;
            it.done = e["done"] | false;
        }
        x.nDial = 0;
        for (JsonArray v : a["dial"].as<JsonArray>()) {
            if (x.nDial == 16) break;
            x.dial[x.nDial][0] = v[0] | 0;
            x.dial[x.nDial++][1] = v[1] | 0;
        }
        if (!x.nHist || millis() - x.tHist >= 60000) {            // una muestra por minuto, la más vieja sale
            x.tHist = millis();
            if (x.nHist == Dash::HIST) {
                memmove(x.hCpu, x.hCpu + 1, Dash::HIST - 1); memmove(x.hGpu, x.hGpu + 1, Dash::HIST - 1);
                memmove(x.hRam, x.hRam + 1, Dash::HIST - 1); memmove(x.hTemp, x.hTemp + 1, Dash::HIST - 1);
                x.nHist--;
            }
            x.hCpu[x.nHist] = (uint8_t)constrain(x.cpu, 0.0f, 100.0f);
            x.hGpu[x.nHist] = (uint8_t)constrain(x.gpu, 0.0f, 100.0f);
            x.hRam[x.nHist] = (uint8_t)constrain(x.ram, 0.0f, 100.0f);
            x.hTemp[x.nHist] = (uint8_t)constrain(x.temp, 0.0f, 120.0f);
            x.nHist++;
        }
        JsonObject yt = d["redes"]["yt"], ig = d["redes"]["ig"];
        x.yt = !yt.isNull();
        if (x.yt) {
            x.ytSubs = yt["subs"] | 0L; x.ytViews = yt["views"] | 0L; x.ytD = yt["d"] | 0L;
            x.ytLast = yt["last"]["t"] | ""; x.ytLastViews = yt["last"]["views"] | 0L;
        }
        x.ig = !ig.isNull();
        if (x.ig) { x.igFollowers = ig["followers"] | 0L; x.igPosts = ig["posts"] | 0L; x.igD = ig["d"] | 0L; }
        JsonObject lab = d["lab"];
        x.labOk = lab["ok"] | false;
        if (x.labOk) {
            x.labCpu = lab["cpu"] | 0.0f; x.labRam = lab["ram"] | 0.0f;
            x.labTemp = lab["temp"].isNull() ? -1.0f : lab["temp"].as<float>();
            x.labUp = lab["up"] | "";
            x.labTotal = lab["total"] | 0; x.labRun = lab["run"] | 0;
            x.labBk = lab["bk"].isNull() ? -1 : lab["bk"].as<int>();
            x.nLabDown = 0;
            for (JsonVariant v : lab["down"].as<JsonArray>()) if (x.nLabDown < 4) x.labDown[x.nLabDown++] = v.as<String>();
        }
        x.have = true;
        x.receivedAt = millis();
        x.version++;
#ifdef BOARD_WATCHER
    } else if (!strcmp(t, "photo_text")) {
        const uint32_t id = d["id"] | uint32_t(0);
        if (id == readingPhoto) {
            readingPhoto = 0;
            photoResult(id, d["ok"] | false, d["text"] | "");
        }
    } else if (!strcmp(t, "photo_answer")) {
        const uint32_t id = d["id"] | uint32_t(0);
        if (id && id == askingPhoto) {
            askingPhoto = 0;
            photoAnswer(id, d["text"] | "No llegó una respuesta");
            const char *audioId = d["audio_id"] | "";
            if (*audioId && (d["audio"] | false) && micPhase.load() == MicPhase::Idle) {
                if (playbackOpen) audioClose();
                playbackId = audioId;
                playbackOpen = true;
                audioOpen();
            }
        }
#endif
    } else if (!strcmp(t, "ota")) {
        otaUrl = d["url"] | "";
        m.splash1 = "Actualizando…";
        m.splash2 = String("firmware ") + (d["version"] | "?");
    }
    modelUnlock();
}

static void hello() {
    JsonDocument d;
    d["type"] = "hello";
    d["device_id"] = DEVICE_ID;
    d["fw_version"] = FW_VERSION;
    d["kind"] = "board";
    d["has_mic"] = HAS_AUDIO;
    d["has_speaker"] = HAS_AUDIO;
    JsonArray s = d["screen"].to<JsonArray>();
    s.add(SCR_W);
    s.add(SCR_H);
    String out;
    serializeJson(d, out);
    txText(out);
}

static void clearMic() {
    audioMic(false);
    while (audioMicPop(nullptr, MIC_FRAME_BYTES)) {}
    micStarted = false;
    micPhase = MicPhase::Idle;
}

static void socketLost() {
    if (!(socketGeneration.load() & 1)) return;
    ++socketGeneration;
    clearMic();
    playbackOpen = false;
    timingVoice = false;
    audioStop();
    modelLock();
    model.server = false;
    model.reconnecting = model.wifi;
    model.recording = false;
    model.confirm = false;
    model.animation = "";
    model.emotion = "idle";
    model.version++;
#ifdef BOARD_WATCHER
    readingPhoto = 0;
    photoResult(model.photoId, false, "Se perdió la conexión con la EVOX2");
    askingPhoto = 0;
    model.photoCanAsk = false;
    photoAnswer(model.photoId, "Se perdió la conexión. Vuelve a leer la foto.");
#endif
    modelUnlock();
    Serial.println("ws desconectado");
}

static void sessionUp();
static void onBin(uint8_t *payload, size_t len) {
    if (playbackOpen && micPhase.load() == MicPhase::Idle && audioPush(payload, len)
        && timingVoice && timingSay && playbackId == timingId) {
        Serial.printf("Pana voz: primer PCM %lu ms\n", (unsigned long)(millis() - sentAudioEnd));
        timingVoice = false;
    }
}

static void onEvent(WStype_t type, uint8_t *payload, size_t len) {
    switch (type) {
    case WStype_CONNECTED:
        Serial.println("ws conectado");
        backoff = 1000;
        ws.setReconnectInterval(backoff);
#ifdef HAS_BLE
        Serial.println("enlace: por WiFi");
#endif
        sessionUp();
        break;
    case WStype_DISCONNECTED:
        if (!linkBle) socketLost();
        ws.setReconnectInterval(backoff);
        backoff = min<uint32_t>(backoff * 2, 30000);
        break;
    case WStype_TEXT:
        if (!linkBle) onText((const char *)payload, len);
        break;
    case WStype_BIN:
        if (!linkBle) onBin(payload, len);
        break;
    default:
        break;
    }
}

static void sessionUp() {
    {
        ++socketGeneration;
        // El servidor vuelve a enviar las vistas que sigan vigentes.
        modelLock();
        model.server = true;
        model.reconnecting = false;
        model.confirm = model.card = model.bubble = false;
        model.version++;
        modelUnlock();
        hello();
    }
}

static void discardSession() {
    // El servidor guarda la captura dentro de esta sesión. audio_end la enviaría a transcribir.
#ifdef HAS_BLE
    if (linkBle) { bleDrop(); socketLost(); linkBle = false; return; }
#endif
    ws.disconnect();
    socketLost();
}

#ifdef BOARD_WATCHER
static void sendPhoto() {
    if (askingPhoto && millis() - questionSentAt > 62000) {
        modelLock();
        photoAnswer(askingPhoto, "La respuesta tardó demasiado. Intenta de nuevo.");
        modelUnlock();
        askingPhoto = 0;
    }
    PhotoRequest *request = queuedPhoto.exchange(nullptr);
    if (!request) {
        if (readingPhoto && millis() - photoSentAt > 30000) {
            modelLock();
            photoResult(readingPhoto, false, "La lectura tardó demasiado");
            modelUnlock();
            readingPhoto = 0;
        }
        return;
    }
    const bool ready = request->socket == socketGeneration.load() && micPhase.load() == MicPhase::Idle && !readingPhoto;
    bool sent = false;
    if (ready) {
        String header = "{\"type\":\"photo_read\",\"id\":" + String(request->id) + ",\"bytes\":" + String(request->size) + "}";
        sent = txText(header);
        constexpr size_t chunk = 4096;
        for (size_t offset = 0; sent && offset < request->size; offset += chunk)
            sent = txBin(request->jpeg + offset, min(chunk, request->size - offset));
    }
    const uint32_t id = request->id;
    heap_caps_free(request->jpeg);
    delete request;
    if (sent) {
        readingPhoto = id;
        photoSentAt = millis();
    } else if (ready) {
        discardSession();
    } else {
        modelLock();
        photoResult(id, false, "Lectura no disponible. Intenta de nuevo.");
        modelUnlock();
    }
}
#endif

static void sendMic() {
    if (micStartRejected.exchange(0)) {
        modelLock();
        const MicPhase current = micPhase.load();
        if (current != MicPhase::Start && current != MicPhase::Capture) model.recording = false;
        modelUnlock();
    }
    const MicPhase phase = micPhase.load();
    if (phase == MicPhase::Idle) return;
    if (phase == MicPhase::Cancel) {
        if (micStarted) {
#ifdef BOARD_WATCHER
            if (!txText("{\"type\":\"audio_cancel\"}")) discardSession();
#else
            discardSession();
#endif
        }
        clearMic();
        return;
    }
    if (!(socketGeneration.load() & 1)) {
        clearMic();
        return;
    }
    if (phase == MicPhase::Start) {
        MicPhase start = MicPhase::Start;
        if (!micPhase.compare_exchange_strong(start, MicPhase::Capture)) return;
        timingVoice = false;
        const uint32_t photoId = micPhoto.load();
        String startMsg = photoId ? "{\"type\":\"audio_start\",\"photo_id\":" + String(photoId) + "}" :
                                    "{\"type\":\"audio_start\",\"id\":\"mic\",\"sample_rate\":16000}";
        if (!txText(startMsg)) {
            discardSession();
            return;
        }
        micStarted = true;
        if (micPhase.load() == MicPhase::Capture) audioMic(true);
        return;
    }
    if (!micStarted) {
        // Un toque muy breve pudo terminar antes de que arrancara la captura.
        MicPhase finish = MicPhase::Finish;
        const uint32_t photoId = micPhoto.load();
        if (micPhase.compare_exchange_strong(finish, MicPhase::Idle)) {
#ifdef BOARD_WATCHER
            if (photoId) {
                modelLock();
                photoAnswer(photoId, "No se grabó la pregunta. Pulsa y habla.");
                modelUnlock();
            }
#else
            (void)photoId;
#endif
        }
        return;
    }
    if (phase == MicPhase::Finish) audioMic(false);

    static uint8_t frame[MIC_FRAME_BYTES];
    for (int i = 0; i < 4; i++) {
        if (micPhase.load() != phase) return;
        const size_t n = audioMicPop(frame, sizeof(frame));
        if (n) {
            if (micPhase.load() != phase) return;
            if (!txBin(frame, n)) {
                discardSession();
                return;
            }
        } else {
            if (phase != MicPhase::Finish) return;
            MicPhase finish = MicPhase::Finish;
            const uint32_t photoId = micPhoto.load();
            if (!micPhase.compare_exchange_strong(finish, MicPhase::Idle)) return;
            micStarted = false;
            sentAudioEnd = millis();
            timingSay = false;
            timingId = "";
            const bool sent = txText("{\"type\":\"audio_end\",\"id\":\"mic\"}");
            timingVoice = sent && !photoId;
            if (!sent) discardSession();
#ifdef BOARD_WATCHER
            if (sent && photoId) {
                askingPhoto = photoId;
                questionSentAt = millis();
            }
#endif
            return;
        }
    }
}

static void doOta() {
    Serial.printf("OTA desde %s\n", otaUrl.c_str());
    ws.disconnect();
    WiFiClient client;
    httpUpdate.rebootOnUpdate(true);
    t_httpUpdate_return r = httpUpdate.update(client, otaUrl);
    Serial.printf("OTA falló (%d): %s\n", r, httpUpdate.getLastErrorString().c_str());
    modelLock(); model.splash1 = ""; modelUnlock();
    otaUrl = "";
}

static void sendStatus() {
    JsonDocument d;
    d["type"] = "status";
    d["rssi"] = WiFi.RSSI();
    d["heap"] = ESP.getFreeHeap();
    d["psram"] = ESP.getFreePsram();
    d["uptime"] = millis() / 1000;
    d["fw_version"] = FW_VERSION;
    String out;
    serializeJson(d, out);
    txText(out);
}

static void connectWifi() {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);                // menos latencia de audio
    WiFiManager wm;
    wm.setConnectTimeout(15);
    wm.setConfigPortalTimeout(300);
    // primera vez: prueba la WiFi de secrets.h antes de abrir el portal
#if defined(BOARD_WATCHER) || defined(HAS_BLE) || defined(BOARD_RING)
    // con una WiFi ya guardada no se abre el portal: fuera de casa el bucle sigue y entra el respaldo por Bluetooth
    if (wm.getWiFiIsSaved()) {
        WiFi.begin();
        return;
    }
#endif
    if (!wm.getWiFiIsSaved()) {
        WiFi.begin(WIFI_SSID, WIFI_PASS);
        for (int i = 0; i < 60 && WiFi.status() != WL_CONNECTED; i++) delay(250);
        if (WiFi.status() == WL_CONNECTED) return;
    }
    char hostBuf[64], portBuf[8];
    strlcpy(hostBuf, host.c_str(), sizeof(hostBuf));
    snprintf(portBuf, sizeof(portBuf), "%u", port);
    WiFiManagerParameter pHost("host", "Servidor (IP o nombre.local)", hostBuf, 63);
    WiFiManagerParameter pPort("port", "Puerto", portBuf, 7);
    wm.addParameter(&pHost);
    wm.addParameter(&pPort);
    wm.setSaveParamsCallback([&]() { netSetHost(pHost.getValue()); netSetPort(atoi(pPort.getValue())); });
    modelLock();
    model.splash1 = "Conéctame a tu WiFi";
    model.splash2 = "red «Pana-Setup» desde el móvil";
    modelUnlock();
    bool ok = wm.autoConnect("Pana-Setup");
    modelLock(); model.splash1 = ""; modelUnlock();
#ifndef BOARD_WATCHER
    if (!ok) ESP.restart();
#else
    if (!ok) Serial.println("wifi: portal finalizado");
#endif
    host = prefs.getString("host", SERVER_HOST);
    port = prefs.getUShort("port", SERVER_PORT);
}

#ifdef HAS_TAILSCALE
bool tailnetStart(const String &key);
void tailnetPeer(const String &ip);
void tailnetStop();
bool tailnetRunning();
bool tailnetUp();
String tailnetIp();
static volatile bool tsOn = false, viaTs = false, tsDirty = false;
static String tsKey, tsHost;
#ifndef TS_AUTHKEY
#define TS_AUTHKEY ""
#endif
#ifndef TS_SERVER_IP
#define TS_SERVER_IP ""
#endif
void netTsSet(bool on) { tsOn = on; prefs.putBool("ts", on); tsDirty = true; Serial.printf("tailscale: interruptor %s\n", on ? "encendido" : "apagado"); }
bool netTsOn() { return tsOn; }
int netTsState() { return !tsOn ? 0 : !tsKey.length() && !tailnetRunning() ? 1 : tailnetUp() ? 3 : 2; }
String netTsIp() { return tailnetIp(); }
bool netViaTs() { return viaTs; }
void netTsKey(const String &k) { tsKey = k; tsKey.trim(); prefs.putString("tskey", tsKey); tsDirty = true; Serial.println("tailscale: clave guardada"); }
void netTsHost(const String &h) { tsHost = h; tsHost.trim(); prefs.putString("tshost", tsHost); tsDirty = true; Serial.printf("tailscale: servidor en %s\n", tsHost.c_str()); }
#else
void netTsSet(bool) {}
bool netTsOn() { return false; }
int netTsState() { return 0; }
String netTsIp() { return ""; }
bool netViaTs() { return false; }
void netTsKey(const String &) {}
void netTsHost(const String &) {}
#endif

static volatile bool bleWanted = false;        // el respaldo por Bluetooth está levantado o en uso
static volatile bool bleMode = false;          // WiFi apagada, Bluetooth arriba
static bool netBleBusy() { return bleWanted || linkBle; }

static String lanAddress() {
    if (!host.endsWith(".local")) return host;
    const IPAddress ip = MDNS.queryHost(host.substring(0, host.length() - 6));
    return ip == IPAddress() ? host : ip.toString();
}

static String serverAddress() {
#ifdef HAS_TAILSCALE
    if (tsOn && tsHost.length() && tailnetUp()) { viaTs = true; return tsHost; }
    viaTs = false;
#endif
    return lanAddress();
}

static void netTask(void *) {
    connectWifi();
    WiFi.setAutoReconnect(false);
    ws.onEvent(onEvent);
    ws.enableHeartbeat(15000, 5000, 2);

    bool hadWifi = false, mdnsReady = false;
    String address;
    uint32_t retryWifi = millis(), wifiBackoff = 1000, lastResolve = 0;
    for (;;) {
        const bool up = WiFi.status() == WL_CONNECTED;
        if (up != hadWifi) {
            hadWifi = up;
            modelLock();
            model.wifi = up;
            model.reconnecting = up && !model.server;
            modelUnlock();
            if (up) {
                Serial.println("wifi conectada");
                wifiBackoff = 1000;
                backoff = 1000;
                if (host.endsWith(".local") && !mdnsReady) mdnsReady = MDNS.begin(DEVICE_ID);
                address = serverAddress();
                lastResolve = millis();
                ws.begin(address.c_str(), port, "/ws");
                ws.setReconnectInterval(backoff);
            } else {
                discardSession();
                retryWifi = millis();
                Serial.println("wifi desconectada");
            }
        }

        const uint32_t now = millis();
#ifdef HAS_TAILSCALE
        // el interruptor: arranca o para el tailnet, y cambia de camino cuando el túnel sube o cae
        static bool tsWasUp = false;
        static uint32_t tsCheck = 0;
        if (up && now - tsCheck >= 1000) {
            tsCheck = now;
            if (tsOn && !tailnetRunning() && tsKey.length() && !netBleBusy()) { tailnetPeer(tsHost); tailnetStart(tsKey); }
            if (!tsOn && tailnetRunning()) tailnetStop();
            const bool tsUp = tsOn && tailnetUp();
            if (tsUp != tsWasUp || tsDirty) {
                tsWasUp = tsUp;
                tsDirty = false;
                if (tsUp) Serial.printf("tailscale: en el tailnet como %s\n", tailnetIp().c_str());
                String updated = serverAddress();
                if (updated != address) {
                    Serial.printf("servidor: ahora por %s (%s)\n", viaTs ? "tailscale" : "wifi local", updated.c_str());
                    ws.disconnect();
                    address = updated;
                    ws.begin(address.c_str(), port, "/ws");
                    ws.setReconnectInterval(backoff);
                }
            }
        }
#endif
#ifdef HAS_BLE
        {
            // Respaldo por Bluetooth. La pila BLE y la WiFi no caben juntas en la RAM interna de la placa,
            // así que son excluyentes: sin sesión un rato → WiFi fuera y BLE arriba; cada 3 min en reposo se
            // vuelve a probar la WiFi (y si hay servidor, se queda en ella).
            static uint32_t noSession = 0, bleSince = 0;
            if (!noSession) noSession = now;
            const bool wsSession = (socketGeneration.load() & 1) && !linkBle;
            if (wsSession) { noSession = now; bleWanted = false; }
            bool tsTrying = false;
#ifdef HAS_TAILSCALE
            tsTrying = up && tsOn && tsKey.length();
#endif
            if (!bleMode && !wsSession && now - noSession > (tsTrying ? 120000u : 12000u)) {
                Serial.println("enlace: sin servidor por WiFi, paso a Bluetooth");
#ifdef HAS_TAILSCALE
                if (tailnetRunning()) tailnetStop();
#endif
                ws.disconnect();
                WiFi.disconnect(true);
                WiFi.mode(WIFI_OFF);
                delay(200);
                bleMode = bleWanted = true;
                bleSince = now;
                bleAdvertise(true);
            }
            if (bleMode) {
                if (!linkBle && bleReady()) {
                    linkBle = true;
                    Serial.println("enlace: por Bluetooth");
                    sessionUp();
                }
                if (linkBle && !bleReady()) {
                    Serial.println("enlace: Bluetooth perdido");
                    socketLost();
                    linkBle = false;
                    bleAdvertise(true);
                }
                const bool busy = micPhase.load() != MicPhase::Idle || playbackOpen || audioPlaying();
                if (busy) bleSince = max(bleSince, now - 150000u);          // al menos 30 s tranquilo antes de probar
                if (now - bleSince > 180000 && !busy) {
                    Serial.println("enlace: pruebo la WiFi otra vez");
                    if (linkBle) { socketLost(); linkBle = false; }
                    bleStop();
                    bleMode = false;
                    noSession = now;
                    WiFi.mode(WIFI_STA);
                    WiFi.begin();
                    retryWifi = now;
                }
            }
            BleMsg bm;
            while (blePop(bm)) {
                if (linkBle) { if (bm.kind == 1) onText((const char *)bm.data, bm.len); else onBin(bm.data, bm.len); }
                free(bm.data);
            }
        }
#endif
#ifdef BOARD_WATCHER
        sendPhoto();
#endif
        sendMic();
        if (up) {
            if (!(socketGeneration.load() & 1) && host.endsWith(".local") && now - lastResolve >= 30000) {
                lastResolve = now;
                if (!mdnsReady) mdnsReady = MDNS.begin(DEVICE_ID);
                String updated = serverAddress();
                if (updated != address) {
                    ws.disconnect();
                    address = updated;
                    ws.begin(address.c_str(), port, "/ws");
                    ws.setReconnectInterval(backoff);
                }
            }
            ws.loop();
            if ((socketGeneration.load() & 1) && now - lastStatus >= 30000) {
                lastStatus = now;
                sendStatus();
            }
            if (otaUrl.length()) doOta();
        } else if (!bleMode && now - retryWifi >= wifiBackoff) {
            retryWifi = now;
            wifiBackoff = min<uint32_t>(wifiBackoff * 2, 30000);
            WiFi.reconnect();
        }

        Outgoing out;
        while (outQ && xQueueReceive(outQ, &out, 0) == pdTRUE) {
            if (out.socket == socketGeneration.load()) txText(*out.text);
            delete out.text;
        }

        if (timingVoice && millis() - sentAudioEnd >= 60000) timingVoice = false;
#ifndef BOARD_WATCHER
        static uint32_t wifiOk = millis(), wsOk = millis();
        if (up) wifiOk = millis();
        if (socketGeneration.load() & 1) wsOk = millis();
        if (linkBle) wifiOk = millis();
        if ((!up && millis() - wifiOk > 300000) || millis() - wsOk > 900000) {
            Serial.println(up ? "ws: 15 min sin servidor, reinicio" : "wifi: 5 min sin conexión, reinicio");
            delay(200);
            ESP.restart();
        }
        if (ESP.getFreeHeap() < 16384) {
            Serial.printf("heap bajo (%u), reinicio\n", ESP.getFreeHeap());
            delay(200);
            ESP.restart();
        }
#endif
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

void netBegin() {
    prefs.begin("pana", false);
    host = prefs.getString("host", SERVER_HOST);
    port = prefs.getUShort("port", SERVER_PORT);
#ifdef HAS_TAILSCALE
    tsOn = prefs.getBool("ts", false);
    tsKey = prefs.getString("tskey", TS_AUTHKEY);
    tsHost = prefs.getString("tshost", TS_SERVER_IP);
#endif
    outQ = xQueueCreate(32, sizeof(Outgoing));
#ifdef HAS_BLE
    bleBegin(DEVICE_ID);
#endif
    setenv("TZ", "AST4", 1);             // República Dominicana, sin horario de verano
    tzset();
    xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 3, nullptr, 0);
}
