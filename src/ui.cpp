#include "ui.h"
#include "map_scene.h"
#include "export.h"
#include "undo.h"
#include "walk_mode.h"
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static float  s_dp = 1.0f;
static bool   s_modal = false;
static ImVec2 s_tb0, s_tb1, s_sb0, s_sb1, s_pl0, s_pl1, s_mn0, s_mn1;
static ImVec2 s_cl0, s_cl1, s_ol0, s_ol1, s_ob0, s_ob1, s_tl0, s_tl1;
static char   s_toast[320];
static Uint32 s_toast_t = 0;
static int    s_col = 0;
static bool   s_ol_drag = false;
static bool   s_ren_active = false;
static char   s_ren[24];
static const char *s_color_name = "Preset colors";

static const float kSnap[3] = { 0.25f, 0.5f, 1.0f };
static const char *kSnapLbl[3] = { "0.25m", "0.5m", "1.0m" };
static const char *kToolLbl[4] = { "Select", "Move", "Rotate", "Scale" };
static const char *kSubLbl[3] = { "Vertex", "Edge", "Face" };
static const char *kAxisLbl[5] = { "Free", "X", "Y", "Z", "Nrm" };

struct Preset { const char *n; float c[3]; };
static const Preset kPre[8] = {
    { "Wall Gray",     { 0.60f, 0.62f, 0.66f } },
    { "Floor Dark",    { 0.22f, 0.23f, 0.26f } },
    { "Grass Green",   { 0.30f, 0.62f, 0.28f } },
    { "Hazard Orange", { 0.95f, 0.50f, 0.10f } },
    { "Water Blue",    { 0.20f, 0.45f, 0.85f } },
    { "Wood Brown",    { 0.45f, 0.30f, 0.18f } },
    { "Sand Tan",      { 0.80f, 0.70f, 0.48f } },
    { "Brick Red",     { 0.70f, 0.25f, 0.22f } }
};

static void apply_theme(float dp) {
    ImGui::StyleColorsDark();
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowPadding = ImVec2(10, 8);
    s.FramePadding = ImVec2(16, 10);
    s.ItemSpacing = ImVec2(10, 8);
    s.WindowRounding = 10;
    s.FrameRounding = 8;
    s.WindowBorderSize = 0;
    s.FrameBorderSize = 0;
    ImVec4 *c = s.Colors;
    c[ImGuiCol_WindowBg]      = ImVec4(0.09f, 0.09f, 0.11f, 0.92f);
    c[ImGuiCol_Text]          = ImVec4(0.90f, 0.91f, 0.93f, 1.00f);
    c[ImGuiCol_Button]        = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.27f, 0.30f, 0.38f, 1.00f);
    c[ImGuiCol_ButtonActive]  = ImVec4(0.22f, 0.44f, 0.86f, 1.00f);
    c[ImGuiCol_FrameBg]       = ImVec4(0.16f, 0.17f, 0.21f, 1.00f);
    s.ScaleAllSizes(dp);
}

bool ui_init(SDL_Window *win, SDL_GLContext ctx, float dp) {
    s_dp = dp;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ImFontConfig fc;
    fc.SizePixels = 15.0f * dp;
    fc.OversampleH = 1;
    fc.OversampleV = 1;
    io.Fonts->AddFontDefault(&fc);
    apply_theme(dp);
    if (!ImGui_ImplSDL2_InitForOpenGL(win, ctx)) return false;
#ifdef _WIN32
    if (!ImGui_ImplOpenGL3_Init("#version 120")) return false;
#else
    if (!ImGui_ImplOpenGL3_Init("#version 100")) return false;
#endif
    return true;
}

void ui_shutdown() {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
}

void ui_process_event(const SDL_Event *e) { ImGui_ImplSDL2_ProcessEvent(e); }

static bool in_rect(float x, float y, const ImVec2 &a, const ImVec2 &b) {
    return x >= a.x && x <= b.x && y >= a.y && y <= b.y;
}

