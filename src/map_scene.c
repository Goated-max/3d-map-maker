#include "map_scene.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BLOCKS 8192
#define PI_F 3.14159265f
#define PSEG 12
#define NSTEP 4

typedef struct { float *d; int n, cap; } FArr;
typedef struct { uint16_t *d; int n, cap; } IArr;

static int farr_push(FArr *a, const float *s, int c) {
    if (a->n + c > a->cap) {
        int nc = a->cap ? a->cap : 256;
        while (nc < a->n + c) nc *= 2;
        float *p = (float *)realloc(a->d, (size_t)nc * sizeof(float));
        if (!p) return 0;
        a->d = p; a->cap = nc;
    }
    memcpy(a->d + a->n, s, (size_t)c * sizeof(float));
    a->n += c;
    return 1;
}

static int iarr_push(IArr *a, const uint16_t *s, int c) {
    if (a->n + c > a->cap) {
        int nc = a->cap ? a->cap : 256;
        while (nc < a->n + c) nc *= 2;
        uint16_t *p = (uint16_t *)realloc(a->d, (size_t)nc * sizeof(uint16_t));
        if (!p) return 0;
        a->d = p; a->cap = nc;
    }
    memcpy(a->d + a->n, s, (size_t)c * sizeof(uint16_t));
    a->n += c;
    return 1;
}

/* ---------------- scene ---------------- */
static const char *kNames[BLK_COUNT] = { "Cube", "Floor", "Wall", "Ramp", "Stairs", "Pillar" };
static const float kDefScale[BLK_COUNT][3] = {
    {1, 1, 1}, {4, 4, 0.25f}, {4, 0.25f, 3}, {2, 2, 1}, {2, 2, 1}, {0.5f, 0.5f, 3}
};
static const float kDefColor[BLK_COUNT][3] = {
    {0.62f, 0.65f, 0.72f}, {0.45f, 0.58f, 0.46f}, {0.74f, 0.68f, 0.58f},
    {0.62f, 0.52f, 0.72f}, {0.72f, 0.60f, 0.48f}, {0.80f, 0.80f, 0.82f}
};

const char *block_type_name(int t) { return (t >= 0 && t < BLK_COUNT) ? kNames[t] : "?"; }

void scene_init(MapScene *s) { memset(s, 0, sizeof *s); }
void scene_free(MapScene *s) {
    for (int i = 0; i < s->nm; i++) emesh_free(&s->m[i]);
    free(s->m);
    free(s->d);
    memset(s, 0, sizeof *s);
}

static int mesh_slot(MapScene *s) {
    for (int i = 0; i < s->nm; i++) if (!s->m[i].v) return i;
    if (s->nm >= s->capm) {
        int nc = s->capm ? s->capm * 2 : 8;
        EditableMesh *p = (EditableMesh *)realloc(s->m, (size_t)nc * sizeof(EditableMesh));
        if (!p) return -1;
        s->m = p; s->capm = nc;
    }
    emesh_init(&s->m[s->nm]);
    return s->nm++;
}

int scene_make_editable(MapScene *s, int idx) {
    if (idx < 0 || idx >= s->n) return -1;
    MapBlock *b = &s->d[idx];
    if (b->mesh >= 0) return b->mesh;
    int mi = mesh_slot(s);
    if (mi < 0) return -1;
    if (!emesh_from_type(&s->m[mi], b->type)) { emesh_free(&s->m[mi]); return -1; }
    b->mesh = mi;
    return mi;
}

void block_xf(const MapBlock *b, Xf *x) {
    block_rot(b, x->R);
    for (int i = 0; i < 3; i++) {
        x->s[i] = fmaxf(b->scale[i], 0.01f);
        x->t[i] = b->pos[i];
    }
}

