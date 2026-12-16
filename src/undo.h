#ifndef UNDO_H
#define UNDO_H
#include <stddef.h>
#include "map_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

#define UNDO_MAX 20
#define UNDO_BYTES_MAX (8u * 1024u * 1024u) /* oldest steps are dropped beyond this */

/* Compact copy of the whole scene: block array + only the edited meshes in use. */
typedef struct {
    MapBlock     *b; int nb;
    EditableMesh *m; int nm;
    size_t        bytes;
} UndoSnap;

typedef struct {
    UndoSnap s[UNDO_MAX];
    int head, count;
} UndoRing;

typedef struct {
    UndoRing undo, redo;
} Undo;

void   undo_init(Undo *u);
void   undo_free(Undo *u);
int    undo_push(Undo *u, const MapScene *s); /* snapshot BEFORE a change; clears redo; 1 ok */
void   undo_drop(Undo *u);                    /* discard newest undo step without restoring */
int    undo_undo(Undo *u, MapScene *s);       /* 1 if restored */
int    undo_redo(Undo *u, MapScene *s);       /* 1 if restored */
int    undo_can_undo(const Undo *u);
int    undo_can_redo(const Undo *u);
size_t undo_bytes(const Undo *u);

#ifdef __cplusplus
}
#endif
#endif
