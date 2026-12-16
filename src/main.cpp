#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "math3d.h"
#include "map_scene.h"
#include "mesh_edit.h"
#include "select.h"
#include "export.h"
#include "undo.h"
#include "project_io.h"
#include "viewport.h"
#include "ui.h"

/* Note: SDL2 has no pen API. S Pen arrives as touch (pressure via tfinger.pressure)
   and hover arrives as non-touch mouse motion. */

struct Ptr   { int down, op, hit; float sx, sy, trav; };
struct Touch { SDL_FingerID id; float x, y; int active; Ptr p; };
struct Op {
    int active, kind, src, idx, edit; /* edit: 1 = mesh element op */
    int pushed, moved;                /* undo step taken at begin / op changed something */
    float sx, sy, lx, ly, ux, uy;
    MapBlock start, orig;             /* object-mode snapshots */
    vec3 grab, piv, dir;
    EditableMesh pre, base;           /* edit-mode snapshots */
};

static Touch    g_t[2];
static Ptr      g_mp;
static Op       g_op;
static OrbitCam g_cam;
static MapScene g_scene;
static UiState  g_ui;
static Undo     g_hist;               /* 20-step undo/redo ring */
static int      g_edit_block = -1, g_prev_sub = SEL_VERT;
static int      g_w = 1, g_h = 1;
static int      g_mid = 0, g_left = 0, g_alt_orbit = 0, g_mouse_ui = 0, g_ti = 0;
static float    g_mx = 0, g_my = 0, g_tap = 10.0f, g_dp = 1.0f;
static Uint32   g_hover_ms = 0;

static int   touch_count() { return g_t[0].active + g_t[1].active; }
static float snap_step() { return g_ui.snap_on ? ui_snap_step(&g_ui) : 0.0f; }
static int   multi_on() { return g_ui.multi || (SDL_GetModState() & KMOD_SHIFT) != 0; }
static int   hist_push() { return undo_push(&g_hist, &g_scene); }

static mat4 cur_vp() {
    mat4 p = mat4_perspective(g_cam.fov, (float)g_w / (float)(g_h > 0 ? g_h : 1), 0.25f, 200.0f);
    return mat4_mul(p, cam_view(&g_cam));
}

static EditableMesh *em() {
    if (g_edit_block < 0 || g_edit_block >= g_scene.n) return nullptr;
    int mi = g_scene.d[g_edit_block].mesh;
    return (mi >= 0 && mi < g_scene.nm) ? &g_scene.m[mi] : nullptr;
}

static Xf edit_xf() {
    Xf x;
    memset(&x, 0, sizeof x);
    if (g_edit_block >= 0 && g_edit_block < g_scene.n) block_xf(&g_scene.d[g_edit_block], &x);
    return x;
}

static int pick_at(float x, float y) {
    vec3 o, d;
    sel_ray(&g_cam, x, y, g_w, g_h, &o, &d);
    return sel_pick(&g_scene, o, d, nullptr);
}

static int edit_pick(float x, float y) {
    EditableMesh *m = em();
    if (!m) return -1;
    Xf xf = edit_xf();
    mat4 vp = cur_vp();
    vec3 o, d;
    sel_ray(&g_cam, x, y, g_w, g_h, &o, &d);
    return emesh_pick(m, &xf, vp.m, g_w, g_h, x, y, g_ui.sel_mode, 22.0f * g_dp, o, d);
}

/* ---------------- object-mode ops (Move / Rotate / Scale a block) ---------------- */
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

static int oop_begin(int kind, float x, float y, int src, int push) {
    int i = scene_selected(&g_scene);
    if (i < 0 || g_op.active) return 0;
    g_op.edit = 0;
    g_op.idx = i; g_op.kind = kind; g_op.src = src;
    g_op.start = g_op.orig = g_scene.d[i];
    g_op.sx = g_op.lx = x; g_op.sy = g_op.ly = y;
    if (kind == TOOL_MOVE) {
        vec3 p0 = v3(g_op.orig.pos[0], g_op.orig.pos[1], g_op.orig.pos[2]);
        if (!move_plane_hit(x, y, p0, g_ui.axis == AXIS_Z, &g_op.grab)) return 0;
    }
    g_op.pushed = push ? hist_push() : 0;
    g_op.moved = 0;
    g_op.active = 1;
    return 1;
}