bool ui_hit(float x, float y) {
    if (s_modal) return true;
    return in_rect(x, y, s_tb0, s_tb1) || in_rect(x, y, s_sb0, s_sb1) ||
           in_rect(x, y, s_pl0, s_pl1) || in_rect(x, y, s_mn0, s_mn1) ||
           in_rect(x, y, s_cl0, s_cl1) || in_rect(x, y, s_tl0, s_tl1) ||
           in_rect(x, y, s_ol0, s_ol1) || in_rect(x, y, s_ob0, s_ob1);
}

bool ui_wants_text() { return ImGui::GetIO().WantTextInput; }

void ui_toast(const char *text) {
    snprintf(s_toast, sizeof s_toast, "%s", text);
    s_toast_t = SDL_GetTicks();
}

float ui_snap_step(const UiState *st) {
    int i = st->snap_idx;
    if (i < 0) i = 0;
    if (i > 2) i = 2;
    return kSnap[i];
}

static void grab_rect(ImVec2 &a, ImVec2 &b) {
    a = ImGui::GetWindowPos();
    ImVec2 s = ImGui::GetWindowSize();
    b = ImVec2(a.x + s.x, a.y + s.y);
}

static bool cbtn(const char *label, ImVec2 size, bool active) {
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.44f, 0.86f, 1.0f));
    bool r = ImGui::Button(label, size);
    if (active) ImGui::PopStyleColor();
    return r;
}

/* top-bar button that wraps to a new row when out of horizontal space */
static bool bar_btn(const char *label, float h, float limit, bool &first, bool active, bool enabled) {
    const ImGuiStyle &sty = ImGui::GetStyle();
    float w = ImGui::CalcTextSize(label).x + sty.FramePadding.x * 2.0f;
    if (!first && ImGui::GetItemRectMax().x + sty.ItemSpacing.x + w <= limit) ImGui::SameLine();
    first = false;
    if (!enabled) ImGui::BeginDisabled();
    bool r = cbtn(label, ImVec2(0, h), active);
    if (!enabled) ImGui::EndDisabled();
    return r && enabled;
}

/* palette button: 3 per row */
static bool pbtn(const char *label, ImVec2 size, bool active, bool enabled = true) {
    if (s_col % 3) ImGui::SameLine();
    s_col++;
    if (!enabled) ImGui::BeginDisabled();
    bool r = cbtn(label, size, active);
    if (!enabled) ImGui::EndDisabled();
    return r && enabled;
}

static void paint_selected(MapScene *sc, const float c[3]) {
    for (int i = 0; i < sc->n; i++)
        if (sc->d[i].selected) memcpy(sc->d[i].color, c, 3 * sizeof(float));
}

/* "Label  [-] value [+]" rows, 44dp targets */
static void step_row_i(const char *label, int *v, int lo, int hi, float dp, float btn) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(96.0f * dp);
    if (cbtn("-", ImVec2(btn, btn), false) && *v > lo) (*v)--;
    ImGui::SameLine();
    char t[16];
    snprintf(t, sizeof t, "%d", *v);
    ImGui::BeginDisabled();
    ImGui::Button(t, ImVec2(64.0f * dp, btn));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (cbtn("+", ImVec2(btn, btn), false) && *v < hi) (*v)++;
    ImGui::PopID();
}

static void step_row_f(const char *label, float *v, float step, float lo, float hi, float dp, float btn) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(96.0f * dp);
    if (cbtn("-", ImVec2(btn, btn), false)) { *v -= step; if (*v < lo) *v = lo; }
    ImGui::SameLine();
    char t[24];
    snprintf(t, sizeof t, "%.2f", *v);
    ImGui::BeginDisabled();
    ImGui::Button(t, ImVec2(64.0f * dp, btn));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (cbtn("+", ImVec2(btn, btn), false)) { *v += step; if (*v > hi) *v = hi; }
    ImGui::PopID();
}

static void draw_toast(const ImVec2 &disp, float bottom, float dp, ImGuiWindowFlags fl) {
    if (s_toast[0] && (SDL_GetTicks() - s_toast_t) < 5000) {
        ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, bottom - 12.0f * dp), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::Begin("##toast", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs);
        ImGui::PushTextWrapPos(disp.x * 0.8f);
        ImGui::TextUnformatted(s_toast);
        ImGui::PopTextWrapPos();
        ImGui::End();
    }
}

