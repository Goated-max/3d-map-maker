#include "mesh_edit.h"
#include "map_scene.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- transforms ---------------- */
void xf_apply(const Xf *x, const float l[3], float w[3]) {
    float a = l[0] * x->s[0], b = l[1] * x->s[1], c = l[2] * x->s[2];
    w[0] = x->R[0] * a + x->R[1] * b + x->R[2] * c + x->t[0];
    w[1] = x->R[3] * a + x->R[4] * b + x->R[5] * c + x->t[1];
    w[2] = x->R[6] * a + x->R[7] * b + x->R[8] * c + x->t[2];
}

void xf_inv_dir(const Xf *x, const float d[3], float l[3]) {
    for (int i = 0; i < 3; i++)
        l[i] = (x->R[i] * d[0] + x->R[3 + i] * d[1] + x->R[6 + i] * d[2]) / x->s[i];
}

void xf_inv(const Xf *x, const float w[3], float l[3]) {
    float d[3] = { w[0] - x->t[0], w[1] - x->t[1], w[2] - x->t[2] };
    xf_inv_dir(x, d, l);
}

void xf_nrm(const Xf *x, const float n[3], float o[3]) {
    float a = n[0] / x->s[0], b = n[1] / x->s[1], c = n[2] / x->s[2];
    o[0] = x->R[0] * a + x->R[1] * b + x->R[2] * c;
    o[1] = x->R[3] * a + x->R[4] * b + x->R[5] * c;
    o[2] = x->R[6] * a + x->R[7] * b + x->R[8] * c;
    float l = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
    if (l > 1e-8f) { o[0] /= l; o[1] /= l; o[2] /= l; }
}

/* ---------------- storage ---------------- */
void emesh_init(EditableMesh *m) { memset(m, 0, sizeof *m); }

void emesh_free(EditableMesh *m) {
    free(m->v); free(m->vs); free(m->f); free(m->fs); free(m->e);
    memset(m, 0, sizeof *m);
}

static int grow_v(EditableMesh *m, int need) {
    if (need <= m->capv) return 1;
    int nc = m->capv ? m->capv : 32;
    while (nc < need) nc *= 2;
    float *p = (float *)realloc(m->v, (size_t)nc * 3 * sizeof(float));
    if (!p) return 0;
    m->v = p;
    uint8_t *q = (uint8_t *)realloc(m->vs, (size_t)nc);
    if (!q) return 0;
    m->vs = q;
    m->capv = nc;
    return 1;
}

static int grow_f(EditableMesh *m, int need) {
    if (need <= m->capf) return 1;
    int nc = m->capf ? m->capf : 32;
    while (nc < need) nc *= 2;
    int *p = (int *)realloc(m->f, (size_t)nc * 4 * sizeof(int));
    if (!p) return 0;
    m->f = p;
    uint8_t *q = (uint8_t *)realloc(m->fs, (size_t)nc);
    if (!q) return 0;
    m->fs = q;
    m->capf = nc;
    return 1;
}

static int push_vert(EditableMesh *m, const float *p) {
    if (!grow_v(m, m->nv + 1)) return -1;
    memcpy(m->v + m->nv * 3, p, 3 * sizeof(float));
    m->vs[m->nv] = 0;
    return m->nv++;
}

static int push_face(EditableMesh *m, int a, int b, int c, int d) {
    if (!grow_f(m, m->nf + 1)) return -1;
    int *p = m->f + m->nf * 4;
    p[0] = a; p[1] = b; p[2] = c; p[3] = d;
    m->fs[m->nf] = 0;
    return m->nf++;
}

static void push_edge(EditableMesh *m, int a, int b) {
    if (m->ne >= m->cape) {
        int nc = m->cape ? m->cape * 2 : 64;
        int *p = (int *)realloc(m->e, (size_t)nc * 2 * sizeof(int));
        if (!p) return;
        m->e = p; m->cape = nc;
    }
    m->e[m->ne * 2] = a; m->e[m->ne * 2 + 1] = b;
    m->ne++;
}

