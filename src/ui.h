#pragma once
#include <SDL.h>
#include "math3d.h"

enum { TOOL_SELECT, TOOL_MOVE, TOOL_ROTATE, TOOL_SCALE };
enum { AXIS_FREE, AXIS_X, AXIS_Y, AXIS_Z };

struct UiState {
    int   show_grid;
    int   reset_view;
    float fps;
    float pressure; /* last touch/stylus pressure 0..1 */
    int   hover;    /* pointer hover (no contact) */
    int   tool;     /* TOOL_* */
    int   snap_on;
    int   snap_idx; /* 0=0.25m 1=0.5m 2=1.0m */
    int   axis;     /* AXIS_* */
    int   has_sel;  /* in: a block is selected */
    int   n_blocks; /* in */
    int   add_open; /* Add Piece menu open */
    int   add_type; /* out: BLK_* to add, -1 none */
    int   do_dup, do_del, do_export; /* out: one-shot requests */
    char  msg[256]; /* in: last status message */
};

bool  ui_init(SDL_Window *win, SDL_GLContext ctx, float dp);
void  ui_shutdown();
void  ui_process_event(const SDL_Event *e);
void  ui_frame(UiState *st, const OrbitCam *cam); /* NewFrame + build + Render */
void  ui_render();
bool  ui_hit(float x_px, float y_px);             /* point over any UI panel */
float ui_snap_step(const UiState *st);
