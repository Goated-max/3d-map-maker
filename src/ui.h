#pragma once
#include <SDL.h>
#include "math3d.h"
#include "map_scene.h"
#include "undo.h"

enum { TOOL_SELECT, TOOL_MOVE, TOOL_ROTATE, TOOL_SCALE };
enum { AXIS_FREE, AXIS_X, AXIS_Y, AXIS_Z, AXIS_NORMAL };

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
    int   block_sel;/* in: a block is selected */
    int   has_sel;  /* in: object mode = block selected, edit mode = element selected */
    int   n_blocks; /* in */
    int   edit_mode;/* in/out: 1 = polygon edit mode */
    int   sel_mode; /* in/out: 0 vertex, 1 edge, 2 face */
    int   multi;    /* in/out: extend-selection toggle for touch */
    int   add_open;
    int   add_type; /* out: BLK_* to add, -1 none */
    int   do_dup, do_del, do_edit, do_extrude; /* out: one-shot requests */
    int   do_export;   /* out: 0 none, else EXP_* */
    int   export_open;
    char  export_name[64]; /* shared by export and project save/load */
    float export_scale; /* multiplier baked into exported vertex positions */
    int   color_open;   /* color panel visible */
    int   ol_open;      /* outliner drawer visible */
    int   can_undo, can_redo;     /* in */
    int   do_undo, do_redo;       /* out: one-shot requests */
    int   do_save, do_load;       /* out: one-shot requests */
    int   ol_select, ol_delete;   /* out: block index from outliner, -1 none */
};

bool  ui_init(SDL_Window *win, SDL_GLContext ctx, float dp);
void  ui_shutdown();
void  ui_process_event(const SDL_Event *e);
void  ui_frame(UiState *st, const OrbitCam *cam, MapScene *scene, Undo *undo); /* NewFrame + build + Render */
void  ui_render();
bool  ui_hit(float x_px, float y_px);             /* point over any UI panel / modal */
bool  ui_wants_text();                            /* a text field is active */
void  ui_toast(const char *text);
float ui_snap_step(const UiState *st);