/* translucent joystick, Jump button and crosshair for playtest mode (drawn on the foreground list) */
static void draw_walk_hud(const UiState *st, float dp, const ImVec2 &disp) {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    WalkCircle j, jp;
    walk_layout_joy((int)disp.x, (int)disp.y, dp, &j);
    walk_layout_jump((int)disp.x, (int)disp.y, dp, &jp);

    const float bx = st->joy_on ? st->joy_ox : j.cx, by = st->joy_on ? st->joy_oy : j.cy;
    float dx = st->joy_on ? st->joy_kx - bx : 0.0f, dy = st->joy_on ? st->joy_ky - by : 0.0f;
    const float l = sqrtf(dx * dx + dy * dy);
    if (l > j.r) { dx *= j.r / l; dy *= j.r / l; }
    dl->AddCircleFilled(ImVec2(bx, by), j.r, IM_COL32(255, 255, 255, 36), 40);
    dl->AddCircle(ImVec2(bx, by), j.r, IM_COL32(255, 255, 255, 90), 40, 2.0f * dp);
    dl->AddCircleFilled(ImVec2(bx + dx, by + dy), j.r * 0.45f, IM_COL32(255, 255, 255, st->joy_on ? 130 : 70), 32);

    dl->AddCircleFilled(ImVec2(jp.cx, jp.cy), jp.r, st->jump_down ? IM_COL32(56, 112, 220, 180) : IM_COL32(255, 255, 255, 44), 40);
    dl->AddCircle(ImVec2(jp.cx, jp.cy), jp.r, IM_COL32(255, 255, 255, 100), 40, 2.0f * dp);
    const char *lbl = "Jump";
    ImVec2 ts = ImGui::CalcTextSize(lbl);
    dl->AddText(ImVec2(jp.cx - ts.x * 0.5f, jp.cy - ts.y * 0.5f), IM_COL32(255, 255, 255, 210), lbl);

    dl->AddCircleFilled(ImVec2(disp.x * 0.5f, disp.y * 0.5f), 3.0f * dp, IM_COL32(255, 255, 255, 170), 12);
}