static void oop_rebase() {
    g_op.orig = g_scene.d[g_op.idx];
    g_op.sx = g_op.lx; g_op.sy = g_op.ly;
    if (g_op.kind == TOOL_MOVE) {
        vec3 p0 = v3(g_op.orig.pos[0], g_op.orig.pos[1], g_op.orig.pos[2]), h;
        if (move_plane_hit(g_op.lx, g_op.ly, p0, g_ui.axis == AXIS_Z, &h)) g_op.grab = h;
    }
}

static void oop_update(float x, float y) {
    g_op.lx = x; g_op.ly = y;
    g_op.moved = 1;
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

/* ---------------- edit-mode ops (Move / Scale selected vertices, edges, faces) ---------------- */
static int view_plane_hit(float x, float y, vec3 *hit) {
    vec3 o, d;
    sel_ray(&g_cam, x, y, g_w, g_h, &o, &d);
    vec3 f = v3_norm(v3_sub(g_cam.target, cam_position(&g_cam)));
    return sel_ray_plane(o, d, g_op.piv, f, hit);
}

static void eop_axis_setup(float x, float y) {
    const int ax = g_ui.axis;
    vec3 d = v3(0, 0, 0);
    if (ax == AXIS_X) d = v3(1, 0, 0);
    else if (ax == AXIS_Y) d = v3(0, 1, 0);
    else if (ax == AXIS_Z) d = v3(0, 0, 1);
    else if (ax == AXIS_NORMAL) {
        EditableMesh *m = em();
        float n[3] = { 0, 0, 1 }, nw[3] = { 0, 0, 1 };
        if (m) { emesh_sel_normal(m, n); Xf xf = edit_xf(); xf_nrm(&xf, n, nw); }
        d = v3(nw[0], nw[1], nw[2]);
    }
    g_op.dir = d;
    g_op.ux = g_op.uy = 0.0f;
    if (ax == AXIS_FREE) {
        view_plane_hit(x, y, &g_op.grab);
    } else {
        mat4 vp = cur_vp();
        float p0[3] = { g_op.piv.x, g_op.piv.y, g_op.piv.z };
        float p1[3] = { p0[0] + d.x, p0[1] + d.y, p0[2] + d.z };
        float x0, y0, x1, y1;
        if (emesh_project(vp.m, p0, g_w, g_h, &x0, &y0) && emesh_project(vp.m, p1, g_w, g_h, &x1, &y1)) {
            g_op.ux = x1 - x0; g_op.uy = y1 - y0;
        }
    }
}

static int eop_begin(int kind, float x, float y, int src, int push) {
    EditableMesh *m = em();
    if (!m || g_op.active || !emesh_has_selection(m)) return 0;
    if (kind != TOOL_MOVE && kind != TOOL_SCALE) return 0;
    Xf xf = edit_xf();
    float c[3], cw[3];
    emesh_sel_center(m, c);
    xf_apply(&xf, c, cw);
    g_op.piv = v3(cw[0], cw[1], cw[2]);
    if (!emesh_copy(&g_op.pre, m) || !emesh_copy(&g_op.base, m)) {
        emesh_free(&g_op.pre); emesh_free(&g_op.base);
        return 0;
    }
    g_op.pushed = push ? hist_push() : 0;
    g_op.moved = 0;
    g_op.edit = 1; g_op.kind = kind; g_op.src = src; g_op.idx = g_edit_block;
    g_op.sx = g_op.lx = x; g_op.sy = g_op.ly = y;
    eop_axis_setup(x, y);
    g_op.active = 1;
    return 1;
}

static void eop_rebase() {
    EditableMesh *m = em();
    if (!m) return;
    emesh_copy(m, &g_op.base);
    g_op.sx = g_op.lx; g_op.sy = g_op.ly;
    eop_axis_setup(g_op.lx, g_op.ly);
}

static void eop_update(float x, float y) {
    EditableMesh *m = em();
    if (!m) return;
    g_op.lx = x; g_op.ly = y;
    g_op.moved = 1;
    Xf xf = edit_xf();
    const float step = snap_step();
    const int ax = g_ui.axis;
    const float pv[3] = { g_op.piv.x, g_op.piv.y, g_op.piv.z };
    if (g_op.kind == TOOL_MOVE) {
        float dw[3] = { 0, 0, 0 };
        if (ax == AXIS_FREE) {
            vec3 h;
            if (!view_plane_hit(x, y, &h)) return;
            dw[0] = h.x - g_op.grab.x; dw[1] = h.y - g_op.grab.y; dw[2] = h.z - g_op.grab.z;
            if (step > 0.0f)
                for (int a = 0; a < 3; a++) dw[a] = floorf((pv[a] + dw[a]) / step + 0.5f) * step - pv[a];
        } else {
            float den = g_op.ux * g_op.ux + g_op.uy * g_op.uy;
            if (den < 1e-4f) return;
            float amt = ((x - g_op.sx) * g_op.ux + (y - g_op.sy) * g_op.uy) / den;
            if (step > 0.0f) amt = floorf(amt / step + 0.5f) * step;
            dw[0] = g_op.dir.x * amt; dw[1] = g_op.dir.y * amt; dw[2] = g_op.dir.z * amt;
        }
        emesh_op_move(m, &g_op.base, &xf, dw);
    } else {
        float f = 1.0f + (x - g_op.sx) * 0.01f;
        if (f < 0.05f) f = 0.05f;
        float fs[3] = { 1, 1, 1 };
        for (int a = 0; a < 3; a++)
            if (ax == AXIS_FREE || ax == AXIS_NORMAL || ax == a + 1) fs[a] = f;
        emesh_op_scale(m, &g_op.base, &xf, pv, fs, step);
    }
}

/* ---------------- op dispatch ---------------- */
static void op_update(float x, float y) {
    if (!g_op.active) return;
    if (g_op.edit) eop_update(x, y); else oop_update(x, y);
}

static void op_rebase() {
    if (!g_op.active) return;
    if (g_op.edit) eop_rebase(); else oop_rebase();
}

static void op_end() {
    if (!g_op.active) return;
    if (g_op.pushed && !g_op.moved) undo_drop(&g_hist); /* nothing changed: no undo step */
    if (g_op.src == 1 || g_ui.axis == AXIS_NORMAL) g_ui.axis = AXIS_FREE;
    emesh_free(&g_op.pre);
    emesh_free(&g_op.base);
    g_op.active = 0;
    g_op.edit = 0;
    g_op.pushed = g_op.moved = 0;
}

static void op_cancel() {
    if (!g_op.active) return;
    if (g_op.edit) {
        EditableMesh *m = em();
        if (m) emesh_copy(m, &g_op.pre);
    } else if (g_op.idx < g_scene.n) {
        g_scene.d[g_op.idx] = g_op.start;
    }
    g_op.moved = 0; /* cancelled: drop the undo step taken at begin */
    op_end();
}

static void toggle_axis(int a) {
    g_ui.axis = (g_ui.axis == a) ? AXIS_FREE : a;
    op_rebase();
}

/* ---------------- edit mode ---------------- */
static void enter_edit() {
    int i = scene_selected(&g_scene);
    if (i < 0) { ui_toast("Select a block first"); return; }
    if (scene_make_editable(&g_scene, i) < 0) { ui_toast("Could not convert block (out of memory)"); return; }
    g_edit_block = i;
    g_ui.edit_mode = 1;
    g_ui.add_open = 0;
    g_ui.tool = TOOL_SELECT;
    g_ui.axis = AXIS_FREE;
    g_prev_sub = g_ui.sel_mode;
    EditableMesh *m = em();
    if (m) emesh_select(m, g_ui.sel_mode, -1, 0);
}

static void exit_edit() {
    op_end();
    g_edit_block = -1;
    g_ui.edit_mode = 0;
    g_ui.tool = TOOL_SELECT;
    g_ui.axis = AXIS_FREE;
}

static void toggle_edit() { if (g_ui.edit_mode) exit_edit(); else enter_edit(); }

/* Ctrl+Z / Undo button (redo = 0) and Ctrl+Y / Ctrl+Shift+Z / Redo button (redo = 1) */
static void do_undo(int redo) {
    if (g_op.active) op_cancel();
    int n0 = g_scene.n;
    int ok = redo ? undo_redo(&g_hist, &g_scene) : undo_undo(&g_hist, &g_scene);
    if (!ok) { ui_toast(redo ? "Nothing to redo" : "Nothing to undo"); return; }
    if (g_ui.edit_mode && (g_scene.n != n0 || !em())) exit_edit();
    ui_toast(redo ? "Redone" : "Undone");
}

static void do_extrude(int modal) {
    EditableMesh *m = em();
    if (!m || g_op.active) return;
    int any = 0;
    for (int f = 0; f < m->nf; f++) any |= m->fs[f];
    if (!any) { ui_toast("Extrude: select a face first (Face mode)"); return; }
    EditableMesh pre;
    memset(&pre, 0, sizeof pre);
    if (!emesh_copy(&pre, m)) return;
    int pushed = hist_push();
    if (!emesh_extrude(m)) {
        if (pushed) undo_drop(&g_hist);
        emesh_free(&pre);
        return;
    }
    g_ui.axis = AXIS_NORMAL;
    g_ui.tool = TOOL_MOVE;
    if (modal && eop_begin(TOOL_MOVE, g_mx, g_my, 1, 0)) {
        emesh_free(&g_op.pre);
        g_op.pre = pre;             /* cancel reverts the extrusion too */
        g_op.pushed = pushed;
        g_op.moved = 1;             /* the extrusion itself is a change */
        return;
    }
    emesh_free(&pre);
}

static void edit_delete() {
    EditableMesh *m = em();
    if (!m || g_op.active || !emesh_has_selection(m)) return;
    int pushed = hist_push();
    int n = emesh_delete(m, g_ui.sel_mode);
    if (n == 0 && pushed) undo_drop(&g_hist);
    char t[64];
    snprintf(t, sizeof t, "Deleted %d face%s", n, n == 1 ? "" : "s");
    ui_toast(t);
}

/* ---------------- pointer (finger / pen / mouse) ---------------- */
static void ptr_down(Ptr &p, float x, float y) {
    p.down = 1; p.sx = x; p.sy = y; p.trav = 0.0f; p.op = 0; p.hit = -1;
    if (g_op.active) { p.down = 0; return; }
    if (g_ui.edit_mode) {
        p.hit = edit_pick(x, y);
        EditableMesh *m = em();
        if (m && g_ui.tool != TOOL_SELECT && p.hit >= 0) {
            if (!emesh_is_selected(m, g_ui.sel_mode, p.hit))
                emesh_select(m, g_ui.sel_mode, p.hit, multi_on());
            p.op = eop_begin(g_ui.tool, x, y, 0, 1);
        }
        return;
    }
    p.hit = pick_at(x, y);
    if (g_ui.tool != TOOL_SELECT && p.hit >= 0) {
        scene_select_only(&g_scene, p.hit);
        p.op = oop_begin(g_ui.tool, x, y, 0, 1);
    }
}

static void ptr_move(Ptr &p, float x, float y) {
    if (!p.down) return;
    float d = hypotf(x - p.sx, y - p.sy);
    if (d > p.trav) p.trav = d;
    if (p.op && p.trav >= g_tap) op_update(x, y);
}

static void ptr_up(Ptr &p) {
    if (p.op) {
        op_end();
    } else if (p.trav < g_tap) {
        if (g_ui.edit_mode) {
            EditableMesh *m = em();
            if (m) emesh_select(m, g_ui.sel_mode, p.hit, multi_on());
        } else {
            scene_select_only(&g_scene, p.hit);
        }
    }
    p.down = 0; p.op = 0;
}

/* ---------------- touch ---------------- */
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

/* ---------------- scene actions (object mode) ---------------- */
static void do_add(int type) {
    float st = snap_step();
    int pushed = hist_push();
    int i = scene_add(&g_scene, type, g_cam.target.x, g_cam.target.y, 0.0f);
    if (i < 0) {
        if (pushed) undo_drop(&g_hist);
        return;
    }
    if (st > 0.0f) block_snap_min(&g_scene.d[i], st, 7);
    scene_select_only(&g_scene, i);
}

static int do_dup() {
    int i = scene_selected(&g_scene);
    if (i < 0) return -1;
    int pushed = hist_push();
    int j = scene_duplicate(&g_scene, i);
    if (j < 0) {
        if (pushed) undo_drop(&g_hist);
        return -1;
    }
    float st = snap_step();
    g_scene.d[j].pos[0] += st > 0.0f ? st : 0.5f;
    if (st > 0.0f) block_snap_min(&g_scene.d[j], st, 7);
    scene_select_only(&g_scene, j);
    return j;
}

static void do_del() {
    if (g_op.active) op_cancel();
    int i = scene_selected(&g_scene);
    if (i < 0) return;
    hist_push();
    scene_remove(&g_scene, i);
}

static void do_export(int fmt) {
    char msg[320];
    export_scene(&g_scene, g_ui.export_name, fmt, g_ui.export_scale, msg, sizeof msg);
    ui_toast(msg);
}

/* ---------------- project save / load (.map) ---------------- */
static void do_save() {
    char msg[320];
    project_save(&g_scene, g_ui.export_name, msg, sizeof msg);
    ui_toast(msg);
}

static void load_path(const char *path) {
    char msg[320];
    if (g_op.active) op_cancel();
    int pushed = hist_push();
    if (!project_load_file(&g_scene, path, msg, sizeof msg)) {
        if (pushed) undo_drop(&g_hist);
        ui_toast(msg);
        return;
    }
    if (g_ui.edit_mode) exit_edit();
    g_ui.add_open = 0;
    ui_toast(msg);
}

static void do_load() {
    if (g_op.active) op_cancel();
    if (project_request_open()) { ui_toast("Choose a .map file to open"); return; }
    char path[640];
    project_fallback_path(g_ui.export_name, path, sizeof path);
    load_path(path);
}

/* ---------------- keyboard ---------------- */
static void key_down(const SDL_Event &e) {
    if (e.key.repeat || ui_wants_text()) return;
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

    const int edit = g_ui.edit_mode;
    switch (sc) {
    case SDL_SCANCODE_TAB: toggle_edit(); break;
    case SDL_SCANCODE_KP_1: cam_set_view(&g_cam, ctrl ? VIEW_BACK : VIEW_FRONT); break;
    case SDL_SCANCODE_KP_3: cam_set_view(&g_cam, ctrl ? VIEW_LEFT : VIEW_RIGHT); break;
    case SDL_SCANCODE_KP_7: cam_set_view(&g_cam, ctrl ? VIEW_BOTTOM : VIEW_TOP); break;
    case SDL_SCANCODE_1:
        if (edit) g_ui.sel_mode = SEL_VERT; else cam_set_view(&g_cam, ctrl ? VIEW_BACK : VIEW_FRONT);
        break;
    case SDL_SCANCODE_2:
        if (edit) g_ui.sel_mode = SEL_EDGE;
        break;
    case SDL_SCANCODE_3:
        if (edit) g_ui.sel_mode = SEL_FACE; else cam_set_view(&g_cam, ctrl ? VIEW_LEFT : VIEW_RIGHT);
        break;
    case SDL_SCANCODE_7:
        if (!edit) cam_set_view(&g_cam, ctrl ? VIEW_BOTTOM : VIEW_TOP);
        break;
    case SDL_SCANCODE_HOME: cam_reset(&g_cam); break;
    case SDL_SCANCODE_G:
        if (ctrl) break;
        g_ui.tool = TOOL_MOVE;
        if (edit) eop_begin(TOOL_MOVE, g_mx, g_my, 1, 1); else oop_begin(TOOL_MOVE, g_mx, g_my, 1, 1);
        break;
    case SDL_SCANCODE_S:
        if (ctrl) { do_save(); break; }
        g_ui.tool = TOOL_SCALE;
        if (edit) eop_begin(TOOL_SCALE, g_mx, g_my, 1, 1); else oop_begin(TOOL_SCALE, g_mx, g_my, 1, 1);
        break;
    case SDL_SCANCODE_O:
        if (ctrl) do_load();
        break;
    case SDL_SCANCODE_R:
        if (!ctrl && !edit) { g_ui.tool = TOOL_ROTATE; oop_begin(TOOL_ROTATE, g_mx, g_my, 1, 1); }
        break;
    case SDL_SCANCODE_E: if (edit && !ctrl) do_extrude(1); break;
    case SDL_SCANCODE_D:
        if (shift && !edit && do_dup() >= 0) { g_ui.tool = TOOL_MOVE; oop_begin(TOOL_MOVE, g_mx, g_my, 1, 0); }
        break;
    case SDL_SCANCODE_X: case SDL_SCANCODE_DELETE:
        if (edit) edit_delete(); else do_del();
        break;
    case SDL_SCANCODE_Y:
        if (ctrl) do_undo(1); else toggle_axis(AXIS_Y);
        break;
    case SDL_SCANCODE_Z:
        if (ctrl) do_undo(shift ? 1 : 0); else toggle_axis(AXIS_Z);
        break;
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
    g_dp = dp;
    g_tap = 10.0f * dp;

    if (!viewport_init()) return 1;
    viewport_set_dp(dp);
    if (!ui_init(win, ctx, dp)) return 1;
    cam_reset(&g_cam);

    memset(&g_ui, 0, sizeof g_ui);
    g_ui.show_grid = 1; g_ui.snap_on = 1; g_ui.snap_idx = 1; g_ui.add_type = -1;
    g_ui.ol_select = g_ui.ol_delete = -1;
    g_ui.sel_mode = SEL_VERT;
    snprintf(g_ui.export_name, sizeof g_ui.export_name, "map");
    g_ui.export_scale = 1.0f;

    undo_init(&g_hist);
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

        /* sub-mode switch (palette buttons or 1/2/3 keys) */
        if (g_ui.edit_mode && g_ui.sel_mode != g_prev_sub) {
            EditableMesh *m = em();
            if (m) emesh_set_mode(m, g_ui.sel_mode);
            g_prev_sub = g_ui.sel_mode;
        }

        {
            EditableMesh *m = g_ui.edit_mode ? em() : nullptr;
            g_ui.block_sel = scene_selected(&g_scene) >= 0;
            g_ui.has_sel = m ? emesh_has_selection(m) : g_ui.block_sel;
            g_ui.n_blocks = g_scene.n;
            g_ui.can_undo = undo_can_undo(&g_hist);
            g_ui.can_redo = undo_can_redo(&g_hist);
        }
        ui_frame(&g_ui, &g_cam, &g_scene, &g_hist);

        { /* soft keyboard for the name / scale / rename fields */
            int want = ui_wants_text() ? 1 : 0;
            if (want && !g_ti) SDL_StartTextInput();
            else if (!want && g_ti) SDL_StopTextInput();
            g_ti = want;
        }

        if (g_ui.add_type >= 0) { do_add(g_ui.add_type); g_ui.add_type = -1; }
        if (g_ui.do_undo)    { g_ui.do_undo = 0;    do_undo(0); }
        if (g_ui.do_redo)    { g_ui.do_redo = 0;    do_undo(1); }
        if (g_ui.do_edit)    { g_ui.do_edit = 0;    toggle_edit(); }
        if (g_ui.do_extrude) { g_ui.do_extrude = 0; do_extrude(0); }
        if (g_ui.do_dup)     { g_ui.do_dup = 0;     if (!g_ui.edit_mode) { if (g_op.active) op_cancel(); do_dup(); } }
        if (g_ui.do_del)     { g_ui.do_del = 0;     if (g_ui.edit_mode) edit_delete(); else do_del(); }
        if (g_ui.do_save)    { g_ui.do_save = 0;    do_save(); }
        if (g_ui.do_load)    { g_ui.do_load = 0;    do_load(); }
        if (g_ui.do_export)  { int f = g_ui.do_export; g_ui.do_export = 0; do_export(f); }
        if (g_ui.ol_select >= 0) {
            int i = g_ui.ol_select;
            g_ui.ol_select = -1;
            if (!g_ui.edit_mode && i < g_scene.n) {
                if (g_op.active) op_cancel();
                scene_select_only(&g_scene, i);
            }
        }
        if (g_ui.ol_delete >= 0) {
            int i = g_ui.ol_delete;
            g_ui.ol_delete = -1;
            if (!g_ui.edit_mode && i < g_scene.n) {
                if (g_op.active) op_cancel();
                scene_select_only(&g_scene, i);
                do_del();
            }
        }

        {
            char pm[320];
            if (export_poll(pm, sizeof pm)) ui_toast(pm);
        }
        {
            char pp[640];
            int r = project_poll_open(pp, sizeof pp);
            if (r == 1) { load_path(pp); remove(pp); }
            else if (r == 2) ui_toast("Open cancelled");
        }

        viewport_render(&g_cam, g_w, g_h, g_ui.show_grid, &g_scene, g_ui.edit_mode ? g_edit_block : -1);
        ui_render();
        SDL_GL_SwapWindow(win);
    }

    op_end();
    undo_free(&g_hist);
    scene_free(&g_scene);
    ui_shutdown();
    viewport_shutdown();
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
