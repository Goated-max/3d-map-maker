#ifndef VIEWPORT_H
#define VIEWPORT_H
#include "math3d.h"
#include "map_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

int  viewport_init(void);
void viewport_shutdown(void);
void viewport_set_dp(float dp);
void viewport_render(const OrbitCam *cam, int w, int h, int show_grid,
                     const MapScene *scene, int edit_block);

#ifdef __cplusplus
}
#endif
#endif
