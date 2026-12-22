#ifndef MAP_SCENE_H
#define MAP_SCENE_H
#include <stdint.h>
#include "mesh_edit.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { BLK_CUBE, BLK_FLOOR, BLK_WALL, BLK_RAMP, BLK_STAIRS, BLK_PILLAR, BLK_COUNT };

/* Local space: x,y in [-0.5,0.5], z in [0,1]; origin = bottom centre. rot = radians (Euler XYZ). */
typedef struct {
    int   type;
    float pos[3], rot[3], scale[3], color[3];
    int   selected;
    int   mesh; /* index into MapScene.m, -1 = built-in primitive; blocks may share one mesh (linked) */
    int   visible; /* 0 = hidden in viewport and picking */
    char  name[24];
} MapBlock;

typedef struct {
    MapBlock *d; int n, cap;
    EditableMesh *m; int nm, capm; /* edited meshes; slot is free when m[i].v == NULL */
} MapScene;

void        scene_init(MapScene *s);
void        scene_free(MapScene *s);
int         scene_add(MapScene *s, int type, float x, float y, float z);
int         scene_duplicate(MapScene *s, int idx);
void        scene_remove(MapScene *s, int idx);
void        scene_select_only(MapScene *s, int idx); /* idx<0 clears */
int         scene_selected(const MapScene *s);       /* first selected or -1 */
int         scene_export_obj(const MapScene *s, const char *path); /* blocks written or -1 */
const char *block_type_name(int type);
int         scene_make_editable(MapScene *s, int idx); /* returns mesh index or -1 */
void        block_xf(const MapBlock *b, Xf *x);

/* Linked array: cx*cy*cz instances of block idx (original stays at 0,0,0), spaced by (ox,oy,oz) in world units.
   Copies share the same mesh slot (zero extra vertex RAM). Returns instances added, 0 if nothing to add, -1 on failure. */
int         scene_array(MapScene *s, int idx, int cx, int cy, int cz, float ox, float oy, float oz);
/* Mirror every selected block across a world plane (X/Y: through the origin, Z: its own mid-height).
   Primitives become editable meshes; shared meshes are un-linked first. Returns blocks mirrored, -1 on failure. */
int         scene_mirror_selected(MapScene *s, int axis);
/* Adds a block owning *src (moved in, cleared). Mesh is in block-local space, block at pos with identity rot/scale. */
int         scene_add_mesh(MapScene *s, EditableMesh *src, const char *name, const float col[3], const float pos[3]);
/* World-space AABB size of a block (for array spacing). */
void        scene_block_extent(const MapScene *s, int idx, float ext[3]);

/* R row-major 3x3; model column-major 4x4; nrm column-major 3x3 (R*S^-1). Either out may be NULL. */
void block_rot(const MapBlock *b, float R[9]);
void block_matrix(const MapBlock *b, float model[16], float nrm[9]);
/* Snap world-AABB min corner to grid. mask: 1=X 2=Y 4=Z */
void block_snap_min(MapBlock *b, float step, int mask);

/* Shared primitive mesh data (flat arrays) */
int             prim_build(void);
void            prim_free(void);
const float    *prim_verts(int *n_floats);       /* pos3+nrm3 per vertex */
const uint16_t *prim_indices(int *n);
const float    *prim_lines(int *n_floats);       /* pos3 per vertex, GL_LINES pairs */
void            prim_tri_range(int type, int *first, int *count);   /* index range */
void            prim_line_range(int type, int *first, int *count);  /* vertex range */

#ifdef __cplusplus
}
#endif
#endif