static int scene_grow(MapScene *s) {
    if (s->n < s->cap) return 1;
    if (s->n >= MAX_BLOCKS) return 0;
    int nc = s->cap ? s->cap * 2 : 64;
    MapBlock *p = (MapBlock *)realloc(s->d, (size_t)nc * sizeof(MapBlock));
    if (!p) return 0;
    s->d = p; s->cap = nc;
    return 1;
}

int scene_add(MapScene *s, int type, float x, float y, float z) {
    if (type < 0 || type >= BLK_COUNT || !scene_grow(s)) return -1;
    MapBlock *b = &s->d[s->n];
    memset(b, 0, sizeof *b);
    b->type = type;
    b->mesh = -1;
    b->visible = 1;
    snprintf(b->name, sizeof b->name, "%s_%d", kNames[type], s->n);
    b->pos[0] = x; b->pos[1] = y; b->pos[2] = z;
    memcpy(b->scale, kDefScale[type], sizeof b->scale);
    memcpy(b->color, kDefColor[type], sizeof b->color);
    return s->n++;
}

int scene_duplicate(MapScene *s, int idx) {
    if (idx < 0 || idx >= s->n || !scene_grow(s)) return -1;
    MapBlock nb = s->d[idx];
    nb.selected = 0;
    if (nb.mesh >= 0) {
        int mi = mesh_slot(s);
        if (mi < 0) return -1;
        if (!emesh_copy(&s->m[mi], &s->m[nb.mesh])) return -1;
        nb.mesh = mi;
    }
    s->d[s->n] = nb;
    return s->n++;
}

void scene_remove(MapScene *s, int idx) {
    if (idx < 0 || idx >= s->n) return;
    int mi = s->d[idx].mesh;
    if (mi >= 0 && mi < s->nm) {
        int shared = 0; /* linked instances keep the mesh alive */
        for (int i = 0; i < s->n; i++)
            if (i != idx && s->d[i].mesh == mi) { shared = 1; break; }
        if (!shared) emesh_free(&s->m[mi]);
    }
    memmove(&s->d[idx], &s->d[idx + 1], (size_t)(s->n - idx - 1) * sizeof(MapBlock));
    s->n--;
}

int scene_array(MapScene *s, int idx, int cx, int cy, int cz, float ox, float oy, float oz) {
    if (idx < 0 || idx >= s->n) return -1;
    if (cx < 1) cx = 1;
    if (cy < 1) cy = 1;
    if (cz < 1) cz = 1;
    if (cx > MAX_BLOCKS || cy > MAX_BLOCKS || cz > MAX_BLOCKS) return -1;
    long long total = (long long)cx * cy * cz;
    if (total - 1 > (long long)(MAX_BLOCKS - s->n)) return -1;
    const MapBlock src = s->d[idx];
    int added = 0;
    for (int iz = 0; iz < cz; iz++)
        for (int iy = 0; iy < cy; iy++)
            for (int ix = 0; ix < cx; ix++) {
                if (!ix && !iy && !iz) continue;
                if (!scene_grow(s)) return added > 0 ? added : -1;
                MapBlock *b = &s->d[s->n];
                *b = src;
                b->selected = 0;
                b->pos[0] += (float)ix * ox;
                b->pos[1] += (float)iy * oy;
                b->pos[2] += (float)iz * oz;
                snprintf(b->name, sizeof b->name, "%.17s.%u", src.name, (unsigned)(added + 1) & 0x3FFFu);
                s->n++;
                added++;
            }
    return added;
}

/* Adds a block that owns *src (moved into a mesh slot, *src is cleared). Identity transform, local-space mesh. */
int scene_add_mesh(MapScene *s, EditableMesh *src, const char *name, const float col[3], const float pos[3]) {
    if (!src || !src->v || !scene_grow(s)) return -1;
    int mi = mesh_slot(s);
    if (mi < 0) return -1;
    s->m[mi] = *src;
    memset(src, 0, sizeof *src);
    MapBlock *b = &s->d[s->n];
    memset(b, 0, sizeof *b);
    b->type = BLK_CUBE;
    b->mesh = mi;
    b->visible = 1;
    b->scale[0] = b->scale[1] = b->scale[2] = 1.0f;
    memcpy(b->color, col, 3 * sizeof(float));
    memcpy(b->pos, pos, 3 * sizeof(float));
    snprintf(b->name, sizeof b->name, "%s", name && name[0] ? name : "Mesh");
    return s->n++;
}