static int face_n(const EditableMesh *m, int f) { return m->f[f * 4 + 3] < 0 ? 3 : 4; }

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* O(E log E): collect every face edge as a 64-bit key, sort, drop duplicates. */
void emesh_rebuild_edges(EditableMesh *m) {
    size_t tot = 0, n = 0;
    m->ne = 0;
    for (int f = 0; f < m->nf; f++) tot += (size_t)face_n(m, f);
    if (!tot) return;
    uint64_t *k = (uint64_t *)malloc(tot * sizeof(uint64_t));
    if (!k) return;
    for (int f = 0; f < m->nf; f++) {
        const int *fv = m->f + f * 4;
        int fn = face_n(m, f);
        for (int j = 0; j < fn; j++) {
            int a = fv[j], b = fv[(j + 1) % fn];
            if (a > b) { int t = a; a = b; b = t; }
            k[n++] = ((uint64_t)(uint32_t)a << 32) | (uint32_t)b;
        }
    }
    qsort(k, n, sizeof(uint64_t), cmp_u64);
    for (size_t i = 0; i < n; i++)
        if (i == 0 || k[i] != k[i - 1]) push_edge(m, (int)(k[i] >> 32), (int)(k[i] & 0xFFFFFFFFu));
    free(k);
}

int emesh_copy(EditableMesh *d, const EditableMesh *s) {
    emesh_free(d);
    int cv = s->nv > 8 ? s->nv : 8, cf = s->nf > 8 ? s->nf : 8, ce = s->ne > 8 ? s->ne : 8;
    d->v  = (float *)malloc((size_t)cv * 3 * sizeof(float));
    d->vs = (uint8_t *)malloc((size_t)cv);
    d->f  = (int *)malloc((size_t)cf * 4 * sizeof(int));
    d->fs = (uint8_t *)malloc((size_t)cf);
    d->e  = (int *)malloc((size_t)ce * 2 * sizeof(int));
    if (!d->v || !d->vs || !d->f || !d->fs || !d->e) { emesh_free(d); return 0; }
    d->capv = cv; d->capf = cf; d->cape = ce;
    d->nv = s->nv; d->nf = s->nf; d->ne = s->ne;
    memcpy(d->v, s->v, (size_t)s->nv * 3 * sizeof(float));
    memcpy(d->vs, s->vs, (size_t)s->nv);
    memcpy(d->f, s->f, (size_t)s->nf * 4 * sizeof(int));
    memcpy(d->fs, s->fs, (size_t)s->nf);
    memcpy(d->e, s->e, (size_t)s->ne * 2 * sizeof(int));
    return 1;
}

/* Weld a primitive's triangle list by position; merge its emitted quad pairs back into quads. */
int emesh_from_type(EditableMesh *m, int type) {
    int nvf = 0, ni = 0, first = 0, count = 0;
    const float *V = prim_verts(&nvf);
    const uint16_t *I = prim_indices(&ni);
    if (!V || !I) return 0;
    prim_tri_range(type, &first, &count);
    if (count < 3) return 0;
    int *map = (int *)malloc((size_t)(nvf / 6) * sizeof(int));
    if (!map) return 0;
    for (int i = 0; i < nvf / 6; i++) map[i] = -1;
    for (int k = first; k < first + count; k++) {
        int vi = I[k];
        if (map[vi] >= 0) continue;
        const float *c = V + vi * 6;
        int found = -1;
        for (int u = 0; u < m->nv; u++) {
            const float *a = m->v + u * 3;
            if (a[0] == c[0] && a[1] == c[1] && a[2] == c[2]) { found = u; break; }
        }
        if (found < 0) found = push_vert(m, c);
        if (found < 0) { free(map); return 0; }
        map[vi] = found;
    }
    for (int k = first; k < first + count;) {
        int quad = (k + 6 <= first + count && I[k + 3] == I[k] && I[k + 4] == I[k + 2]);
        int r;
        if (quad) {
            r = push_face(m, map[I[k]], map[I[k + 1]], map[I[k + 2]], map[I[k + 5]]);
            k += 6;
        } else {
            r = push_face(m, map[I[k]], map[I[k + 1]], map[I[k + 2]], -1);
            k += 3;
        }
        if (r < 0) { free(map); return 0; }
    }
    free(map);
    emesh_rebuild_edges(m);
    return 1;
}