void ui_frame(UiState *st, const OrbitCam *cam, MapScene *scene, Undo *undo) {
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();

    const float dp = s_dp;
    const float btn = 44.0f * dp; /* min touch target */
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const bool edit = st->edit_mode != 0;
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                ImGuiWindowFlags_NoNav;

    /* ---- first-person playtest: only an Exit button + touch HUD ---- */
    if (st->walk_on) {
        s_modal = false;
        s_sb0 = s_sb1 = s_pl0 = s_pl1 = s_mn0 = s_mn1 = ImVec2(0, 0);
        s_cl0 = s_cl1 = s_ol0 = s_ol1 = s_ob0 = s_ob1 = s_tl0 = s_tl1 = ImVec2(0, 0);
        ImGui::SetNextWindowPos(ImVec2(12.0f * dp, 12.0f * dp));
        ImGui::Begin("##walkbar", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
        if (ImGui::Button("Exit Playtest (P)", ImVec2(0, btn))) st->do_walk = 1;
        grab_rect(s_tb0, s_tb1);
        ImGui::End();
        draw_walk_hud(st, dp, disp);
        draw_toast(disp, disp.y, dp, fl);
        ImGui::Render();
        return;
    }

    /* ---- floating top bar ---- */
    ImGui::SetNextWindowPos(ImVec2(12.0f * dp, 12.0f * dp));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(disp.x - 24.0f * dp, disp.y));
    ImGui::Begin("##toolbar", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
    {
        float limit = disp.x - 12.0f * dp - ImGui::GetStyle().WindowPadding.x;
        bool first = true;
        bool on = st->show_grid != 0;
        if (bar_btn("Undo", btn, limit, first, false, st->can_undo != 0)) st->do_undo = 1;
        if (bar_btn("Redo", btn, limit, first, false, st->can_redo != 0)) st->do_redo = 1;
        if (bar_btn("Add Piece", btn, limit, first, st->add_open != 0, !edit)) {
            st->add_open = !st->add_open;
            if (st->add_open) { st->color_open = 0; st->tools_open = 0; }
        }
        if (bar_btn(edit ? "Object Mode" : "Edit Mode", btn, limit, first, edit, edit || st->block_sel != 0)) st->do_edit = 1;
        if (bar_btn("Duplicate", btn, limit, first, false, !edit && st->block_sel != 0)) st->do_dup = 1;
        if (bar_btn("Delete", btn, limit, first, false, st->has_sel != 0)) st->do_del = 1;
        if (bar_btn("Color", btn, limit, first, st->color_open != 0, st->block_sel != 0)) {
            st->color_open = !st->color_open;
            if (st->color_open) { st->add_open = 0; st->tools_open = 0; }
        }
        if (bar_btn("Tools", btn, limit, first, st->tools_open != 0, edit || st->block_sel != 0)) {
            st->tools_open = !st->tools_open;
            if (st->tools_open) { st->add_open = 0; st->color_open = 0; }
        }
        if (bar_btn("Walk (P)", btn, limit, first, false, true)) st->do_walk = 1;
        if (bar_btn("Save Project", btn, limit, first, false, true)) st->do_save = 1;
        if (bar_btn("Load Project", btn, limit, first, false, true)) st->do_load = 1;
        if (bar_btn("Import", btn, limit, first, false, true)) st->do_load = 1; /* GLB / FBX / OBJ / STL */
        if (bar_btn("Export", btn, limit, first, st->export_open != 0, st->n_blocks > 0)) st->export_open = 1;
        if (bar_btn("Reset View", btn, limit, first, false, true)) st->reset_view = 1;
        if (bar_btn(on ? "Grid: On" : "Grid: Off", btn, limit, first, on, true)) st->show_grid = !st->show_grid;
    }
    grab_rect(s_tb0, s_tb1);
    ImGui::End();

    /* ---- left tool palette ---- */
    const float py = s_tb1.y + 8.0f * dp;
    const ImVec2 bs(76.0f * dp, btn);
    ImGui::SetNextWindowPos(ImVec2(12.0f * dp, py));
    ImGui::Begin("##palette", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
    s_col = 0;
    if (edit) {
        for (int i = 0; i < 3; i++)
            if (pbtn(kSubLbl[i], bs, st->sel_mode == i)) st->sel_mode = i;
        if (pbtn("Select", bs, st->tool == TOOL_SELECT)) st->tool = TOOL_SELECT;
        if (pbtn("Move", bs, st->tool == TOOL_MOVE)) st->tool = TOOL_MOVE;
        if (pbtn("Scale", bs, st->tool == TOOL_SCALE)) st->tool = TOOL_SCALE;
        if (pbtn("Extrude", bs, false, st->has_sel != 0)) st->do_extrude = 1;
        if (pbtn("Delete", bs, false, st->has_sel != 0)) st->do_del = 1;
        if (pbtn("Multi", bs, st->multi != 0)) st->multi = !st->multi;
        if (pbtn("Loop Cut", bs, st->lc_active != 0, st->has_sel != 0)) st->do_loopcut = 1;
    } else {
        for (int t = 0; t < 4; t++)
            if (pbtn(kToolLbl[t], bs, st->tool == t)) st->tool = t;
    }
    if (pbtn("Snap", bs, st->snap_on != 0)) st->snap_on = !st->snap_on;
    if (pbtn(kSnapLbl[st->snap_idx < 0 || st->snap_idx > 2 ? 1 : st->snap_idx], bs, false))
        st->snap_idx = (st->snap_idx + 1) % 3;
    const int naxes = edit ? 4 : 3;
    for (int a = 1; a <= naxes; a++) {
        int axv = (a == 4) ? AXIS_NORMAL : a;
        if (pbtn(kAxisLbl[axv], bs, st->axis == axv)) st->axis = (st->axis == axv) ? AXIS_FREE : axv;
    }
    if (pbtn("Free", bs, st->axis == AXIS_FREE)) st->axis = AXIS_FREE;
    grab_rect(s_pl0, s_pl1);
    ImGui::End();

    /* ---- Add Piece menu ---- */
    if (st->add_open && !edit) {
        ImGui::SetNextWindowPos(ImVec2(s_pl1.x + 8.0f * dp, py));
        ImGui::Begin("##addmenu", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
        for (int t = 0; t < BLK_COUNT; t++) {
            if (ImGui::Button(block_type_name(t), ImVec2(110.0f * dp, btn))) {
                st->add_type = t;
                st->add_open = 0;
            }
        }
        grab_rect(s_mn0, s_mn1);
        ImGui::End();
    } else {
        s_mn0 = s_mn1 = ImVec2(0, 0);
    }

    /* ---- Block color panel ---- */
    if (st->color_open && st->block_sel) {
        const ImGuiStyle &cs = ImGui::GetStyle();
        const float sw = 56.0f * dp;
        const float pw = 4.0f * sw + 3.0f * cs.ItemSpacing.x;
        ImGui::SetNextWindowPos(ImVec2(s_pl1.x + 8.0f * dp, py));
        ImGui::Begin("##colors", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
        for (int i = 0; i < 8; i++) {
            char id[16];
            snprintf(id, sizeof id, "##pre%d", i);
            if (i % 4) ImGui::SameLine();
            if (ImGui::ColorButton(id, ImVec4(kPre[i].c[0], kPre[i].c[1], kPre[i].c[2], 1.0f),
                                   ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoTooltip, ImVec2(sw, sw))) {
                undo_push(undo, scene);
                paint_selected(scene, kPre[i].c);
                s_color_name = kPre[i].n;
            }
        }
        ImGui::TextUnformatted(s_color_name);
        float col[3] = { 0.5f, 0.5f, 0.5f };
        const int si = scene_selected(scene);
        if (si >= 0) memcpy(col, scene->d[si].color, sizeof col);
        ImGui::ColorButton("##cur", ImVec4(col[0], col[1], col[2], 1.0f),
                           ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoTooltip, ImVec2(pw, 30.0f * dp));
        static const char *kFmt[3] = { "R %.2f", "G %.2f", "B %.2f" };
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(16.0f * dp, 14.5f * dp));
        for (int k = 0; k < 3; k++) {
            ImGui::PushID(k);
            ImGui::SetNextItemWidth(pw);
            bool ch = ImGui::SliderFloat("##rgb", &col[k], 0.0f, 1.0f, kFmt[k]);
            if (ImGui::IsItemActivated()) undo_push(undo, scene);
            if (ch) {
                paint_selected(scene, col);
                s_color_name = "Custom RGB";
            }
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        grab_rect(s_cl0, s_cl1);
        ImGui::End();
    } else {
        s_cl0 = s_cl1 = ImVec2(0, 0);
    }

    /* ---- Tools panel: Array / Mirror (object mode), Loop Cut / Mirror (edit mode) ---- */
    if (st->tools_open && (edit || st->block_sel)) {
        const float hw = 134.0f * dp;
        const float step = kSnap[st->snap_idx < 0 || st->snap_idx > 2 ? 1 : st->snap_idx];
        ImGui::SetNextWindowPos(ImVec2(s_pl1.x + 8.0f * dp, py));
        ImGui::Begin("##tools", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
        if (!edit) {
            static const char *cl[3] = { "Count X", "Count Y", "Count Z" };
            static const char *ol[3] = { "Offset X", "Offset Y", "Offset Z" };
            ImGui::TextUnformatted("Array (linked copies)");
            for (int k = 0; k < 3; k++) step_row_i(cl[k], &st->arr_cnt[k], 1, 64, dp, btn);
            for (int k = 0; k < 3; k++) step_row_f(ol[k], &st->arr_off[k], step, -100.0f, 100.0f, dp, btn);
            if (ImGui::Button("Fit Size", ImVec2(hw, btn))) st->do_array_fit = 1;
            ImGui::SameLine();
            if (ImGui::Button("Apply Array", ImVec2(hw, btn))) st->do_array = 1;
            ImGui::Separator();
            ImGui::TextUnformatted("Mirror piece (X/Y: world axis, Z: in place)");
        } else {
            ImGui::TextUnformatted("Loop Cut (Ctrl+R)");
            if (!st->has_sel) ImGui::BeginDisabled();
            if (ImGui::Button("Loop Cut", ImVec2(2.0f * hw + ImGui::GetStyle().ItemSpacing.x, btn))) st->do_loopcut = 1;
            if (!st->has_sel) ImGui::EndDisabled();
            if (!st->lc_active) ImGui::BeginDisabled();
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(16.0f * dp, 14.5f * dp));
            ImGui::SetNextItemWidth(2.0f * hw + ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::SliderFloat("##slide", &st->lc_slide, -0.5f, 0.5f, "Slide %.2f")) st->lc_changed = 1;
            ImGui::PopStyleVar();
            if (!st->lc_active) ImGui::EndDisabled();
            ImGui::Separator();
            ImGui::TextUnformatted("Mirror mesh (local axis)");
        }
        static const char *ml[3] = { "Mirror X", "Mirror Y", "Mirror Z" };
        for (int k = 0; k < 3; k++) {
            if (k) ImGui::SameLine();
            if (ImGui::Button(ml[k], ImVec2(86.0f * dp, btn))) st->do_mirror = k + 1;
        }
        grab_rect(s_tl0, s_tl1);
        ImGui::End();
    } else {
        s_tl0 = s_tl1 = ImVec2(0, 0);
    }

    /* ---- bottom status bar ---- */
    const ImGuiStyle &sty = ImGui::GetStyle();
    float sh = ImGui::GetTextLineHeight() + sty.WindowPadding.y * 2.0f;
    ImGui::SetNextWindowPos(ImVec2(0, disp.y - sh));
    ImGui::SetNextWindowSize(ImVec2(disp.x, sh));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##status", nullptr, fl | ImGuiWindowFlags_NoBringToFrontOnFocus);
    vec3 p = cam_position(cam);
    ImGui::Text("FPS %.0f | %s %s | %s | Axis %s | Snap %s | Blocks %d | Cam %.1f,%.1f,%.1f | Prs %.2f",
                st->fps, edit ? "Edit" : "Object", edit ? kSubLbl[st->sel_mode % 3] : "",
                kToolLbl[st->tool & 3], kAxisLbl[st->axis % 5],
                st->snap_on ? kSnapLbl[st->snap_idx < 0 || st->snap_idx > 2 ? 1 : st->snap_idx] : "Off",
                st->n_blocks, p.x, p.y, p.z, st->pressure);
    s_sb0 = ImGui::GetWindowPos();
    ImVec2 sz = ImGui::GetWindowSize();
    s_sb1 = ImVec2(s_sb0.x + sz.x, s_sb0.y + sz.y);
    ImGui::End();
    ImGui::PopStyleVar();

    /* ---- scene outliner: edge tab + collapsible right drawer ---- */
    {
        const float dw = 300.0f * dp, tw = 52.0f * dp, mg = 12.0f * dp, pad = sty.WindowPadding.x;
        const float dx = disp.x - dw - mg;
        const float tx = st->ol_open ? dx - tw - 2.0f * pad - 6.0f * dp : disp.x - tw - 2.0f * pad - mg;
        ImGui::SetNextWindowPos(ImVec2(tx, disp.y * 0.5f - btn));
        ImGui::Begin("##oltab", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
        if (ImGui::Button(st->ol_open ? ">" : "List", ImVec2(tw, btn * 2.0f))) st->ol_open = !st->ol_open;
        grab_rect(s_ob0, s_ob1);
        ImGui::End();

        if (st->ol_open) {
            ImGui::SetNextWindowPos(ImVec2(dx, mg));
            ImGui::SetNextWindowSize(ImVec2(dw, disp.y - sh - 2.0f * mg));
            ImGui::Begin("##outliner", nullptr, fl);
            ImGui::Text("Outliner (%d)", scene->n);
            const int sel = scene_selected(scene);
            const float footer = sel >= 0 ? btn + sty.ItemSpacing.y : 0.0f;
            float listH = ImGui::GetContentRegionAvail().y - footer;
            if (listH < btn) listH = btn;
            ImGui::BeginChild("##ollist", ImVec2(0.0f, listH));
            {
                ImGuiIO &io = ImGui::GetIO();
                const bool blocked = s_ol_drag; /* a drag-scroll must not trigger row buttons */
                const float bw = 52.0f * dp;
                for (int i = 0; i < scene->n; i++) {
                    MapBlock *b = &scene->d[i];
                    ImGui::PushID(i);
                    if (cbtn(b->visible ? "On" : "Off", ImVec2(bw, btn), b->visible != 0) && !blocked) {
                        undo_push(undo, scene);
                        b->visible = !b->visible;
                    }
                    ImGui::SameLine();
                    const float nw = ImGui::GetContentRegionAvail().x - bw - sty.ItemSpacing.x;
                    if (edit) ImGui::BeginDisabled();
                    if (!b->visible) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.90f, 0.91f, 0.93f, 0.40f));
                    if (cbtn(b->name[0] ? b->name : block_type_name(b->type), ImVec2(nw, btn), b->selected != 0) && !blocked)
                        st->ol_select = i;
                    if (!b->visible) ImGui::PopStyleColor();
                    ImGui::SameLine();
                    if (ImGui::Button("Del", ImVec2(bw, btn)) && !blocked) st->ol_delete = i;
                    if (edit) ImGui::EndDisabled();
                    ImGui::PopID();
                }
                /* touch drag-scroll for the list */
                if (io.MouseDown[0]) {
                    const float ddx = io.MousePos.x - io.MouseClickedPos[0].x;
                    const float ddy = io.MousePos.y - io.MouseClickedPos[0].y;
                    const float thr = 10.0f * dp;
                    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                        (s_ol_drag || ddx * ddx + ddy * ddy > thr * thr)) {
                        s_ol_drag = true;
                        ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseDelta.y);
                    }
                } else {
                    s_ol_drag = false;
                }
            }
            ImGui::EndChild();

            if (sel >= 0) {
                MapBlock *b = &scene->d[sel];
                if (!s_ren_active) snprintf(s_ren, sizeof s_ren, "%s", b->name);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(16.0f * dp, 14.5f * dp));
                ImGui::SetNextItemWidth(-1.0f);
                bool enter = ImGui::InputText("##rename", s_ren, sizeof s_ren, ImGuiInputTextFlags_EnterReturnsTrue);
                bool done = ImGui::IsItemDeactivatedAfterEdit();
                s_ren_active = ImGui::IsItemActive();
                ImGui::PopStyleVar();
                if ((enter || done) && s_ren[0] && strcmp(s_ren, b->name) != 0) {
                    undo_push(undo, scene);
                    snprintf(b->name, sizeof b->name, "%s", s_ren);
                }
            } else {
                s_ren_active = false;
            }
            grab_rect(s_ol0, s_ol1);
            ImGui::End();
        } else {
            s_ol0 = s_ol1 = ImVec2(0, 0);
            s_ren_active = false;
        }
    }

    /* ---- export modal ---- */
    s_modal = st->export_open != 0;
    if (st->export_open) {
        static const char *fmtLbl[4] = { ".FBX", ".GLB", ".OBJ", ".STL" };
        static const float kExpPreset[4] = { 0.01f, 0.1f, 1.0f, 10.0f };
        static const char *kExpLbl[4] = { "x0.01", "x0.1", "x1", "x10" };
        ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.35f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::Begin("##export", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::TextUnformatted("Name (export + project):");
        ImGui::SetNextItemWidth(280.0f * dp);
        ImGui::InputText("##mapname", st->export_name, sizeof st->export_name);
        ImGui::TextUnformatted("Scale (1 unit = 1 m):");
        ImGui::SetNextItemWidth(280.0f * dp);
        ImGui::InputFloat("##expscale", &st->export_scale, 0.0f, 0.0f, "%.4g");
        for (int i = 0; i < 4; i++) {
            if (i) ImGui::SameLine();
            if (cbtn(kExpLbl[i], ImVec2(62.0f * dp, btn), st->export_scale == kExpPreset[i]))
                st->export_scale = kExpPreset[i];
        }
        for (int i = 0; i < 4; i++) {
            if (ImGui::Button(fmtLbl[i], ImVec2(134.0f * dp, btn))) {
                st->do_export = i + 1; /* EXP_FBX, EXP_GLB, EXP_OBJ, EXP_STL */
                st->export_open = 0;
            }
            if ((i & 1) == 0) ImGui::SameLine();
        }
        if (ImGui::Button("Cancel", ImVec2(278.0f * dp, btn))) st->export_open = 0;
        ImGui::End();
    }

    /* ---- toast ---- */
    draw_toast(disp, disp.y - sh, dp, fl);

    ImGui::Render();
}

void ui_render() { ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData()); }