static void rot_to_euler(const float R[9], float r[3]) {
    float sb = -R[6];
    if (sb > 1.0f) sb = 1.0f;
    if (sb < -1.0f) sb = -1.0f;
    r[1] = asinf(sb);
    if (fabsf(cosf(r[1])) > 1e-4f) {
        r[0] = atan2f(R[7], R[8]);
        r[2] = atan2f(R[3], R[0]);
    } else {
        r[0] = atan2f(-R[5], R[4]);
        r[2] = 0.0f;
    }
}

/* Mirrors one block across a world plane: X/Y = plane through the world origin, Z = the piece's own mid-height.
   World' = M*(R*S*v + t). Written as R'*S*(F*v + c*e_k) + t'' with R' = M*R*F_k, so only the mesh is flipped locally
   and position/rotation absorb the rest. A mesh shared with other blocks is un-linked first. */
static int mirror_block(MapScene *s, int i, int axis) {
    if (scene_make_editable(s, i) < 0) return 0;
    MapBlock *b = &s->d[i];
    int mi = b->mesh;
    for (int j = 0; j < s->n; j++) {
        if (j == i || s->d[j].mesh != mi) continue;
        int ni = mesh_slot(s);
        if (ni < 0) return 0;
        if (!emesh_copy(&s->m[ni], &s->m[mi])) { emesh_free(&s->m[ni]); return 0; }
        b->mesh = mi = ni;
        break;
    }
    EditableMesh *m = &s->m[mi];
    if (m->nv <= 0) return 0;

    float R[9], Rn[9], sc[3], t[3], tn[3];
    block_rot(b, R);
    for (int a = 0; a < 3; a++) { sc[a] = fmaxf(b->scale[a], 0.01f); t[a] = b->pos[a]; }

    int k = 0;
    for (int c = 1; c < 3; c++) if (fabsf(R[axis * 3 + c]) > fabsf(R[axis * 3 + k]) + 1e-6f) k = c;

    float lo = 1e30f, hi = -1e30f, zlo = 1e30f, zhi = -1e30f;
    Xf x;
    block_xf(b, &x);
    for (int v = 0; v < m->nv; v++) {
        float p = m->v[v * 3 + k], w[3];
        if (p < lo) lo = p;
        if (p > hi) hi = p;
        xf_apply(&x, m->v + v * 3, w);
        if (w[2] < zlo) zlo = w[2];
        if (w[2] > zhi) zhi = w[2];
    }
    const float c = lo + hi;
    const float plane = axis == 2 ? 0.5f * (zlo + zhi) : 0.0f;

    for (int r = 0; r < 3; r++)
        for (int q = 0; q < 3; q++)
            Rn[r * 3 + q] = R[r * 3 + q] * (r == axis ? -1.0f : 1.0f) * (q == k ? -1.0f : 1.0f);
    for (int a = 0; a < 3; a++) tn[a] = t[a];
    tn[axis] = 2.0f * plane - t[axis];
    for (int r = 0; r < 3; r++) tn[r] -= c * sc[k] * Rn[r * 3 + k];

    emesh_flip(m, k, c);
    rot_to_euler(Rn, b->rot);
    for (int a = 0; a < 3; a++) b->pos[a] = tn[a];
    return 1;
}

int scene_mirror_selected(MapScene *s, int axis) {
    if (axis < 0 || axis > 2) return -1;
    int n = 0, want = 0;
    for (int i = 0; i < s->n; i++) {
        if (!s->d[i].selected) continue;
        want++;
        if (mirror_block(s, i, axis)) n++;
    }
    return want ? n : 0;
}