/* ---------------- selection ---------------- */
void emesh_flush(EditableMesh *m, int mode) {
    if (mode == SEL_FACE) {
        memset(m->vs, 0, (size_t)m->nv);
        for (int f = 0; f < m->nf; f++) {
            if (!m->fs[f]) continue;
            const int *fv = m->f + f * 4;
            int n = face_n(m, f);
            for (int k = 0; k < n; k++) m->vs[fv[k]] = 1;
        }
    } else {
        for (int f = 0; f < m->nf; f++) {
            const int *fv = m->f + f * 4;
            int n = face_n(m, f), all = 1;
            for (int k = 0; k < n; k++) if (!m->vs[fv[k]]) all = 0;
            m->fs[f] = (uint8_t)all;
        }
    }
}

void emesh_set_mode(EditableMesh *m, int new_mode) {
    emesh_flush(m, SEL_VERT);
    if (new_mode == SEL_FACE) emesh_flush(m, SEL_FACE);
}

void emesh_select(EditableMesh *m, int mode, int idx, int extend) {
    if (!extend) {
        memset(m->vs, 0, (size_t)m->nv);
        memset(m->fs, 0, (size_t)m->nf);
    }
    if (idx >= 0) {
        if (mode == SEL_VERT && idx < m->nv) {
            m->vs[idx] = extend ? (uint8_t)!m->vs[idx] : 1;
        } else if (mode == SEL_EDGE && idx < m->ne) {
            int a = m->e[idx * 2], b = m->e[idx * 2 + 1];
            uint8_t nv = (extend && m->vs[a] && m->vs[b]) ? 0 : 1;
            m->vs[a] = m->vs[b] = nv;
        } else if (mode == SEL_FACE && idx < m->nf) {
            m->fs[idx] = extend ? (uint8_t)!m->fs[idx] : 1;
        }
    }
    emesh_flush(m, mode);
}

int emesh_is_selected(const EditableMesh *m, int mode, int idx) {
    if (idx < 0) return 0;
    if (mode == SEL_VERT) return idx < m->nv && m->vs[idx];
    if (mode == SEL_EDGE) return idx < m->ne && m->vs[m->e[idx * 2]] && m->vs[m->e[idx * 2 + 1]];
    return idx < m->nf && m->fs[idx];
}

int emesh_has_selection(const EditableMesh *m) {
    for (int i = 0; i < m->nv; i++) if (m->vs[i]) return 1;
    for (int f = 0; f < m->nf; f++) if (m->fs[f]) return 1;
    return 0;
}

/* ---------------- picking ---------------- */
int emesh_project(const float vp[16], const float w[3], int sw, int sh, float *sx, float *sy) {
    float x  = vp[0] * w[0] + vp[4] * w[1] + vp[8]  * w[2] + vp[12];
    float y  = vp[1] * w[0] + vp[5] * w[1] + vp[9]  * w[2] + vp[13];
    float cw = vp[3] * w[0] + vp[7] * w[1] + vp[11] * w[2] + vp[15];
    if (cw < 0.01f) return 0;
    *sx = (x / cw * 0.5f + 0.5f) * (float)sw;
    *sy = (0.5f - y / cw * 0.5f) * (float)sh;
    return 1;
}

