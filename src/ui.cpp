#include "ui.h"
#include "map_scene.h"
#include "export.h"
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"
#include <stdio.h>
#include <string.h>

static float  s_dp = 1.0f;
static bool   s_modal = false;
static ImVec2 s_tb0, s_tb1, s_sb0, s_sb1, s_pl0, s_pl1, s_mn0, s_mn1;
static char   s_toast[320];
static Uint32 s_toast_t = 0;
static int    s_col = 0;

static const float kSnap[3] = { 0.25f, 0.5f, 1.0f };
static const char *kSnapLbl[3] = { "0.25m", "0.5m", "1.0m" };
static const char *kToolLbl[4] = { "Select", "Move", "Rotate", "Scale" };
static const char *kSubLbl[3] = { "Vertex", "Edge", "Face" };
static const char *kAxisLbl[5] = { "Free", "X", "Y", "Z", "Nrm" };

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
    if (!ImGui_ImplOpenGL3_Init("#version 100")) return false;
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
           in_rect(x, y, s_pl0, s_pl1) || in_rect(x, y, s_mn0, s_mn1);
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

void ui_frame(UiState *st, const OrbitCam *cam) {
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

    /* ---- floating top bar ---- */
    ImGui::SetNextWindowPos(ImVec2(12.0f * dp, 12.0f * dp));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(disp.x - 24.0f * dp, disp.y));
    ImGui::Begin("##toolbar", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
    {
        float limit = disp.x - 12.0f * dp - ImGui::GetStyle().WindowPadding.x;
        bool first = true;
        bool on = st->show_grid != 0;
        if (bar_btn("Add Piece", btn, limit, first, st->add_open != 0, !edit)) st->add_open = !st->add_open;
        if (bar_btn(edit ? "Object Mode" : "Edit Mode", btn, limit, first, edit, edit || st->block_sel != 0)) st->do_edit = 1;
        if (bar_btn("Duplicate", btn, limit, first, false, !edit && st->block_sel != 0)) st->do_dup = 1;
        if (bar_btn("Delete", btn, limit, first, false, st->has_sel != 0)) st->do_del = 1;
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

    /* ---- export modal ---- */
    s_modal = st->export_open != 0;
    if (st->export_open) {
        static const char *fmtLbl[4] = { ".FBX", ".GLB", ".OBJ", ".STL" };
        static const float kExpPreset[4] = { 0.01f, 0.1f, 1.0f, 10.0f };
        static const char *kExpLbl[4] = { "x0.01", "x0.1", "x1", "x10" };
        ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.35f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::Begin("##export", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::TextUnformatted("Export map - name:");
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
    if (s_toast[0] && (SDL_GetTicks() - s_toast_t) < 5000) {
        ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y - sh - 12.0f * dp), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::Begin("##toast", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs);
        ImGui::PushTextWrapPos(disp.x * 0.8f);
        ImGui::TextUnformatted(s_toast);
        ImGui::PopTextWrapPos();
        ImGui::End();
    }

    ImGui::Render();
}

void ui_render() { ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData()); }
