#pragma once
#ifdef BOARD_WATCHER
#define FW_VERSION "1.20.1"
#define DEVICE_ID "pana-sensecap-watcher"
#define SCR_W 412
#define SCR_H 412
#elif defined(BOARD_43)
#define DEVICE_ID "pana-hosyond43"
// 800x480 en horizontal: barra arriba, Erik a la izquierda, panel a la derecha (ui43.cpp)
#define SCR_W 800
#define SCR_H 480
#define BAR_H 40
#define FACE_W 320
#define PANEL_X FACE_W
#define PANEL_W (SCR_W - FACE_W)       // 480
#define PANEL_H (SCR_H - BAR_H)        // 440
#elif defined(BOARD_175)
#define DEVICE_ID "pana-amoled175"
// redonda 466x466: una página a la vez (Erik · consola · grafo), se cambia deslizando (ui175.cpp)
#define SCR_W 466
#define SCR_H 466
#elif defined(BOARD_RING)
#define DEVICE_ID "pana-viewe-ring"
// VIEWE Smart Ring Plus: panel de 360x360; la UI redonda se pinta a 466 y board lo reduce (boardring.cpp)
#define SCR_W 466
#define SCR_H 466
#elif defined(BOARD_P4)
#define FW_VERSION "1.21.1"
#define DEVICE_ID "pana-p4-4c"
// redonda 720x720, esfera viva con páginas de homelab, agenda y redes, y grafo (ui720.cpp)
#define SCR_W 720
#define SCR_H 720
#else
#define DEVICE_ID "pana-hosyond"

// Composición de la pantalla (igual que server/sim/app.js)
#define SCR_W 240
#define SCR_H 320
#define BAR_H 16
#define FACE_W 240
#define FACE_H 170
#define PANEL_Y (BAR_H + FACE_H)       // 186
#define PANEL_H (SCR_H - PANEL_Y)      // 134
#endif

#ifndef FW_VERSION
#define FW_VERSION "1.13.0"
#endif

#define PTT_MS 300                     // mantener la cara este tiempo = hablar
#ifdef BOARD_RING
#define FRAME_MS 16                    // hasta 60 vueltas/s: el anillo y el globo van a 30, el resto según haga falta
#else
#define FRAME_MS 33                    // ~30 fps
#endif