static int ray_tri(vec3 o, vec3 d, vec3 a, vec3 b, vec3 c, float *t) {
    vec3 e1 = v3_sub(b, a), e2 = v3_sub(c, a);
    vec3 p = v3_cross(d, e2);
    float det = v3_dot(e1, p);
    if (fabsf(det) < 1e-9f) return 0;
    float inv = 1.0f / det;
    vec3 s = v3_sub(o, a);
    float u = v3_dot(s, p) * inv;
    if (u < 0.0f || u > 1.0f) return 0;
    vec3 q = v3_cross(s, e1);
    float v = v3_dot(d, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return 0;
    float tt = v3_dot(e2, q) * inv;
    if (tt <= 1e-5f) return 0;
    *t = tt;
    return 1;
}

static int ray_faces(const EditableMesh *m, const float *V, vec3 o, vec3 d, float *tout) {
    int best = -1;
    float bt = 1e30f;
    for (int f = 0; f < m->nf; f++) {
        const int *fv = m->f + f * 4;
        int n = face_n(m, f);
        const float *a = V + fv[0] * 3;
        for (int k = 1; k + 1 < n; k++) {
            const float *b = V + fv[k] * 3, *c = V + fv[k + 1] * 3;
            float t;
            if (ray_tri(o, d, v3(a[0], a[1], a[2]), v3(b[0], b[1], b[2]), v3(c[0], c[1], c[2]), &t) && t < bt) {
                bt = t; best = f;
            }
        }
    }
    if (best >= 0 && tout) *tout = bt;
    return best;
}

int emesh_ray_local(const EditableMesh *m, vec3 o, vec3 d, float *t) {
    if (m->nv <= 0) return 0;
    return ray_faces(m, m->v, o, d, t) >= 0;
}

static float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay;
    float l2 = dx * dx + dy * dy;
    float t = l2 > 1e-8f ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float cx = ax + dx * t - px, cy = ay + dy * t - py;
    return sqrtf(cx * cx + cy * cy);
}

int emesh_pick(const EditableMesh *m, const Xf *xf, const float vp[16], int sw, int sh,
               float sx, float sy, int mode, float radius, vec3 ro, vec3 rd) {
    if (m->nv <= 0) return -1;
    float *wv = (float *)malloc((size_t)m->nv * 5 * sizeof(float));
    if (!wv) return -1;
    float *sc = wv + m->nv * 3;
    for (int i = 0; i < m->nv; i++) {
        xf_apply(xf, m->v + i * 3, wv + i * 3);
        if (!emesh_project(vp, wv + i * 3, sw, sh, sc + i * 2, sc + i * 2 + 1)) sc[i * 2] = -1e9f;
    }
    int best = -1;
    if (mode == SEL_VERT) {
        float bd = radius * radius;
        for (int i = 0; i < m->nv; i++) {
            if (sc[i * 2] < -1e8f) continue;
            float dx = sc[i * 2] - sx, dy = sc[i * 2 + 1] - sy, d2 = dx * dx + dy * dy;
            if (d2 < bd) { bd = d2; best = i; }
        }
    } else if (mode == SEL_EDGE) {
        float bd = radius;
        for (int e = 0; e < m->ne; e++) {
            int a = m->e[e * 2], b = m->e[e * 2 + 1];
            if (sc[a * 2] < -1e8f || sc[b * 2] < -1e8f) continue;
            float d = seg_dist(sx, sy, sc[a * 2], sc[a * 2 + 1], sc[b * 2], sc[b * 2 + 1]);
            if (d < bd) { bd = d; best = e; }
        }
    } else {
        best = ray_faces(m, wv, ro, rd, NULL);
    }
    free(wv);
    return best;
}

