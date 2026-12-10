#pragma once
#include <Arduino.h>

void netBegin();                    // arranca la tarea de red (núcleo 0)
void netSend(const String &json);   // encola un mensaje para el servidor (cualquier tarea)
#ifdef BOARD_WATCHER
bool netReadPhoto(const uint8_t *jpeg, size_t length, uint32_t id);
#endif
void netMicStart(uint32_t photoId = 0); // push-to-talk
void netMicStop();
void netMicCancel();                 // descarta la grabación en curso
void netSetHost(const String &host);   // se guardan en NVS; se aplican al reiniciar
void netSetPort(uint16_t port);
void netResetWifi();                // borra la WiFi guardada y abre el portal

// Tailscale (TailTiny): con el interruptor encendido y el tailnet arriba, el servidor se busca por su IP de tailnet
void netTsSet(bool on);             // interruptor de los ajustes; se guarda en NVS
bool netTsOn();
int netTsState();                   // 0 apagado · 1 sin clave · 2 conectando · 3 en el tailnet
String netTsIp();                   // la IP de la placa en el tailnet ("" si no hay)
bool netViaTs();                    // el enlace actual con el servidor va por Tailscale
void netTsKey(const String &key);   // tskey-auth-…: solo hace falta la primera vez
void netTsHost(const String &ip);   // IP de tailnet del servidor
bool netViaBle();                   // la sesión va por el respaldo de Bluetooth