void scene_block_extent(const MapScene *s, int idx, float ext[3]) {
    ext[0] = ext[1] = ext[2] = 0.0f;
    if (idx < 0 || idx >= s->n) return;
    const MapBlock *b = &s->d[idx];
    const EditableMesh *em = (b->mesh >= 0 && b->mesh < s->nm && s->m[b->mesh].v) ? &s->m[b->mesh] : NULL;
    float m[16], mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    block_matrix(b, m, NULL);
    int n = em ? em->nv : 8;
    for (int k = 0; k < n; k++) {
        float l[3];
        if (em) { l[0] = em->v[k * 3]; l[1] = em->v[k * 3 + 1]; l[2] = em->v[k * 3 + 2]; }
        else { l[0] = (k & 1) ? 0.5f : -0.5f; l[1] = (k & 2) ? 0.5f : -0.5f; l[2] = (k & 4) ? 1.0f : 0.0f; }
        for (int a = 0; a < 3; a++) {
            float w = m[a] * l[0] + m[4 + a] * l[1] + m[8 + a] * l[2] + m[12 + a];
            if (w < mn[a]) mn[a] = w;
            if (w > mx[a]) mx[a] = w;
        }
    }
    for (int a = 0; a < 3; a++) ext[a] = mx[a] - mn[a];
}

void scene_select_only(MapScene *s, int idx) {
    for (int i = 0; i < s->n; i++) s->d[i].selected = (i == idx);
}

int scene_selected(const MapScene *s) {
    for (int i = 0; i < s->n; i++) if (s->d[i].selected) return i;
    return -1;
}

/* ---------------- transforms ---------------- */
void block_rot(const MapBlock *b, float R[9]) {
    float ca = cosf(b->rot[0]), sa = sinf(b->rot[0]);
    float cb = cosf(b->rot[1]), sb = sinf(b->rot[1]);
    float cc = cosf(b->rot[2]), sc = sinf(b->rot[2]);
    R[0] = cc * cb; R[1] = cc * sb * sa - sc * ca; R[2] = cc * sb * ca + sc * sa;
    R[3] = sc * cb; R[4] = sc * sb * sa + cc * ca; R[5] = sc * sb * ca - cc * sa;
    R[6] = -sb;     R[7] = cb * sa;                R[8] = cb * ca;
}

void block_matrix(const MapBlock *b, float m[16], float n[9]) {
    float R[9], s[3];
    block_rot(b, R);
    for (int i = 0; i < 3; i++) s[i] = fmaxf(b->scale[i], 0.01f);
    for (int c = 0; c < 3; c++) {
        for (int r = 0; r < 3; r++) {
            float rc = R[r * 3 + c];
            if (m) m[c * 4 + r] = rc * s[c];
            if (n) n[c * 3 + r] = rc / s[c];
        }
        if (m) m[c * 4 + 3] = 0.0f;
    }
    if (m) { m[12] = b->pos[0]; m[13] = b->pos[1]; m[14] = b->pos[2]; m[15] = 1.0f; }
}

void block_snap_min(MapBlock *b, float step, int mask) {
    if (step <= 0.0f) return;
    float m[16], mn[3] = { 1e30f, 1e30f, 1e30f };
    block_matrix(b, m, NULL);
    for (int k = 0; k < 8; k++) {
        float lx = (k & 1) ? 0.5f : -0.5f, ly = (k & 2) ? 0.5f : -0.5f, lz = (k & 4) ? 1.0f : 0.0f;
        for (int a = 0; a < 3; a++) {
            float w = m[a] * lx + m[4 + a] * ly + m[8 + a] * lz + m[12 + a];
            if (w < mn[a]) mn[a] = w;
        }
    }
    for (int a = 0; a < 3; a++)
        if (mask & (1 << a)) b->pos[a] += floorf(mn[a] / step + 0.5f) * step - mn[a];
}

