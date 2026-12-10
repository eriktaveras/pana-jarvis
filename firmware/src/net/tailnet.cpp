// Tailscale en la placa con TailTiny (lib/tailtiny, MIT): la placa entra en el tailnet como un nodo más y
// los sockets normales hacia 100.x.y.z salen por el túnel WireGuard.
#ifdef HAS_TAILSCALE
#include <Arduino.h>
extern "C" {
#include "tailtiny.h"
}
#include "config.h"

#include <mbedtls/platform.h>
#include <esp_heap_caps.h>

// mbedTLS reserva de la RAM interna (dos TLS son ~70 KB): se manda a la PSRAM
static void *tlsCalloc(size_t n, size_t sz) {
    void *p = heap_caps_calloc(n, sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_calloc(n, sz, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static tailtiny_t *ts = nullptr;
static String keyHeld, nameHeld;     // TailTiny guarda los punteros: tienen que vivir

static String peerHeld;
void tailnetPeer(const String &ip) { peerHeld = ip; }   // el servidor: que nunca se quede fuera de la tabla de equipos

bool tailnetStart(const String &key) {
    if (ts) return true;
    static bool tlsMoved = false;
    if (!tlsMoved) {
        mbedtls_platform_set_calloc_free(tlsCalloc, heap_caps_free);
        heap_caps_malloc_extmem_enable(128);     // con el túnel, todo malloc de más de 128 bytes va a la PSRAM
        tlsMoved = true;
    }
    keyHeld = key;
    nameHeld = DEVICE_ID;
    tailtiny_config_t c = {};
    c.auth_key = keyHeld.c_str();
    c.device_name = nameHeld.c_str();
    c.enable_derp = true;
    c.enable_stun = true;
    c.enable_disco = true;
    c.max_peers = 4;
    if (peerHeld.length()) c.priority_peer_ip = tailtiny_parse_ip(peerHeld.c_str());
    ts = tailtiny_init(&c);
    if (!ts) { Serial.println("tailscale: no arranca (init)"); return false; }
    if (tailtiny_start(ts) != ESP_OK) {
        Serial.println("tailscale: no arranca (start)");
        tailtiny_destroy(ts);
        ts = nullptr;
        return false;
    }
    Serial.println("tailscale: arrancando");
    return true;
}

void tailnetStop() {
    if (!ts) return;
    tailtiny_stop(ts);
    tailtiny_destroy(ts);
    ts = nullptr;
    Serial.println("tailscale: parado");
}

bool tailnetRunning() { return ts != nullptr; }
bool tailnetUp() { return ts && tailtiny_is_connected(ts); }
void tailnetRebind() { if (ts) tailtiny_rebind(ts); }

String tailnetIp() {
    if (!tailnetUp()) return "";
    uint32_t ip = tailtiny_get_vpn_ip(ts);
    if (!ip) return "";
    char b[20];
    tailtiny_ip_to_str(ip, b);
    return b;
}
#endif
