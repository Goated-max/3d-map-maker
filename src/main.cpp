#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "math3d.h"
#include "map_scene.h"
#include "select.h"
#include "viewport.h"
#include "ui.h"

/* Note: SDL2 has no pen API. S Pen arrives as touch (pressure via tfinger.pressure)
   and hover arrives as non-touch mouse motion. */

struct Ptr   { int down, op, hit; float sx, sy, trav; };
struct Touch { SDL_FingerID id; float x, y; int active; Ptr p; };
struct Op    { int active, kind, src, idx; float sx, sy, lx, ly; MapBlock start, orig; vec3 grab; };

static Touch    g_t[2];
static Ptr      g_mp;
static Op       g_op;
static OrbitCam g_cam;
static MapScene g_scene;
static UiState  g_ui;
static int      g_w = 1, g_h = 1;
static int      g_mid = 0, g_left = 0, g_alt_orbit = 0, g_mouse_ui = 0;
static float    g_mx = 0, g_my = 0, g_tap = 10.0f;
static Uint32   g_hover_ms = 0;

static int touch_count() { return g_t[0].active + g_t[1].active; }
static float snap_step() { return g_ui.snap_on ? ui_snap_step(&g_ui) : 0.0f; }

static int pick_at(float x, float y) {
    vec3 o, d;
    sel_ray(&g_cam, x, y, g_w, g_h, &o, &d);
    return sel_pick(&g_scene, o, d, NULL);
}

/* ---- edit operations (Move / Rotate / Scale) ---- */
static int move_plane_hit(float x, float y, vec3 p0, int zlock, vec3 *hit) {
    vec3 o, d;
    sel_ray(&g_cam, x, y, g_w, g_h, &o, &d);
    vec3 n = v3(0.0f, 0.0f, 1.0f);
    if (zlock) {
        vec3 f = v3_sub(g_cam.target, cam_position(&g_cam));
        n = v3(f.x, f.y, 0.0f);
        if (v3_len(n) < 1e-4f) return 0;
        n = v3_norm(n);
    }
    return sel_ray_plane(o, d, p0, n, hit);
}

static int op_begin(int kind, float x, float y, int src) {
    int i = scene_selected(&g_scene);
    if (i < 0 || g_op.active) return 0;
    g_op.idx = i; g_op.kind = kind; g_op.src = src;
    g_op.start = g_op.orig = g_scene.d[i];
    g_op.sx = g_op.lx = x; g_op.sy = g_op.ly = y;
    if (kind == TOOL_MOVE) {
        vec3 p0 = v3(g_op.orig.pos[0], g_op.orig.pos[1], g_op.orig.pos[2]);
        if (!move_plane_hit(x, y, p0, g_ui.axis == AXIS_Z, &g_op.grab)) return 0;
    }
    g_op.active = 1;
    return 1;
}

static void op_rebase() {
    if (!g_op.active) return;
    g_op.orig = g_scene.d[g_op.idx];
    g_op.sx = g_op.lx; g_op.sy = g_op.ly;
    if (g_op.kind == TOOL_MOVE) {
        vec3 p0 = v3(g_op.orig.pos[0], g_op.orig.pos[1], g_op.orig.pos[2]), h;
        if (move_plane_hit(g_op.lx, g_op.ly, p0, g_ui.axis == AXIS_Z, &h)) g_op.grab = h;
    }
}

