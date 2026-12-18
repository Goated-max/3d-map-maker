#ifndef WALK_MODE_H
#define WALK_MODE_H
#include "math3d.h"
#include "map_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

#define WALK_EYE     1.7f   /* eye height above the feet (m) */
#define WALK_RADIUS  0.4f   /* collision radius (m) */
#define WALK_HEIGHT  1.8f   /* body height (m) */
#define WALK_STEP    0.5f   /* max step-up (stairs, kerbs) */
#define WALK_SPEED   4.0f   /* m/s */
#define WALK_GRAVITY 22.0f  /* m/s^2 */
#define WALK_JUMP_V  6.5f   /* m/s */

/* Everything lives in this struct: no heap allocation anywhere in walk mode. Z is up, yaw 0 faces +X. */
typedef struct {
    int   active;
    float x, y, z;            /* feet position */
    float yaw, pitch;         /* radians */
    float vz;                 /* vertical velocity */
    int   grounded;
    float spawn[3];
    /* inputs, written by the caller every frame */
    float move_x, move_y;     /* strafe right +, forward + (length > 1 is normalised) */
    float look_dx, look_dy;   /* pixels since the last update (consumed by walk_update) */
    float look_sens;          /* radians per pixel */
    int   jump;               /* one-shot request (consumed) */
} Walker;

typedef struct { float cx, cy, r; } WalkCircle;

void walk_enter(Walker *w, const MapScene *s, const OrbitCam *cam); /* spawns at the orbit target */
void walk_exit(Walker *w);
void walk_update(Walker *w, const MapScene *s, float dt);
void walk_camera(const Walker *w, OrbitCam *cam);                    /* fills target/yaw/pitch/dist, keeps fov */

/* Touch UI layout in pixels (dp = density scale): idle joystick base and the Jump button. */
void walk_layout_joy(int screen_w, int screen_h, float dp, WalkCircle *c);
void walk_layout_jump(int screen_w, int screen_h, float dp, WalkCircle *c);

#ifdef __cplusplus
}
#endif
#endif
