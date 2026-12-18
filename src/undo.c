#include "undo.h"
#include <stdlib.h>
#include <string.h>

static int ring_at(const UndoRing *r, int k) { return (r->head + k) % UNDO_MAX; }

static void snap_free(UndoSnap *s) {
    for (int i = 0; i < s->nm; i++) emesh_free(&s->m[i]);
    free(s->b);
    free(s->m);
    memset(s, 0, sizeof *s);
}

static size_t mesh_bytes(const EditableMesh *m) {
    return sizeof *m + (size_t)m->nv * 13u + (size_t)m->nf * 17u + (size_t)m->ne * 8u;
}

/* Deep copy blocks + the edited meshes they reference. Linked instances keep sharing one mesh copy. */
static int snap_from(UndoSnap *d, const MapBlock *b, int nb, const EditableMesh *m, int nm) {
    int need = 0;
    int *map = NULL;
    memset(d, 0, sizeof *d);
    if (nm > 0) {
        map = (int *)malloc((size_t)nm * sizeof(int));
        if (!map) return 0;
        for (int i = 0; i < nm; i++) map[i] = -1;
    }
    for (int i = 0; i < nb; i++) {
        int mi = b[i].mesh;
        if (mi >= 0 && mi < nm && m[mi].v && map[mi] < 0) map[mi] = need++;
    }
    if (nb > 0) {
        d->b = (MapBlock *)malloc((size_t)nb * sizeof(MapBlock));
        if (!d->b) { free(map); return 0; }
    }
    if (need > 0) {
        d->m = (EditableMesh *)calloc((size_t)need, sizeof(EditableMesh));
        if (!d->m) { free(d->b); free(map); memset(d, 0, sizeof *d); return 0; }
    }
    d->nb = nb;
    d->nm = need;
    d->bytes = (size_t)nb * sizeof(MapBlock);
    for (int j = 0; j < nm; j++) {
        if (map[j] < 0) continue;
        if (!emesh_copy(&d->m[map[j]], &m[j])) { free(map); snap_free(d); return 0; }
        d->bytes += mesh_bytes(&d->m[map[j]]);
    }
    for (int i = 0; i < nb; i++) {
        int mi = b[i].mesh;
        d->b[i] = b[i];
        d->b[i].mesh = (mi >= 0 && mi < nm && m[mi].v) ? map[mi] : -1;
    }
    free(map);
    return 1;
}

/* Replace the scene contents with a fresh copy of the snapshot (all-or-nothing). */
static int restore(MapScene *sc, const UndoSnap *sn) {
    UndoSnap t;
    if (!snap_from(&t, sn->b, sn->nb, sn->m, sn->nm)) return 0;
    for (int i = 0; i < sc->nm; i++) emesh_free(&sc->m[i]);
    free(sc->m);
    free(sc->d);
    sc->d = t.b; sc->n = sc->cap = t.nb;
    sc->m = t.m; sc->nm = sc->capm = t.nm;
    return 1;
}

static size_t ring_bytes(const UndoRing *r) {
    size_t t = 0;
    for (int k = 0; k < r->count; k++) t += r->s[ring_at(r, k)].bytes;
    return t;
}

static void ring_drop_oldest(UndoRing *r) {
    snap_free(&r->s[r->head]);
    r->head = (r->head + 1) % UNDO_MAX;
    r->count--;
}

/* Takes ownership of *sn. */
static void ring_push(UndoRing *r, UndoSnap *sn) {
    if (r->count == UNDO_MAX) ring_drop_oldest(r);
    r->s[ring_at(r, r->count)] = *sn;
    r->count++;
    memset(sn, 0, sizeof *sn);
    while (r->count > 1 && ring_bytes(r) > UNDO_BYTES_MAX) ring_drop_oldest(r);
}

static int ring_pop(UndoRing *r, UndoSnap *out) {
    if (r->count <= 0) return 0;
    r->count--;
    int i = ring_at(r, r->count);
    *out = r->s[i];
    memset(&r->s[i], 0, sizeof(UndoSnap));
    return 1;
}

static void ring_clear(UndoRing *r) {
    UndoSnap t;
    while (ring_pop(r, &t)) snap_free(&t);
    r->head = 0;
}

void undo_init(Undo *u) { memset(u, 0, sizeof *u); }

void undo_free(Undo *u) {
    ring_clear(&u->undo);
    ring_clear(&u->redo);
}

int undo_push(Undo *u, const MapScene *s) {
    UndoSnap sn;
    if (!snap_from(&sn, s->d, s->n, s->m, s->nm)) return 0;
    ring_clear(&u->redo);
    ring_push(&u->undo, &sn);
    return 1;
}

void undo_drop(Undo *u) {
    UndoSnap t;
    if (ring_pop(&u->undo, &t)) snap_free(&t);
}

/* Move one step: restore newest snapshot of `from`, push the current scene onto `to`. */
static int step(MapScene *s, UndoRing *from, UndoRing *to) {
    UndoSnap cur, top;
    if (from->count <= 0) return 0;
    if (!snap_from(&cur, s->d, s->n, s->m, s->nm)) return 0;
    if (!restore(s, &from->s[ring_at(from, from->count - 1)])) { snap_free(&cur); return 0; }
    if (ring_pop(from, &top)) snap_free(&top);
    ring_push(to, &cur);
    return 1;
}

int undo_undo(Undo *u, MapScene *s) { return step(s, &u->undo, &u->redo); }
int undo_redo(Undo *u, MapScene *s) { return step(s, &u->redo, &u->undo); }
int undo_can_undo(const Undo *u) { return u->undo.count > 0; }
int undo_can_redo(const Undo *u) { return u->redo.count > 0; }
size_t undo_bytes(const Undo *u) { return ring_bytes(&u->undo) + ring_bytes(&u->redo); }