static void op_update(float x, float y) {
    if (!g_op.active) return;
    g_op.lx = x; g_op.ly = y;
    MapBlock *b = &g_scene.d[g_op.idx];
    const MapBlock *o = &g_op.orig;
    const float step = snap_step();
    const int ax = g_ui.axis;
    switch (g_op.kind) {
    case TOOL_MOVE: {
        vec3 p0 = v3(o->pos[0], o->pos[1], o->pos[2]), h;
        if (!move_plane_hit(x, y, p0, ax == AXIS_Z, &h)) return;
        float dx = h.x - g_op.grab.x, dy = h.y - g_op.grab.y, dz = h.z - g_op.grab.z;
        b->pos[0] = o->pos[0] + ((ax == AXIS_FREE || ax == AXIS_X) ? dx : 0.0f);
        b->pos[1] = o->pos[1] + ((ax == AXIS_FREE || ax == AXIS_Y) ? dy : 0.0f);
        b->pos[2] = o->pos[2] + ((ax == AXIS_Z) ? dz : 0.0f);
        if (step > 0.0f) block_snap_min(b, step, ax == AXIS_Z ? 4 : ax == AXIS_X ? 1 : ax == AXIS_Y ? 2 : 3);
        break;
    }
    case TOOL_ROTATE: {
        int k = (ax == AXIS_X) ? 0 : (ax == AXIS_Y) ? 1 : 2;
        float r = o->rot[k] + (x - g_op.sx) * 0.01f;
        if (step > 0.0f) r = floorf(r / 0.2617994f + 0.5f) * 0.2617994f; /* 15 deg */
        b->rot[k] = r;
        if (step > 0.0f) block_snap_min(b, step, 7);
        break;
    }
    case TOOL_SCALE: {
        float f = 1.0f + (x - g_op.sx) * 0.01f;
        if (f < 0.05f) f = 0.05f;
        for (int i = 0; i < 3; i++) {
            if (ax != AXIS_FREE && ax != i + 1) { b->scale[i] = o->scale[i]; continue; }
            float s = o->scale[i] * f;
            if (step > 0.0f) { s = floorf(s / step + 0.5f) * step; if (s < step) s = step; }
            else if (s < 0.05f) s = 0.05f;
            b->scale[i] = s;
        }
        if (step > 0.0f) block_snap_min(b, step, 7);
        break;
    }
    default: break;
    }
}

static void op_end() {
    if (g_op.active && g_op.src == 1) g_ui.axis = AXIS_FREE;
    g_op.active = 0;
}

static void op_cancel() {
    if (!g_op.active) return;
    if (g_op.idx < g_scene.n) g_scene.d[g_op.idx] = g_op.start;
    op_end();
}

static void toggle_axis(int a) {
    g_ui.axis = (g_ui.axis == a) ? AXIS_FREE : a;
    op_rebase();
}

/* ---- pointer (finger / pen / mouse) ---- */
static void ptr_down(Ptr &p, float x, float y) {
    p.down = 1; p.sx = x; p.sy = y; p.trav = 0.0f; p.op = 0; p.hit = -1;
    if (g_op.active) { p.down = 0; return; }
    p.hit = pick_at(x, y);
    if (g_ui.tool != TOOL_SELECT && p.hit >= 0) {
        scene_select_only(&g_scene, p.hit);
        p.op = op_begin(g_ui.tool, x, y, 0);
    }
}

static void ptr_move(Ptr &p, float x, float y) {
    if (!p.down) return;
    float d = hypotf(x - p.sx, y - p.sy);
    if (d > p.trav) p.trav = d;
    if (p.op && p.trav >= g_tap) op_update(x, y);
}

static void ptr_up(Ptr &p) {
    if (p.op) op_end();
    else if (p.trav < g_tap) scene_select_only(&g_scene, p.hit);
    p.down = 0; p.op = 0;
}

/* ---- touch ---- */
static void touch_down(const SDL_Event &e) {
    float x = e.tfinger.x * g_w, y = e.tfinger.y * g_h;
    g_ui.pressure = e.tfinger.pressure;
    if (ui_hit(x, y)) return;
    for (int i = 0; i < 2; i++) {
        if (!g_t[i].active) {
            g_t[i].active = 1; g_t[i].id = e.tfinger.fingerId;
            g_t[i].x = x; g_t[i].y = y;
            if (touch_count() == 1) {
                ptr_down(g_t[i].p, x, y);
            } else {
                if (g_op.active && g_op.src == 0) op_cancel();
                for (int k = 0; k < 2; k++) { g_t[k].p.down = 0; g_t[k].p.op = 0; }
            }
            return;
        }
    }
}

