#ifndef MATH3D_H
#define MATH3D_H
#ifdef __cplusplus
extern "C" {
#endif

typedef struct { float x, y, z; } vec3;
typedef struct { float m[16]; } mat4; /* column-major */

vec3  v3(float x, float y, float z);
vec3  v3_add(vec3 a, vec3 b);
vec3  v3_sub(vec3 a, vec3 b);
vec3  v3_scale(vec3 a, float s);
float v3_dot(vec3 a, vec3 b);
vec3  v3_cross(vec3 a, vec3 b);
float v3_len(vec3 a);
vec3  v3_norm(vec3 a);

mat4 mat4_identity(void);
mat4 mat4_mul(mat4 a, mat4 b);
mat4 mat4_perspective(float fovy_rad, float aspect, float znear, float zfar);
mat4 mat4_lookat(vec3 eye, vec3 center, vec3 up);

/* Z-up orbit camera (Blender convention) */
typedef struct {
    vec3  target;
    float yaw, pitch, dist, fov; /* radians */
} OrbitCam;

enum { VIEW_FRONT, VIEW_BACK, VIEW_RIGHT, VIEW_LEFT, VIEW_TOP, VIEW_BOTTOM };

void  cam_reset(OrbitCam *c);
void  cam_set_view(OrbitCam *c, int preset);
vec3  cam_position(const OrbitCam *c);
mat4  cam_view(const OrbitCam *c);
void  cam_orbit(OrbitCam *c, float dx_px, float dy_px);
void  cam_pan(OrbitCam *c, float dx_px, float dy_px, float viewport_h_px);
void  cam_zoom(OrbitCam *c, float factor);

#ifdef __cplusplus
}
#endif
#endif
