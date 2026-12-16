#include "select.h"
#include <math.h>
#include <stddef.h>

void sel_ray(const OrbitCam *c, float sx, float sy, int w, int h, vec3 *o, vec3 *d) {
    vec3 pos = cam_position(c);
    vec3 f = v3_norm(v3_sub(c->target, pos));
    vec3 r = v3_norm(v3_cross(f, v3(0.0f, 0.0f, 1.0f)));
    vec3 u = v3_cross(r, f);
    float th = tanf(c->fov * 0.5f);
    float asp = (float)w / (float)(h > 0 ? h : 1);
    float nx = (2.0f * sx / (float)(w > 0 ? w : 1) - 1.0f) * th * asp;
    float ny = (1.0f - 2.0f * sy / (float)(h > 0 ? h : 1)) * th;
    *o = pos;
    *d = v3_norm(v3_add(f, v3_add(v3_scale(r, nx), v3_scale(u, ny))));
}

int sel_ray_plane(vec3 o, vec3 d, vec3 p0, vec3 n, vec3 *hit) {
    float den = v3_dot(d, n);
    if (fabsf(den) < 1e-6f) return 0;
    float t = v3_dot(v3_sub(p0, o), n) / den;
    if (t < 0.0f) return 0;
    *hit = v3_add(o, v3_scale(d, t));
    return 1;
}

/* world -> block local (R^T, then 1/scale) */
static vec3 to_local(const MapBlock *b, const float R[9], vec3 v, int is_point) {
    if (is_point) v = v3_sub(v, v3(b->pos[0], b->pos[1], b->pos[2]));
    float x = R[0] * v.x + R[3] * v.y + R[6] * v.z;
    float y = R[1] * v.x + R[4] * v.y + R[7] * v.z;
    float z = R[2] * v.x + R[5] * v.y + R[8] * v.z;
    return v3(x / fmaxf(b->scale[0], 0.01f), y / fmaxf(b->scale[1], 0.01f), z / fmaxf(b->scale[2], 0.01f));
}

static int ray_box(vec3 o, vec3 d) {
    const float lo[3] = { -0.5f, -0.5f, 0.0f }, hi[3] = { 0.5f, 0.5f, 1.0f };
    float oo[3] = { o.x, o.y, o.z }, dd[3] = { d.x, d.y, d.z };
    float t0 = 0.0f, t1 = 1e30f;
    for (int i = 0; i < 3; i++) {
        if (fabsf(dd[i]) < 1e-8f) {
            if (oo[i] < lo[i] || oo[i] > hi[i]) return 0;
        } else {
            float inv = 1.0f / dd[i];
            float a = (lo[i] - oo[i]) * inv, b = (hi[i] - oo[i]) * inv;
            if (a > b) { float tmp = a; a = b; b = tmp; }
            if (a > t0) t0 = a;
            if (b < t1) t1 = b;
            if (t0 > t1) return 0;
        }
    }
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

int sel_pick(const MapScene *s, vec3 o, vec3 d, float *t_out) {
    int nvf = 0, ni = 0;
    const float *V = prim_verts(&nvf);
    const uint16_t *I = prim_indices(&ni);
    if (!V || !I) return -1;
    int best = -1;
    float bt = 1e30f;
    for (int i = 0; i < s->n; i++) {
        const MapBlock *b = &s->d[i];
        if (!b->visible) continue;
        float R[9];
        block_rot(b, R);
        vec3 lo = to_local(b, R, o, 1), ld = to_local(b, R, d, 0);
        if (b->mesh >= 0 && b->mesh < s->nm) {
            float t;
            if (emesh_ray_local(&s->m[b->mesh], lo, ld, &t) && t < bt) { bt = t; best = i; }
            continue;
        }
        if (!ray_box(lo, ld)) continue;
        int first, count;
        prim_tri_range(b->type, &first, &count);
        for (int k = first; k < first + count; k += 3) {
            const float *a = V + I[k] * 6, *bb = V + I[k + 1] * 6, *c = V + I[k + 2] * 6;
            float t;
            if (ray_tri(lo, ld, v3(a[0], a[1], a[2]), v3(bb[0], bb[1], bb[2]), v3(c[0], c[1], c[2]), &t) && t < bt) {
                bt = t; best = i;
            }
        }
    }
    if (best >= 0 && t_out) *t_out = bt;
    return best;
}
