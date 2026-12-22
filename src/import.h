#ifndef IMPORT_H
#define IMPORT_H
#include "map_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 1 if the file starts with the .map project magic. */
int import_is_project(const char *path);

/* Detects the format from the file content (GLB, FBX binary/ASCII, OBJ, STL) and appends one block per mesh.
   Returns blocks added (> 0); 0 on failure (msg explains). The scene is untouched on failure. */
int import_file(MapScene *s, const char *path, char *msg, int msg_cap);

#ifdef __cplusplus
}
#endif
#endif
