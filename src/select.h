#ifndef SELECT_H
#define SELECT_H
#include "math3d.h"
#include "map_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

void sel_ray(const OrbitCam *c, float sx, float sy, int w, int h, vec3 *o, vec3 *d);
int  sel_pick(const MapScene *s, vec3 o, vec3 d, float *t_out);  /* nearest block or -1 */
int  sel_ray_plane(vec3 o, vec3 d, vec3 p0, vec3 n, vec3 *hit);  /* 1 on hit */

#ifdef __cplusplus
}
#endif
#endif
