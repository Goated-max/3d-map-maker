#ifndef VIEWPORT_H
#define VIEWPORT_H
#include "math3d.h"
#ifdef __cplusplus
extern "C" {
#endif

int  viewport_init(void);
void viewport_shutdown(void);
void viewport_render(const OrbitCam *cam, int w, int h, int show_grid);

#ifdef __cplusplus
}
#endif
#endif