/* ---------------- modeling ops ---------------- */
int emesh_extrude(EditableMesh *m) {
    int nv0 = m->nv, nf0 = m->nf, nsel = 0;
    for (int f = 0; f < nf0; f++) nsel += m->fs[f] ? 1 : 0;
    if (!nsel) return 0;
    int *dup = (int *)malloc((size_t)nv0 * sizeof(int));
    int *be = (int *)malloc((size_t)nsel * 8 * sizeof(int));
    if (!dup || !be) { free(dup); free(be); return 0; }
    for (int i = 0; i < nv0; i++) dup[i] = -1;
    int nbe = 0;

    /* boundary edges of the selection (directed as in the face winding) */
    for (int f = 0; f < nf0; f++) {
        if (!m->fs[f]) continue;
        int n = face_n(m, f);
        for (int k = 0; k < n; k++) {
            int a = m->f[f * 4 + k], b = m->f[f * 4 + (k + 1) % n], shared = 0;
            for (int g = 0; g < nf0 && !shared; g++) {
                if (g == f || !m->fs[g]) continue;
                int gn = face_n(m, g);
                for (int j = 0; j < gn; j++)
                    if (m->f[g * 4 + j] == b && m->f[g * 4 + (j + 1) % gn] == a) { shared = 1; break; }
            }
            if (!shared) { be[nbe * 2] = a; be[nbe * 2 + 1] = b; nbe++; }
        }
    }

    /* duplicate every vertex used by the selection */
    for (int f = 0; f < nf0; f++) {
        if (!m->fs[f]) continue;
        int n = face_n(m, f);
        for (int k = 0; k < n; k++) {
            int v = m->f[f * 4 + k];
            if (dup[v] >= 0) continue;
            float c[3];
            memcpy(c, m->v + v * 3, sizeof c);
            dup[v] = push_vert(m, c);
            if (dup[v] < 0) { free(dup); free(be); return 0; }
        }
    }

    /* side walls: (a, b, b', a') keeps outward winding */
    for (int i = 0; i < nbe; i++) {
        int a = be[i * 2], b = be[i * 2 + 1];
        if (push_face(m, a, b, dup[b], dup[a]) < 0) break;
    }

    /* selected faces become the caps on the duplicated vertices */
    for (int f = 0; f < nf0; f++) {
        if (!m->fs[f]) continue;
        int n = face_n(m, f);
        for (int k = 0; k < n; k++) m->f[f * 4 + k] = dup[m->f[f * 4 + k]];
    }

    memset(m->vs, 0, (size_t)m->nv);
    for (int i = 0; i < nv0; i++) if (dup[i] >= 0) m->vs[dup[i]] = 1;
    emesh_rebuild_edges(m);
    free(dup); free(be);
    return 1;
}

int emesh_delete(EditableMesh *m, int mode) {
    int nf0 = m->nf, j = 0, removed = 0;
    for (int f = 0; f < nf0; f++) {
        const int *fv = m->f + f * 4;
        int n = face_n(m, f), kill = 0;
        if (mode == SEL_FACE) {
            kill = m->fs[f];
        } else if (mode == SEL_VERT) {
            for (int k = 0; k < n; k++) if (m->vs[fv[k]]) kill = 1;
        } else {
            for (int k = 0; k < n; k++) if (m->vs[fv[k]] && m->vs[fv[(k + 1) % n]]) kill = 1;
        }
        if (kill) { removed++; continue; }
        if (j != f) { memcpy(m->f + j * 4, fv, 4 * sizeof(int)); m->fs[j] = m->fs[f]; }
        j++;
    }
    m->nf = j;

    int *map = (int *)malloc((size_t)(m->nv > 0 ? m->nv : 1) * sizeof(int));
    if (!map) return removed;
    for (int i = 0; i < m->nv; i++) map[i] = -1;
    for (int f = 0; f < m->nf; f++) {
        int n = face_n(m, f);
        for (int k = 0; k < n; k++) map[m->f[f * 4 + k]] = -2;
    }
    int nn = 0;
    for (int i = 0; i < m->nv; i++) {
        if (map[i] != -2) continue;
        if (nn != i) memcpy(m->v + nn * 3, m->v + i * 3, 3 * sizeof(float));
        map[i] = nn++;
    }
    for (int f = 0; f < m->nf; f++) {
        int n = face_n(m, f);
        for (int k = 0; k < n; k++) m->f[f * 4 + k] = map[m->f[f * 4 + k]];
    }
    m->nv = nn;
    memset(m->vs, 0, (size_t)m->nv);
    memset(m->fs, 0, (size_t)m->nf);
    free(map);
    emesh_rebuild_edges(m);
    return removed;
}

