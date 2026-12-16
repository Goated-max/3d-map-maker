#ifndef PROJECT_IO_H
#define PROJECT_IO_H
#include "map_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Save <name>.map. Returns 0 fail, 1 saved (msg = path), 2 waiting on Android picker (result via export_poll). */
int  project_save(const MapScene *s, const char *name, char *msg, int msg_cap);

/* Android: launch the system file picker. Returns 1 if launched (result via project_poll_open), 0 if unavailable. */
int  project_request_open(void);

/* Returns 1 when the picker returned a file (path filled, temp copy owned by caller),
   2 when cancelled/failed, 0 when nothing new. */
int  project_poll_open(char *path, int path_cap);

/* Where to look for <name>.map when no picker is available. */
void project_fallback_path(const char *name, char *path, int path_cap);

/* Parse a .map file into the scene. The scene is untouched on failure. Returns 1 on success. */
int  project_load_file(MapScene *s, const char *path, char *msg, int msg_cap);

#ifdef __cplusplus
}
#endif
#endif
