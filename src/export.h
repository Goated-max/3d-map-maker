#ifndef EXPORT_H
#define EXPORT_H
#include "map_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { EXP_FBX = 1, EXP_GLB, EXP_OBJ, EXP_STL };

/* returns 0 fail, 1 saved (msg = path), 2 waiting on Android file picker (result via export_poll) */
int export_scene(const MapScene *s, const char *name, int fmt, char *msg, int msg_cap);
/* returns 1 once per finished picker save/cancel */
int export_poll(char *msg, int msg_cap);

#ifdef __cplusplus
}
#endif
#endif
