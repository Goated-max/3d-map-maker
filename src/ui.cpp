#include "ui.h"
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"

static float s_dp = 1.0f;
static ImVec2 s_tb0, s_tb1, s_sb0, s_sb1;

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

bool ui_hit(float x, float y) {
    return (x >= s_tb0.x && x <= s_tb1.x && y >= s_tb0.y && y <= s_tb1.y) ||
           (x >= s_sb0.x && x <= s_sb1.x && y >= s_sb0.y && y <= s_sb1.y);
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

    /* floating top toolbar */
    ImGui::SetNextWindowPos(ImVec2(12.0f * dp, 12.0f * dp));
    ImGui::Begin("##toolbar", nullptr, fl | ImGuiWindowFlags_AlwaysAutoResize);
    if (ImGui::Button("Reset View", ImVec2(0, btn))) st->reset_view = 1;
    ImGui::SameLine();
    bool on = st->show_grid != 0;
    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.44f, 0.86f, 1.0f));
    if (ImGui::Button(on ? "Grid: On" : "Grid: Off", ImVec2(0, btn))) st->show_grid = !st->show_grid;
    if (on) ImGui::PopStyleColor();
    s_tb0 = ImGui::GetWindowPos();
    ImVec2 sz = ImGui::GetWindowSize();
    s_tb1 = ImVec2(s_tb0.x + sz.x, s_tb0.y + sz.y);
    ImGui::End();

    /* bottom status bar */
    const ImGuiStyle &sty = ImGui::GetStyle();
    float sh = ImGui::GetTextLineHeight() + sty.WindowPadding.y * 2.0f;
    ImGui::SetNextWindowPos(ImVec2(0, disp.y - sh));
    ImGui::SetNextWindowSize(ImVec2(disp.x, sh));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##status", nullptr, fl | ImGuiWindowFlags_NoBringToFrontOnFocus);
    vec3 p = cam_position(cam);
    ImGui::Text("FPS %.0f  |  Cam %.2f, %.2f, %.2f  |  Hover %s  |  Pressure %.2f",
                st->fps, p.x, p.y, p.z, st->hover ? "yes" : "no", st->pressure);
    s_sb0 = ImGui::GetWindowPos();
    sz = ImGui::GetWindowSize();
    s_sb1 = ImVec2(s_sb0.x + sz.x, s_sb0.y + sz.y);
    ImGui::End();
    ImGui::PopStyleVar();

    ImGui::Render();
}

void ui_render() { ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData()); }