void emesh_sel_normal(const EditableMesh *m, float out[3]) {
    float s[3] = { 0, 0, 0 };
    for (int f = 0; f < m->nf; f++) {
        if (!m->fs[f]) continue;
        const int *fv = m->f + f * 4;
        int n = face_n(m, f);
        const float *a = m->v + fv[0] * 3;
        for (int k = 1; k + 1 < n; k++) {
            const float *b = m->v + fv[k] * 3, *c = m->v + fv[k + 1] * 3;
            float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
            float w[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
            s[0] += u[1] * w[2] - u[2] * w[1];
            s[1] += u[2] * w[0] - u[0] * w[2];
            s[2] += u[0] * w[1] - u[1] * w[0];
        }
    }
    float l = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    if (l < 1e-8f) { out[0] = 0; out[1] = 0; out[2] = 1; return; }
    out[0] = s[0] / l; out[1] = s[1] / l; out[2] = s[2] / l;
}

void emesh_sel_center(const EditableMesh *m, float out[3]) {
    float s[3] = { 0, 0, 0 };
    int n = 0;
    for (int i = 0; i < m->nv; i++) {
        if (!m->vs[i]) continue;
        s[0] += m->v[i * 3]; s[1] += m->v[i * 3 + 1]; s[2] += m->v[i * 3 + 2];
        n++;
    }
    if (n) { s[0] /= n; s[1] /= n; s[2] /= n; }
    out[0] = s[0]; out[1] = s[1]; out[2] = s[2];
}

void emesh_op_move(EditableMesh *m, const EditableMesh *base, const Xf *x, const float dw[3]) {
    if (base->nv != m->nv) return;
    float dl[3];
    xf_inv_dir(x, dw, dl);
    for (int i = 0; i < m->nv; i++) {
        if (!m->vs[i]) continue;
        for (int a = 0; a < 3; a++) m->v[i * 3 + a] = base->v[i * 3 + a] + dl[a];
    }
}

void emesh_op_scale(EditableMesh *m, const EditableMesh *base, const Xf *x,
                    const float pv[3], const float f[3], float step) {
    if (base->nv != m->nv) return;
    for (int i = 0; i < m->nv; i++) {
        if (!m->vs[i]) continue;
        float w[3];
        xf_apply(x, base->v + i * 3, w);
        for (int a = 0; a < 3; a++) {
            w[a] = pv[a] + (w[a] - pv[a]) * f[a];
            if (step > 0.0f && f[a] != 1.0f) w[a] = floorf(w[a] / step + 0.5f) * step;
        }
        xf_inv(x, w, m->v + i * 3);
    }
}

/* ---------------- mirror ---------------- */
/* p[axis] = c - p[axis] for every vertex, then reverse every face's winding. */
int emesh_flip(EditableMesh *m, int axis, float c) {
    if (axis < 0 || axis > 2 || m->nv <= 0) return 0;
    for (int i = 0; i < m->nv; i++) {
        float *p = m->v + i * 3;
        p[axis] = c - p[axis];
    }
    for (int f = 0; f < m->nf; f++) {
        int *fv = m->f + f * 4;
        int t;
        if (fv[3] < 0) {
            t = fv[0]; fv[0] = fv[2]; fv[2] = t;
        } else {
            t = fv[0]; fv[0] = fv[3]; fv[3] = t;
            t = fv[1]; fv[1] = fv[2]; fv[2] = t;
        }
    }
    return 1;
}

int emesh_mirror(EditableMesh *m, int axis) {
    return emesh_flip(m, axis, axis == 2 ? 1.0f : 0.0f);
}

/* ---------------- loop cut ---------------- */
typedef struct {
    EditableMesh *m;
    int nf0;
    int *rf, *eu, *ew, *ou, *ow; /* ring quads: face, entry edge u->w, parallel opposite edge ou->ow */
    int nr;
    uint8_t *inring;
    int *sa, *sb, *sv;           /* split edges (a,b) -> new vertex */
    int ns;
    float t;
} LoopCut;

static float dist3(const float *a, const float *b) {
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return sqrtf(x * x + y * y + z * z);
}

static int lc_find_face(const EditableMesh *m, int nf0, int a, int b, int skip) {
    for (int f = 0; f < nf0; f++) {
        if (f == skip) continue;
        const int *fv = m->f + f * 4;
        int n = face_n(m, f);
        for (int k = 0; k < n; k++) {
            int p = fv[k], q = fv[(k + 1) % n];
            if ((p == a && q == b) || (p == b && q == a)) return f;
        }
    }
    return -1;
}

/* quad fv, edge u->w: returns 1 if w follows u, 2 if w precedes u, 0 if not an edge.
   (u2,w2) is the parallel edge on the far side (u2 adjacent to u, w2 adjacent to w). */
static int lc_opposite(const int *fv, int u, int w, int *u2, int *w2) {
    for (int k = 0; k < 4; k++) {
        if (fv[k] != u) continue;
        if (fv[(k + 1) & 3] == w) { *u2 = fv[(k + 3) & 3]; *w2 = fv[(k + 2) & 3]; return 1; }
        if (fv[(k + 3) & 3] == w) { *u2 = fv[(k + 1) & 3]; *w2 = fv[(k + 2) & 3]; return 2; }
    }
    return 0;
}

static int lc_lookup(const LoopCut *c, int u, int w) {
    for (int i = 0; i < c->ns; i++)
        if ((c->sa[i] == u && c->sb[i] == w) || (c->sa[i] == w && c->sb[i] == u)) return c->sv[i];
    return -1;
}

static int lc_split(LoopCut *c, int u, int w) {
    int v = lc_lookup(c, u, w);
    if (v >= 0) return v;
    float p[3];
    for (int a = 0; a < 3; a++) {
        float pu = c->m->v[u * 3 + a], pw = c->m->v[w * 3 + a];
        p[a] = pu + (pw - pu) * c->t;
    }
    v = push_vert(c->m, p);
    if (v < 0) return -1;
    c->sa[c->ns] = u; c->sb[c->ns] = w; c->sv[c->ns] = v;
    c->ns++;
    return v;
}

/* Walk the quad ring starting in face f across edge u->w until it closes or hits a boundary / triangle. */
static void lc_walk(LoopCut *c, int f, int u, int w) {
    while (f >= 0 && !c->inring[f]) {
        const int *fv = c->m->f + f * 4;
        int u2, w2;
        if (fv[3] < 0 || !lc_opposite(fv, u, w, &u2, &w2)) break;
        if (lc_split(c, u, w) < 0 || lc_split(c, u2, w2) < 0) break;
        c->inring[f] = 1;
        c->rf[c->nr] = f; c->eu[c->nr] = u; c->ew[c->nr] = w;
        c->ou[c->nr] = u2; c->ow[c->nr] = w2;
        c->nr++;
        f = lc_find_face(c->m, c->nf0, u2, w2, f);
        u = u2; w = w2;
    }
}

int emesh_loop_cut(EditableMesh *m, int sel_mode, float slide) {
    const int nf0 = m->nf;
    if (nf0 <= 0) return 0;
    if (slide < -0.49f) slide = -0.49f;
    if (slide > 0.49f) slide = 0.49f;

    LoopCut c;
    memset(&c, 0, sizeof c);
    c.m = m; c.nf0 = nf0; c.t = 0.5f + slide;
    const size_t cap2 = (size_t)(2 * nf0 + 4);
    int *blk = (int *)malloc(((size_t)nf0 * 5 + cap2 * 3) * sizeof(int));
    c.inring = (uint8_t *)calloc((size_t)nf0, 1);
    if (!blk || !c.inring) { free(blk); free(c.inring); return 0; }
    c.rf = blk; c.eu = c.rf + nf0; c.ew = c.eu + nf0; c.ou = c.ew + nf0; c.ow = c.ou + nf0;
    c.sa = c.ow + nf0; c.sb = c.sa + cap2; c.sv = c.sb + cap2;

    if (sel_mode == SEL_FACE) {
        for (int f = 0; f < nf0; f++) {
            if (!m->fs[f] || m->f[f * 4 + 3] < 0 || c.inring[f]) continue;
            const int *fv = m->f + f * 4;
            float l0 = dist3(m->v + fv[0] * 3, m->v + fv[1] * 3);
            float l1 = dist3(m->v + fv[1] * 3, m->v + fv[2] * 3);
            int u = l0 >= l1 ? fv[0] : fv[1], w = l0 >= l1 ? fv[1] : fv[2];
            int g = lc_find_face(m, nf0, u, w, f);
            lc_walk(&c, f, u, w);
            lc_walk(&c, g, u, w);
        }
    } else {
        const int ne = m->ne;
        for (int e = 0; e < ne; e++) {
            int a = m->e[e * 2], b = m->e[e * 2 + 1];
            if (!m->vs[a] || !m->vs[b]) continue;
            int f = lc_find_face(m, nf0, a, b, -1);
            if (f < 0) continue;
            int g = lc_find_face(m, nf0, a, b, f);
            lc_walk(&c, f, a, b);
            lc_walk(&c, g, a, b);
        }
    }

    if (c.nr == 0) { free(blk); free(c.inring); return 0; }

    /* split every ring quad into two quads (winding preserved) */
    for (int i = 0; i < c.nr; i++) {
        int f = c.rf[i];
        int u = c.eu[i], w = c.ew[i], u2 = c.ou[i], w2 = c.ow[i];
        int si = lc_lookup(&c, u, w), so = lc_lookup(&c, u2, w2);
        int fwd = lc_opposite(m->f + f * 4, u, w, &u2, &w2);
        int a0, a1, a2, a3, b0, b1, b2, b3;
        if (fwd == 1) { a0 = u; a1 = si; a2 = so; a3 = u2; b0 = si; b1 = w; b2 = w2; b3 = so; }
        else          { a0 = w; a1 = si; a2 = so; a3 = w2; b0 = si; b1 = u; b2 = u2; b3 = so; }
        if (push_face(m, b0, b1, b2, b3) < 0) break;
        int *fv = m->f + f * 4;
        fv[0] = a0; fv[1] = a1; fv[2] = a2; fv[3] = a3;
    }

    /* triangles touching a split edge become quads (no T-junction cracks) */
    for (int s = 0; s < c.ns; s++) {
        for (int f = 0; f < nf0; f++) {
            if (c.inring[f]) continue;
            int *fv = m->f + f * 4;
            if (fv[3] >= 0) continue;
            for (int k = 0; k < 3; k++) {
                int p = fv[k], q = fv[(k + 1) % 3], r = fv[(k + 2) % 3];
                if ((p == c.sa[s] && q == c.sb[s]) || (p == c.sb[s] && q == c.sa[s])) {
                    fv[0] = p; fv[1] = c.sv[s]; fv[2] = q; fv[3] = r;
                    break;
                }
            }
        }
    }

    /* the new loop becomes the selection */
    memset(m->vs, 0, (size_t)m->nv);
    memset(m->fs, 0, (size_t)m->nf);
    for (int s = 0; s < c.ns; s++) m->vs[c.sv[s]] = 1;
    emesh_flush(m, SEL_VERT);
    emesh_rebuild_edges(m);

    int cut = c.nr;
    free(blk);
    free(c.inring);
    return cut;
}
