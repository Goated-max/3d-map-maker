#pragma once
#include <SDL.h>
#include "math3d.h"

struct UiState {
    int   show_grid;
    int   reset_view;
    float fps;
    float pressure; /* last touch/stylus pressure 0..1 */
    int   hover;    /* pointer hover (no contact) */
};

bool ui_init(SDL_Window *win, SDL_GLContext ctx, float dp);
void ui_shutdown();
void ui_process_event(const SDL_Event *e);
void ui_frame(UiState *st, const OrbitCam *cam); /* NewFrame + build + Render */
void ui_render();
bool ui_hit(float x_px, float y_px);             /* point over toolbar/status bar */