static void touch_move(const SDL_Event &e) {
    g_ui.pressure = e.tfinger.pressure;
    int idx = -1;
    for (int i = 0; i < 2; i++)
        if (g_t[i].active && g_t[i].id == e.tfinger.fingerId) idx = i;
    if (idx < 0) return;
    float nx = e.tfinger.x * g_w, ny = e.tfinger.y * g_h;
    if (touch_count() == 1) {
        Ptr &p = g_t[idx].p;
        ptr_move(p, nx, ny);
        if (!p.op) cam_orbit(&g_cam, nx - g_t[idx].x, ny - g_t[idx].y);
    } else {
        int o = 1 - idx;
        float pcx = (g_t[0].x + g_t[1].x) * 0.5f, pcy = (g_t[0].y + g_t[1].y) * 0.5f;
        float pd = hypotf(g_t[0].x - g_t[1].x, g_t[0].y - g_t[1].y);
        float ox = g_t[o].x, oy = g_t[o].y;
        float ncx = (nx + ox) * 0.5f, ncy = (ny + oy) * 0.5f;
        float nd = hypotf(nx - ox, ny - oy);
        if (pd > 8.0f && nd > 8.0f) cam_zoom(&g_cam, pd / nd);
        cam_pan(&g_cam, ncx - pcx, ncy - pcy, (float)g_h);
    }
    g_t[idx].x = nx; g_t[idx].y = ny;
}

static void touch_up(const SDL_Event &e) {
    for (int i = 0; i < 2; i++)
        if (g_t[i].active && g_t[i].id == e.tfinger.fingerId) {
            g_t[i].active = 0;
            if (g_t[i].p.down) ptr_up(g_t[i].p);
        }
    if (!touch_count()) g_ui.pressure = 0.0f;
}

/* ---- scene actions ---- */
static void do_add(int type) {
    float st = snap_step();
    int i = scene_add(&g_scene, type, g_cam.target.x, g_cam.target.y, 0.0f);
    if (i < 0) return;
    if (st > 0.0f) block_snap_min(&g_scene.d[i], st, 7);
    scene_select_only(&g_scene, i);
}

static int do_dup() {
    int i = scene_selected(&g_scene);
    if (i < 0) return -1;
    int j = scene_duplicate(&g_scene, i);
    if (j < 0) return -1;
    float st = snap_step();
    g_scene.d[j].pos[0] += st > 0.0f ? st : 0.5f;
    if (st > 0.0f) block_snap_min(&g_scene.d[j], st, 7);
    scene_select_only(&g_scene, j);
    return j;
}

static void do_del() {
    if (g_op.active) op_cancel();
    int i = scene_selected(&g_scene);
    if (i >= 0) scene_remove(&g_scene, i);
}

static void do_export() {
    char path[512];
    const char *dir = nullptr;
#ifdef __ANDROID__
    dir = SDL_AndroidGetExternalStoragePath();
#endif
    snprintf(path, sizeof path, "%s/map_scene.obj", dir ? dir : ".");
    int n = scene_export_obj(&g_scene, path);
    if (n >= 0) snprintf(g_ui.msg, sizeof g_ui.msg, "Exported %d blocks: %s", n, path);
    else        snprintf(g_ui.msg, sizeof g_ui.msg, "Export failed: %s", path);
}

