#include "math3d.h"
#include <math.h>

#define D2R 0.01745329252f
#define PITCH_MAX 1.5533f /* 89 deg */

vec3 v3(float x, float y, float z) { vec3 r = {x, y, z}; return r; }
vec3 v3_add(vec3 a, vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
vec3 v3_sub(vec3 a, vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
vec3 v3_scale(vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
float v3_dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
vec3 v3_cross(vec3 a, vec3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
float v3_len(vec3 a) { return sqrtf(v3_dot(a, a)); }
vec3 v3_norm(vec3 a) {
    float l = v3_len(a);
    return l > 1e-8f ? v3_scale(a, 1.0f / l) : a;
}

mat4 mat4_identity(void) {
    mat4 r = {{0}};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

mat4 mat4_mul(mat4 a, mat4 b) {
    mat4 r;
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

mat4 mat4_perspective(float fovy, float aspect, float n, float f) {
    mat4 r = {{0}};
    float t = 1.0f / tanf(fovy * 0.5f);
    r.m[0] = t / aspect;
    r.m[5] = t;
    r.m[10] = (f + n) / (n - f);
    r.m[11] = -1.0f;
    r.m[14] = 2.0f * f * n / (n - f);
    return r;
}

mat4 mat4_lookat(vec3 e, vec3 c, vec3 up) {
    vec3 f = v3_norm(v3_sub(c, e));
    vec3 s = v3_norm(v3_cross(f, up));
    vec3 u = v3_cross(s, f);
    mat4 r = mat4_identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8]  = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9]  = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -v3_dot(s, e);
    r.m[13] = -v3_dot(u, e);
    r.m[14] = v3_dot(f, e);
    return r;
}

void cam_reset(OrbitCam *c) {
    c->target = v3(0.0f, 0.0f, 1.0f);
    c->yaw = -60.0f * D2R;
    c->pitch = 30.0f * D2R;
    c->dist = 8.0f;
    c->fov = 45.0f * D2R;
}

void cam_set_view(OrbitCam *c, int p) {
    switch (p) {
    case VIEW_FRONT:  c->yaw = -90.0f * D2R; c->pitch = 0; break;
    case VIEW_BACK:   c->yaw =  90.0f * D2R; c->pitch = 0; break;
    case VIEW_RIGHT:  c->yaw = 0;            c->pitch = 0; break;
    case VIEW_LEFT:   c->yaw = 180.0f * D2R; c->pitch = 0; break;
    case VIEW_TOP:    c->yaw = -90.0f * D2R; c->pitch =  PITCH_MAX; break;
    case VIEW_BOTTOM: c->yaw = -90.0f * D2R; c->pitch = -PITCH_MAX; break;
    }
}

vec3 cam_position(const OrbitCam *c) {
    float cp = cosf(c->pitch);
    return v3(c->target.x + c->dist * cp * cosf(c->yaw),
              c->target.y + c->dist * cp * sinf(c->yaw),
              c->target.z + c->dist * sinf(c->pitch));
}

mat4 cam_view(const OrbitCam *c) {
    return mat4_lookat(cam_position(c), c->target, v3(0.0f, 0.0f, 1.0f));
}

void cam_orbit(OrbitCam *c, float dx, float dy) {
    c->yaw -= dx * 0.008f;
    c->pitch += dy * 0.008f;
    if (c->pitch > PITCH_MAX) c->pitch = PITCH_MAX;
    if (c->pitch < -PITCH_MAX) c->pitch = -PITCH_MAX;
}

void cam_pan(OrbitCam *c, float dx, float dy, float vh) {
    if (vh < 1.0f) return;
    vec3 f = v3_norm(v3_sub(c->target, cam_position(c)));
    vec3 r = v3_norm(v3_cross(f, v3(0.0f, 0.0f, 1.0f)));
    vec3 u = v3_cross(r, f);
    float k = 2.0f * c->dist * tanf(c->fov * 0.5f) / vh;
    c->target = v3_add(c->target, v3_add(v3_scale(r, -dx * k), v3_scale(u, dy * k)));
}

void cam_zoom(OrbitCam *c, float factor) {
    c->dist *= factor;
    if (c->dist < 1.0f) c->dist = 1.0f;
    if (c->dist > 100.0f) c->dist = 100.0f;
}
