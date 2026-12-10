#pragma once
// Avatar de Erik. Misma interfaz para ui.cpp y ui43.cpp (set/step/draw).
//   2.8": sprites pixel art de erik-ai-sprites (tools/gen_sprites.py → sprites.h), avatar.cpp
//   4.3": las 16 animaciones pixel art de hermes-esp32-v2 (tools/gen_v2_43.py → sprites43.h), avatar43.cpp
#include <LovyanGFX.hpp>
#ifdef PACK_AVATAR
#include "sprites43.h"
#define SPRITE_ZOOM 1
// escala del rectángulo de Erik: AV_COL/AV_ROW llevan de pantalla al cuadro y AV_FWD del cuadro a
// pantalla (redondeando hacia arriba). 4.3": ×3 alto y ×3·15/16 ancho (píxel ancho); redondas: ×2,5 (cuadrado)
#if defined(ROUND_UI) || defined(BOARD_P4)
#define AV_OUT_W (PACK_CW * 5 / 2)
#define AV_OUT_H (PACK_CH * 5 / 2)
#define AV_COL(c) ((c) * 2 / 5)
#define AV_ROW(r) ((r) * 2 / 5)
#define AV_FWD_X(n) (((n) * 5 + 1) / 2)
#define AV_FWD_Y(n) (((n) * 5 + 1) / 2)
#else
#define AV_OUT_W PACK_OUT_W
#define AV_OUT_H PACK_OUT_H
#define AV_COL(c) ((c) * 16 / 45)
#define AV_ROW(r) ((r) / 3)
#define AV_FWD_X(n) (((n) * 45 + 15) / 16)
#define AV_FWD_Y(n) ((n) * 3)
#endif
#else
#include "sprites.h"
#ifdef BOARD_WATCHER
#define SPRITE_ZOOM 2
#define SPRITE_OUT_W (SPRITE_W * 5 / 3)
#define SPRITE_OUT_H (SPRITE_H * 5 / 3)
#else
#define SPRITE_ZOOM 1
#define SPRITE_OUT_W SPRITE_W
#define SPRITE_OUT_H SPRITE_H
#endif
#endif

class Avatar {
public:
    void set(const char *emotion, const char *animation);
    void step(uint32_t dtMs, uint32_t nowMs);
    void draw(LGFX_Sprite &s, int y0, int h);   // pinta en el ancho del sprite a partir de la fila y0
    bool dirty() const;                         // ¿cambió algo desde el último draw()?
    bool listening = false;                     // push-to-talk local: manda sobre la emoción
    int clipBottom = 1 << 20;                   // no pintar por debajo de esta fila (sin mover a Erik)
    bool disconnected = false;
#ifdef PACK_AVATAR
    bool confirming = false;                    // hay un confirm en pantalla: espera la decisión
    void play(SpriteState s, uint8_t loops);    // una animación puntual (saludo) y vuelve a la suya
    struct Rect { int x, y, w, h; } changed{};  // lo que tocó el último draw(), para copiar solo eso
    const PackAnim &anim() const { return PACK_ANIMS[shown()]; }
    SpriteState current() const { return shown(); }
    void redrawAll();                           // tras borrar el sprite por fuera (splash)
    uint8_t phase() const { return (cellNow() / 6) % 4; }   // fase del cartel: 4 por ciclo
#endif

private:
    SpriteState state = S_IDLE;
    uint8_t idx = 0;                            // posición en la secuencia del estado
    int32_t left = 0;                           // ms que le quedan al cuadro actual
    String gesture;
    uint32_t tGesture = 0;
    float gx = 0, gy = 0;                       // desplazamiento del gesto puntual
    struct { int8_t st = -1; uint8_t cell; int x, y; bool off; } drawn;
#ifdef PACK_AVATAR
    SpriteState once = S_COUNT;                 // la puntual en curso (S_COUNT = ninguna)
    uint32_t onceUntil = 0;
    uint32_t t = 0, tStart = 0;                 // reloj propio: el cuadro sale del tiempo transcurrido
    SpriteState shownPrev = S_COUNT;
    Rect last{};
    SpriteState shown() const { return disp; }
    SpriteState want() const;                   // lo que tocaría enseñar ahora mismo
    SpriteState frameSt = S_IDLE, framePrev = S_COUNT;   // de qué estado sale el cuadro (hablando sin voz = cara en reposo)
    uint32_t tFrame = 0, tVoice = 0;
    SpriteState disp = S_IDLE;                  // lo que se enseña: cada estado aguanta 0,8 s para que se llegue a ver
#endif
    uint8_t cellNow() const;
    int offX() const { return (int)gx * SPRITE_ZOOM; }
    int offY() const { return (int)gy * SPRITE_ZOOM; }
    SpriteState fromEmotion(const char *e) const;
};