/* ---- keyboard ---- */
static void key_down(const SDL_Event &e) {
    if (e.key.repeat) return;
    SDL_Scancode sc = e.key.keysym.scancode;
    int ctrl = (e.key.keysym.mod & KMOD_CTRL) != 0;
    int shift = (e.key.keysym.mod & KMOD_SHIFT) != 0;

    if (g_op.active) { /* modal: X/Y/Z lock, Enter confirm, Esc cancel */
        switch (sc) {
        case SDL_SCANCODE_X: toggle_axis(AXIS_X); break;
        case SDL_SCANCODE_Y: toggle_axis(AXIS_Y); break;
        case SDL_SCANCODE_Z: toggle_axis(AXIS_Z); break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: op_end(); break;
        case SDL_SCANCODE_ESCAPE: op_cancel(); break;
        default: break;
        }
        return;
    }

    switch (sc) {
    case SDL_SCANCODE_1: case SDL_SCANCODE_KP_1: cam_set_view(&g_cam, ctrl ? VIEW_BACK : VIEW_FRONT); break;
    case SDL_SCANCODE_3: case SDL_SCANCODE_KP_3: cam_set_view(&g_cam, ctrl ? VIEW_LEFT : VIEW_RIGHT); break;
    case SDL_SCANCODE_7: case SDL_SCANCODE_KP_7: cam_set_view(&g_cam, ctrl ? VIEW_BOTTOM : VIEW_TOP); break;
    case SDL_SCANCODE_HOME: cam_reset(&g_cam); break;
    case SDL_SCANCODE_G: if (!ctrl) { g_ui.tool = TOOL_MOVE;   op_begin(TOOL_MOVE,   g_mx, g_my, 1); } break;
    case SDL_SCANCODE_R: if (!ctrl) { g_ui.tool = TOOL_ROTATE; op_begin(TOOL_ROTATE, g_mx, g_my, 1); } break;
    case SDL_SCANCODE_S: if (!ctrl) { g_ui.tool = TOOL_SCALE;  op_begin(TOOL_SCALE,  g_mx, g_my, 1); } break;
    case SDL_SCANCODE_D:
        if (shift && do_dup() >= 0) { g_ui.tool = TOOL_MOVE; op_begin(TOOL_MOVE, g_mx, g_my, 1); }
        break;
    case SDL_SCANCODE_X: case SDL_SCANCODE_DELETE: do_del(); break;
    case SDL_SCANCODE_Y: toggle_axis(AXIS_Y); break;
    case SDL_SCANCODE_Z: toggle_axis(AXIS_Z); break;
    default: break;
    }
}

