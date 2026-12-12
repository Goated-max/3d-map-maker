#include "ui.h"
#include "map_scene.h"
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"
#include <stdio.h>

static float s_dp = 1.0f;
static ImVec2 s_tb0, s_tb1, s_sb0, s_sb1, s_pl0, s_pl1, s_mn0, s_mn1;

static const float kSnap[3] = { 0.25f, 0.5f, 1.0f };
static const char *kSnapLbl[3] = { "0.25m", "0.5m", "1.0m" };
static const char *kToolLbl[4] = { "Select", "Move", "Rotate", "Scale" };
static const char *kAxisLbl[4] = { "Free", "X", "Y", "Z" };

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
    return in_rect(x, y, s_tb0, s_tb1) || in_rect(x, y, s_sb0, s_sb1) ||
           in_rect(x, y, s_pl0, s_pl1) || in_rect(x, y, s_mn0, s_mn1);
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

/* toolbar button that wraps to a new row when out of horizontal space */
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

void ui_frame(UiState *st, const OrbitCam *cam) {
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();

    const float dp = s_dp;
    const float btn = 44.0f * dp; /* min touch target */
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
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
        if (bar_btn("Add Piece", btn, limit, first, st->add_open != 0, true)) st->add_open = !st->add_open;
        if (bar_btn("Duplicate", btn, limit, first, false, st->has_sel != 0)) st->do_dup = 1;
        if (bar_btn("Delete", btn, limit, first, false, st->has_sel != 0)) st->do_del = 1;
        if (bar_btn("Export .OBJ", btn, limit, first, false, st->n_blocks > 0)) st->do_export = 1;
        if (bar_btn("Reset View", btn, limit, first, false, true)) st->reset_view = 1;
        if (bar_btn(on ? "Grid: On" : "Grid: Off", btn, limit, first, on, true)) st->show_grid = !st->show_grid;
    }
    grab_rect(s_tb0, s_tb1);
    ImGui::End();

    /* ---- left tool palette ---- */
    const float py = s_tb1.y + 8.0f * dp;
    const ImVec2 bs(84.0f * dp, btn);
    ImGui::SetNextWindowPos(ImVec2(12.0f * dp, py));
    ImGui::Begin("##palette", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
    for (int t = 0; t < 4; t++) {
        if (cbtn(kToolLbl[t], bs, st->tool == t)) st->tool = t;
        if ((t & 1) == 0) ImGui::SameLine();
    }
    if (cbtn("Snap", bs, st->snap_on != 0)) st->snap_on = !st->snap_on;
    ImGui::SameLine();
    if (ImGui::Button(kSnapLbl[st->snap_idx < 0 || st->snap_idx > 2 ? 1 : st->snap_idx], bs))
        st->snap_idx = (st->snap_idx + 1) % 3;
    for (int a = 1; a <= 3; a++) {
        if (cbtn(kAxisLbl[a], bs, st->axis == a)) st->axis = (st->axis == a) ? AXIS_FREE : a;
        if (a == 1 || a == 3) ImGui::SameLine();
    }
    ImGui::SameLine();
    if (ImGui::Button("Free", bs)) st->axis = AXIS_FREE;
    grab_rect(s_pl0, s_pl1);
    ImGui::End();

    /* ---- Add Piece menu ---- */
    if (st->add_open) {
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
    ImGui::Text("FPS %.0f | %s | Axis %s | Snap %s | Blocks %d | Cam %.1f,%.1f,%.1f | Hover %s | Prs %.2f%s%s",
                st->fps, kToolLbl[st->tool & 3], kAxisLbl[st->axis & 3],
                st->snap_on ? kSnapLbl[st->snap_idx < 0 || st->snap_idx > 2 ? 1 : st->snap_idx] : "Off",
                st->n_blocks, p.x, p.y, p.z, st->hover ? "yes" : "no", st->pressure,
                st->msg[0] ? " | " : "", st->msg);
    s_sb0 = ImGui::GetWindowPos();
    ImVec2 sz = ImGui::GetWindowSize();
    s_sb1 = ImVec2(s_sb0.x + sz.x, s_sb0.y + sz.y);
    ImGui::End();
    ImGui::PopStyleVar();

    ImGui::Render();
}

void ui_render() { ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData()); }