/* ---------------- primitive meshes ---------------- */
enum { K_BOX, K_RAMP, K_STAIRS, K_PILLAR, K_COUNT };
static const int kKind[BLK_COUNT] = { K_BOX, K_BOX, K_BOX, K_RAMP, K_STAIRS, K_PILLAR };

static struct {
    FArr v, l;
    IArr i;
    int tf[K_COUNT], tc[K_COUNT], lf[K_COUNT], lc[K_COUNT];
    int built;
} P;

static void normal3(const float *a, const float *b, const float *c, float *n) {
    float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
    float w[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
    n[0] = u[1] * w[2] - u[2] * w[1];
    n[1] = u[2] * w[0] - u[0] * w[2];
    n[2] = u[0] * w[1] - u[1] * w[0];
    float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (l > 1e-12f) { n[0] /= l; n[1] /= l; n[2] /= l; }
}

static void emit_v(const float *p, const float *n) {
    float a[6] = { p[0], p[1], p[2], n[0], n[1], n[2] };
    farr_push(&P.v, a, 6);
}

static void tri(const float *a, const float *b, const float *c) {
    float n[3];
    normal3(a, b, c, n);
    uint16_t base = (uint16_t)(P.v.n / 6);
    emit_v(a, n); emit_v(b, n); emit_v(c, n);
    uint16_t idx[3] = { base, (uint16_t)(base + 1), (uint16_t)(base + 2) };
    iarr_push(&P.i, idx, 3);
}

static void quad(const float *a, const float *b, const float *c, const float *d) {
    float n[3];
    normal3(a, b, c, n);
    uint16_t base = (uint16_t)(P.v.n / 6);
    emit_v(a, n); emit_v(b, n); emit_v(c, n); emit_v(d, n);
    uint16_t idx[6] = { base, (uint16_t)(base + 1), (uint16_t)(base + 2),
                        base, (uint16_t)(base + 2), (uint16_t)(base + 3) };
    iarr_push(&P.i, idx, 6);
}

static void seg(const float *a, const float *b) {
    farr_push(&P.l, a, 3);
    farr_push(&P.l, b, 3);
}

static void begin_kind(int k) { P.tf[k] = P.i.n; P.lf[k] = P.l.n / 3; }
static void end_kind(int k)   { P.tc[k] = P.i.n - P.tf[k]; P.lc[k] = P.l.n / 3 - P.lf[k]; }

static void gen_box(void) {
    static const float c[8][3] = { /* bit0:x+ bit1:y+ bit2:z+ */
        {-.5f,-.5f,0}, {.5f,-.5f,0}, {-.5f,.5f,0}, {.5f,.5f,0},
        {-.5f,-.5f,1}, {.5f,-.5f,1}, {-.5f,.5f,1}, {.5f,.5f,1} };
    quad(c[1], c[3], c[7], c[5]); /* +X */
    quad(c[2], c[0], c[4], c[6]); /* -X */
    quad(c[3], c[2], c[6], c[7]); /* +Y */
    quad(c[0], c[1], c[5], c[4]); /* -Y */
    quad(c[4], c[5], c[7], c[6]); /* +Z */
    quad(c[2], c[3], c[1], c[0]); /* -Z */
    seg(c[0], c[1]); seg(c[1], c[3]); seg(c[3], c[2]); seg(c[2], c[0]);
    seg(c[4], c[5]); seg(c[5], c[7]); seg(c[7], c[6]); seg(c[6], c[4]);
    seg(c[0], c[4]); seg(c[1], c[5]); seg(c[2], c[6]); seg(c[3], c[7]);
}

static void gen_ramp(void) { /* low edge at x=-0.5, high edge at x=+0.5 */
    static const float A[3] = {-.5f,-.5f,0}, B[3] = {.5f,-.5f,0}, C[3] = {.5f,.5f,0};
    static const float D[3] = {-.5f,.5f,0},  E[3] = {.5f,-.5f,1}, F[3] = {.5f,.5f,1};
    quad(D, C, B, A);
    quad(B, C, F, E);
    tri(A, B, E);
    tri(C, D, F);
    quad(A, E, F, D);
    seg(A, B); seg(B, C); seg(C, D); seg(D, A);
    seg(B, E); seg(C, F); seg(E, F); seg(A, E); seg(D, F);
}

static void gen_stairs(void) { /* NSTEP steps rising toward +X */
    const float h = 1.0f / NSTEP;
    for (int k = 0; k < NSTEP; k++) {
        float x0 = -0.5f + k * h, x1 = x0 + h, za = k * h, zb = (k + 1) * h;
        float t0[3] = {x0,-.5f,zb}, t1[3] = {x1,-.5f,zb}, t2[3] = {x1,.5f,zb}, t3[3] = {x0,.5f,zb};
        float r0[3] = {x0,.5f,za},  r1[3] = {x0,-.5f,za}, r2[3] = {x0,-.5f,zb}, r3[3] = {x0,.5f,zb};
        float p0[3] = {x1,.5f,0},   p1[3] = {x0,.5f,0},   p2[3] = {x0,.5f,zb},  p3[3] = {x1,.5f,zb};
        float q0[3] = {x0,-.5f,0},  q1[3] = {x1,-.5f,0},  q2[3] = {x1,-.5f,zb}, q3[3] = {x0,-.5f,zb};
        quad(t0, t1, t2, t3); /* tread */
        quad(r0, r1, r2, r3); /* riser */
        quad(p0, p1, p2, p3); /* +Y side */
        quad(q0, q1, q2, q3); /* -Y side */
    }
    {
        float b0[3] = {.5f,-.5f,0}, b1[3] = {.5f,.5f,0}, b2[3] = {.5f,.5f,1}, b3[3] = {.5f,-.5f,1};
        float d0[3] = {-.5f,.5f,0}, d1[3] = {.5f,.5f,0},  d2[3] = {.5f,-.5f,0}, d3[3] = {-.5f,-.5f,0};
        quad(b0, b1, b2, b3); /* back +X */
        quad(d0, d1, d2, d3); /* bottom */
    }
    float px[16], pz[16];
    int np = 0;
    px[np] = -0.5f; pz[np++] = 0.0f;
    px[np] =  0.5f; pz[np++] = 0.0f;
    px[np] =  0.5f; pz[np++] = 1.0f;
    for (int k = NSTEP - 1; k >= 1; k--) {
        float x0 = -0.5f + k * h;
        px[np] = x0; pz[np++] = (k + 1) * h;
        px[np] = x0; pz[np++] = k * h;
    }
    px[np] = -0.5f; pz[np++] = h;
    for (int i = 0; i < np; i++) {
        int j = (i + 1) % np;
        float a0[3] = {px[i],-.5f,pz[i]}, b0[3] = {px[j],-.5f,pz[j]};
        float a1[3] = {px[i], .5f,pz[i]}, b1[3] = {px[j], .5f,pz[j]};
        seg(a0, b0); seg(a1, b1); seg(a0, a1);
    }
}

static void gen_pillar(void) {
    float cx[PSEG + 1], cy[PSEG + 1];
    for (int i = 0; i <= PSEG; i++) {
        float a = 2.0f * PI_F * (float)i / (float)PSEG;
        cx[i] = 0.5f * cosf(a); cy[i] = 0.5f * sinf(a);
    }
    const float tc[3] = {0, 0, 1}, bc[3] = {0, 0, 0};
    for (int i = 0; i < PSEG; i++) {
        int j = i + 1;
        float a[3] = {cx[i], cy[i], 0}, b[3] = {cx[j], cy[j], 0};
        float c[3] = {cx[j], cy[j], 1}, d[3] = {cx[i], cy[i], 1};
        quad(a, b, c, d);
        tri(tc, d, c);
        tri(bc, b, a);
        seg(a, b); seg(d, c);
        if ((i & 1) == 0) seg(a, d);
    }
}

int prim_build(void) {
    if (P.built) return 1;
    begin_kind(K_BOX);     gen_box();     end_kind(K_BOX);
    begin_kind(K_RAMP);    gen_ramp();    end_kind(K_RAMP);
    begin_kind(K_STAIRS);  gen_stairs();  end_kind(K_STAIRS);
    begin_kind(K_PILLAR);  gen_pillar();  end_kind(K_PILLAR);
    P.built = (P.v.d && P.i.d && P.l.d) ? 1 : 0;
    return P.built;
}

void prim_free(void) {
    free(P.v.d); free(P.i.d); free(P.l.d);
    memset(&P, 0, sizeof P);
}

const float    *prim_verts(int *n)   { if (n) *n = P.v.n; return P.v.d; }
const uint16_t *prim_indices(int *n) { if (n) *n = P.i.n; return P.i.d; }
const float    *prim_lines(int *n)   { if (n) *n = P.l.n; return P.l.d; }

void prim_tri_range(int type, int *first, int *count) {
    if (type < 0 || type >= BLK_COUNT) { *first = 0; *count = 0; return; }
    int k = kKind[type];
    *first = P.tf[k]; *count = P.tc[k];
}

void prim_line_range(int type, int *first, int *count) {
    if (type < 0 || type >= BLK_COUNT) { *first = 0; *count = 0; return; }
    int k = kKind[type];
    *first = P.lf[k]; *count = P.lc[k];
}

/* ---------------- OBJ export (Y-up: x, z, -y) ---------------- */
int scene_export_obj(const MapScene *s, const char *path) {
    int nvf = 0, ni = 0;
    const float *V = prim_verts(&nvf);
    const uint16_t *I = prim_indices(&ni);
    if (!V || !I) return -1;
    int nv = nvf / 6;
    int *map = (int *)malloc((size_t)nv * sizeof(int));
    int *uniq = (int *)malloc((size_t)nv * sizeof(int));
    FILE *f = fopen(path, "w");
    if (!map || !uniq || !f) {
        free(map); free(uniq);
        if (f) fclose(f);
        return -1;
    }
    fprintf(f, "# Mesh map export\n# %d blocks, Y-up\n", s->n);
    int base = 1;
    for (int bi = 0; bi < s->n; bi++) {
        const MapBlock *b = &s->d[bi];
        float m[16];
        block_matrix(b, m, NULL);
        int first, count, nu = 0;
        prim_tri_range(b->type, &first, &count);
        for (int k = 0; k < nv; k++) map[k] = -1;
        for (int k = first; k < first + count; k++) {
            int vi = I[k];
            if (map[vi] >= 0) continue;
            int found = -1;
            const float *c = V + vi * 6;
            for (int u = 0; u < nu; u++) {
                const float *a = V + uniq[u] * 6;
                if (a[0] == c[0] && a[1] == c[1] && a[2] == c[2]) { found = u; break; }
            }
            if (found < 0) { found = nu; uniq[nu++] = vi; }
            map[vi] = found;
        }
        fprintf(f, "o %s_%d\n", block_type_name(b->type), bi);
        for (int u = 0; u < nu; u++) {
            const float *p = V + uniq[u] * 6;
            float wx = m[0] * p[0] + m[4] * p[1] + m[8]  * p[2] + m[12];
            float wy = m[1] * p[0] + m[5] * p[1] + m[9]  * p[2] + m[13];
            float wz = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14];
            fprintf(f, "v %.5f %.5f %.5f\n", wx, wz, -wy);
        }
        for (int k = first; k < first + count; k += 3)
            fprintf(f, "f %d %d %d\n", base + map[I[k]], base + map[I[k + 1]], base + map[I[k + 2]]);
        base += nu;
    }
    fclose(f);
    free(map); free(uniq);
    return s->n;
}