int main(int, char **) {
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "0");
    if (SDL_Init(SDL_INIT_VIDEO) < 0) return 1;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);

    SDL_Window *win = SDL_CreateWindow("Mesh", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 0, 0,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_RESIZABLE);
    if (!win) return 1;
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) return 1;
    SDL_GL_SetSwapInterval(1);

    float ddpi = 160.0f;
    if (SDL_GetDisplayDPI(0, &ddpi, nullptr, nullptr) != 0 || ddpi < 80.0f) ddpi = 160.0f;
    float dp = ddpi / 160.0f;
    if (dp < 1.0f) dp = 1.0f;
    if (dp > 4.0f) dp = 4.0f;
    g_tap = 10.0f * dp;

    if (!viewport_init()) return 1;
    if (!ui_init(win, ctx, dp)) return 1;
    cam_reset(&g_cam);

    memset(&g_ui, 0, sizeof g_ui);
    g_ui.show_grid = 1; g_ui.snap_on = 1; g_ui.snap_idx = 1; g_ui.add_type = -1;

    scene_init(&g_scene);
    {
        int i = scene_add(&g_scene, BLK_CUBE, 0.0f, 0.0f, 0.0f);
        if (i >= 0) { g_scene.d[i].scale[0] = g_scene.d[i].scale[1] = g_scene.d[i].scale[2] = 2.0f; }
    }

    Uint64 freq = SDL_GetPerformanceFrequency();
    Uint64 last = SDL_GetPerformanceCounter();
    float acc = 0.0f;
    int frames = 0, running = 1, paused = 0;

    while (running) {
        SDL_GL_GetDrawableSize(win, &g_w, &g_h);

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ui_process_event(&e);
            switch (e.type) {
            case SDL_QUIT: running = 0; break;
            case SDL_APP_WILLENTERBACKGROUND: op_cancel(); paused = 1; break;
            case SDL_APP_DIDENTERFOREGROUND:
                paused = 0;
                for (int i = 0; i < 2; i++) { g_t[i].active = 0; g_t[i].p.down = 0; g_t[i].p.op = 0; }
                break;
            case SDL_FINGERDOWN: touch_down(e); break;
            case SDL_FINGERMOTION: touch_move(e); break;
            case SDL_FINGERUP: touch_up(e); break;
            case SDL_KEYDOWN: key_down(e); break;
            case SDL_MOUSEBUTTONDOWN:
                if (e.button.which == SDL_TOUCH_MOUSEID) break;
                g_mx = (float)e.button.x; g_my = (float)e.button.y;
                if (g_op.active && g_op.src == 1) { /* modal: click confirms, RMB cancels */
                    if (e.button.button == SDL_BUTTON_RIGHT) op_cancel(); else op_end();
                    break;
                }
                g_mouse_ui = ui_hit(g_mx, g_my);
                if (!g_mouse_ui) {
                    if (e.button.button == SDL_BUTTON_MIDDLE) g_mid = 1;
                    if (e.button.button == SDL_BUTTON_LEFT) {
                        g_left = 1;
                        if (SDL_GetModState() & KMOD_ALT) g_alt_orbit = 1;
                        else ptr_down(g_mp, g_mx, g_my);
                    }
                }
                break;
            case SDL_MOUSEBUTTONUP:
                if (e.button.which == SDL_TOUCH_MOUSEID) break;
                if (e.button.button == SDL_BUTTON_MIDDLE) g_mid = 0;
                if (e.button.button == SDL_BUTTON_LEFT) {
                    g_left = 0; g_alt_orbit = 0;
                    if (g_mp.down) ptr_up(g_mp);
                }
                break;
            case SDL_MOUSEMOTION: {
                if (e.motion.which == SDL_TOUCH_MOUSEID) break;
                g_hover_ms = SDL_GetTicks();
                g_mx = (float)e.motion.x; g_my = (float)e.motion.y;
                if (g_op.active && g_op.src == 1) { op_update(g_mx, g_my); break; }
                SDL_Keymod m = SDL_GetModState();
                float dx = (float)e.motion.xrel, dy = (float)e.motion.yrel;
                if (g_mid) {
                    if (m & KMOD_SHIFT) cam_pan(&g_cam, dx, dy, (float)g_h);
                    else cam_orbit(&g_cam, dx, dy);
                } else if (g_left && g_alt_orbit) {
                    cam_orbit(&g_cam, dx, dy);
                } else if (g_mp.down) {
                    ptr_move(g_mp, g_mx, g_my);
                }
                break;
            }
            case SDL_MOUSEWHEEL: {
                if (e.wheel.which == SDL_TOUCH_MOUSEID) break;
                int mx, my;
                SDL_GetMouseState(&mx, &my);
                if (!ui_hit((float)mx, (float)my)) cam_zoom(&g_cam, powf(0.9f, e.wheel.preciseY));
                break;
            }
            default: break;
            }
        }

        if (paused) { SDL_Delay(100); continue; }

        Uint64 now = SDL_GetPerformanceCounter();
        acc += (float)(now - last) / (float)freq;
        last = now;
        frames++;
        if (acc >= 0.5f) { g_ui.fps = (float)frames / acc; acc = 0.0f; frames = 0; }

        g_ui.hover = (!touch_count() && (SDL_GetTicks() - g_hover_ms) < 250) ? 1 : 0;
        if (g_ui.reset_view) { cam_reset(&g_cam); g_ui.reset_view = 0; }

        g_ui.has_sel = scene_selected(&g_scene) >= 0;
        g_ui.n_blocks = g_scene.n;
        ui_frame(&g_ui, &g_cam);

        if (g_ui.add_type >= 0) { do_add(g_ui.add_type); g_ui.add_type = -1; }
        if (g_ui.do_dup)    { g_ui.do_dup = 0;    if (g_op.active) op_cancel(); do_dup(); }
        if (g_ui.do_del)    { g_ui.do_del = 0;    do_del(); }
        if (g_ui.do_export) { g_ui.do_export = 0; do_export(); }

        viewport_render(&g_cam, g_w, g_h, g_ui.show_grid, &g_scene);
        ui_render();
        SDL_GL_SwapWindow(win);
    }

    scene_free(&g_scene);
    ui_shutdown();
    viewport_shutdown();
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
