#include <SDL.h>
#include <math.h>
#include "math3d.h"
#include "viewport.h"
#include "ui.h"

/* Note: SDL2 has no pen API. S Pen arrives as touch (pressure via tfinger.pressure)
   and hover arrives as non-touch mouse motion. */

struct Touch { SDL_FingerID id; float x, y; int active; };

static Touch  g_t[2];
static OrbitCam g_cam;
static UiState  g_ui = {1, 0, 0.0f, 0.0f, 0};
static int    g_w = 1, g_h = 1;
static int    g_mid = 0, g_left = 0, g_mouse_ui = 0;
static Uint32 g_hover_ms = 0;

static int touch_count() { return g_t[0].active + g_t[1].active; }

static void touch_down(const SDL_Event &e) {
    float x = e.tfinger.x * g_w, y = e.tfinger.y * g_h;
    g_ui.pressure = e.tfinger.pressure;
    if (ui_hit(x, y)) return;
    for (int i = 0; i < 2; i++) {
        if (!g_t[i].active) {
            g_t[i].active = 1; g_t[i].id = e.tfinger.fingerId;
            g_t[i].x = x; g_t[i].y = y;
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
        cam_orbit(&g_cam, nx - g_t[idx].x, ny - g_t[idx].y);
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
        if (g_t[i].active && g_t[i].id == e.tfinger.fingerId) g_t[i].active = 0;
    if (!touch_count()) g_ui.pressure = 0.0f;
}

static void key_down(const SDL_Event &e) {
    if (e.key.repeat) return;
    SDL_Scancode sc = e.key.keysym.scancode;
    int ctrl = (e.key.keysym.mod & KMOD_CTRL) != 0;
    switch (sc) {
    case SDL_SCANCODE_1: case SDL_SCANCODE_KP_1: cam_set_view(&g_cam, ctrl ? VIEW_BACK : VIEW_FRONT); break;
    case SDL_SCANCODE_3: case SDL_SCANCODE_KP_3: cam_set_view(&g_cam, ctrl ? VIEW_LEFT : VIEW_RIGHT); break;
    case SDL_SCANCODE_7: case SDL_SCANCODE_KP_7: cam_set_view(&g_cam, ctrl ? VIEW_BOTTOM : VIEW_TOP); break;
    case SDL_SCANCODE_HOME: cam_reset(&g_cam); break;
    case SDL_SCANCODE_R: if (!ctrl) cam_reset(&g_cam); break;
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

    if (!viewport_init()) return 1;
    if (!ui_init(win, ctx, dp)) return 1;
    cam_reset(&g_cam);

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
            case SDL_APP_WILLENTERBACKGROUND: paused = 1; break;
            case SDL_APP_DIDENTERFOREGROUND:
                paused = 0;
                g_t[0].active = g_t[1].active = 0;
                break;
            case SDL_FINGERDOWN: touch_down(e); break;
            case SDL_FINGERMOTION: touch_move(e); break;
            case SDL_FINGERUP: touch_up(e); break;
            case SDL_KEYDOWN: key_down(e); break;
            case SDL_MOUSEBUTTONDOWN:
                if (e.button.which == SDL_TOUCH_MOUSEID) break;
                g_mouse_ui = ui_hit((float)e.button.x, (float)e.button.y);
                if (!g_mouse_ui) {
                    if (e.button.button == SDL_BUTTON_MIDDLE) g_mid = 1;
                    if (e.button.button == SDL_BUTTON_LEFT) g_left = 1;
                }
                break;
            case SDL_MOUSEBUTTONUP:
                if (e.button.which == SDL_TOUCH_MOUSEID) break;
                if (e.button.button == SDL_BUTTON_MIDDLE) g_mid = 0;
                if (e.button.button == SDL_BUTTON_LEFT) g_left = 0;
                break;
            case SDL_MOUSEMOTION: {
                if (e.motion.which == SDL_TOUCH_MOUSEID) break;
                g_hover_ms = SDL_GetTicks();
                SDL_Keymod m = SDL_GetModState();
                float dx = (float)e.motion.xrel, dy = (float)e.motion.yrel;
                if (g_mid) {
                    if (m & KMOD_SHIFT) cam_pan(&g_cam, dx, dy, (float)g_h);
                    else cam_orbit(&g_cam, dx, dy);
                } else if (g_left && (m & KMOD_ALT)) {
                    cam_orbit(&g_cam, dx, dy);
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

        ui_frame(&g_ui, &g_cam);
        viewport_render(&g_cam, g_w, g_h, g_ui.show_grid);
        ui_render();
        SDL_GL_SwapWindow(win);
    }

    ui_shutdown();
    viewport_shutdown();
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
