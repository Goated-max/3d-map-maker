#ifndef MESH_EDIT_H
#define MESH_EDIT_H
#include <stdint.h>
#include "math3d.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { SEL_VERT, SEL_EDGE, SEL_FACE };

/* Flat arrays, integer-indexed. Face i = f[4i..4i+3]; f[4i+3] == -1 => triangle. */
typedef struct {
    float   *v;  int nv, capv;   /* 3 floats / vertex */
    uint8_t *vs;                 /* per-vertex selected */
    int     *f;  int nf, capf;   /* 4 ints / face */
    uint8_t *fs;                 /* per-face selected */
    int     *e;  int ne, cape;   /* 2 ints / edge, derived */
} EditableMesh;

/* world = R*(s*local) + t ; R row-major 3x3 */
typedef struct { float R[9], s[3], t[3]; } Xf;
void xf_apply(const Xf *x, const float l[3], float w[3]);
void xf_inv(const Xf *x, const float w[3], float l[3]);
void xf_inv_dir(const Xf *x, const float w[3], float l[3]);
void xf_nrm(const Xf *x, const float n[3], float out[3]);

void emesh_init(EditableMesh *m);
void emesh_free(EditableMesh *m);
int  emesh_from_type(EditableMesh *m, int block_type);
int  emesh_copy(EditableMesh *dst, const EditableMesh *src);
void emesh_rebuild_edges(EditableMesh *m);

void emesh_flush(EditableMesh *m, int mode);
void emesh_set_mode(EditableMesh *m, int new_mode);
void emesh_select(EditableMesh *m, int mode, int idx, int extend);
int  emesh_is_selected(const EditableMesh *m, int mode, int idx);
int  emesh_has_selection(const EditableMesh *m);

int  emesh_project(const float vp[16], const float w[3], int sw, int sh, float *sx, float *sy);
int  emesh_pick(const EditableMesh *m, const Xf *xf, const float vp[16], int sw, int sh,
                float sx, float sy, int mode, float radius_px, vec3 ray_o, vec3 ray_d);
int  emesh_ray_local(const EditableMesh *m, vec3 o, vec3 d, float *t);

int  emesh_extrude(EditableMesh *m);              /* selected faces; caps stay selected */
int  emesh_delete(EditableMesh *m, int mode);     /* returns faces removed */
void emesh_sel_normal(const EditableMesh *m, float out[3]);  /* local space */
void emesh_sel_center(const EditableMesh *m, float out[3]);  /* local space */
void emesh_op_move(EditableMesh *m, const EditableMesh *base, const Xf *x, const float dw[3]);
void emesh_op_scale(EditableMesh *m, const EditableMesh *base, const Xf *x,
                    const float pivot_w[3], const float f[3], float step);

int  emesh_flip(EditableMesh *m, int axis, float c);             /* v[axis] = c - v[axis], flips winding */
int  emesh_mirror(EditableMesh *m, int axis);                    /* axis 0=X 1=Y 2=Z (local); flips winding */
int  emesh_loop_cut(EditableMesh *m, int sel_mode, float slide); /* quads cut (0 = nothing); slide -0.5..0.5 */

#ifdef __cplusplus
}
#endif
#endif
