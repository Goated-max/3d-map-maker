#include "walk_mode.h"
#include <math.h>
#include <stddef.h>

#define WALK_NZ 0.55f /* |normal.z| >= this: floor/ceiling, below: wall */
#define PI_F    3.14159265f

/* ---------------- triangle iteration over a block (world space, no allocation) ---------------- */
typedef struct {
    const EditableMesh *m;
    const float *V;
    const uint16_t *I;
    Xf xf;
    int k, end;   /* primitive index range */
    int f, s;     /* edited mesh: face / fan sub-triangle */
} TriIt;

static int it_begin(TriIt *t, const MapScene *sc, const MapBlock *b) {
    int nvf = 0, ni = 0, first = 0, count = 0;
    block_xf(b, &t->xf);
    t->m = NULL; t->V = NULL; t->I = NULL;
    t->k = t->end = t->f = t->s = 0;
    if (b->mesh >= 0 && b->mesh < sc->nm && sc->m[b->mesh].v) {
        t->m = &sc->m[b->mesh];
        return t->m->nf > 0;
    }
    t->V = prim_verts(&nvf);
    t->I = prim_indices(&ni);
    if (!t->V || !t->I) return 0;
    prim_tri_range(b->type, &first, &count);
    t->k = first;
    t->end = first + count;
    return count > 0;
}

static int it_next(TriIt *t, float w[9]) {
    if (t->m) {
        const EditableMesh *m = t->m;
        while (t->f < m->nf) {
            const int *fv = m->f + t->f * 4;
            int n = fv[3] < 0 ? 3 : 4;
            if (t->s + 2 < n) {
                xf_apply(&t->xf, m->v + fv[0] * 3, w);
                xf_apply(&t->xf, m->v + fv[t->s + 1] * 3, w + 3);
                xf_apply(&t->xf, m->v + fv[t->s + 2] * 3, w + 6);
                t->s++;
                return 1;
            }
            t->f++;
            t->s = 0;
        }
        return 0;
    }
    if (t->k >= t->end) return 0;
    for (int j = 0; j < 3; j++) xf_apply(&t->xf, t->V + t->I[t->k + j] * 6, w + j * 3);
    t->k += 3;
    return 1;
}

/* Cheap reject for built-in primitives (their local box is exact); edited meshes are always tested. */
static int block_near(const MapScene *sc, const MapBlock *b,
                      float x0, float y0, float x1, float y1, float z0, float z1) {
    if (!b->visible) return 0;
    if (b->mesh >= 0 && b->mesh < sc->nm && sc->m[b->mesh].v) return 1;
    float m[16], mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    block_matrix(b, m, NULL);
    for (int k = 0; k < 8; k++) {
        float lx = (k & 1) ? 0.5f : -0.5f, ly = (k & 2) ? 0.5f : -0.5f, lz = (k & 4) ? 1.0f : 0.0f;
        for (int a = 0; a < 3; a++) {
            float v = m[a] * lx + m[4 + a] * ly + m[8 + a] * lz + m[12 + a];
            if (v < mn[a]) mn[a] = v;
            if (v > mx[a]) mx[a] = v;
        }
    }
    return !(mx[0] < x0 || mn[0] > x1 || mx[1] < y0 || mn[1] > y1 || mx[2] < z0 || mn[2] > z1);
}

/* ---------------- vertical raycasts (floor / ceiling) ---------------- */
static int tri_z_at(const float w[9], float x, float y, int want_up, float *z) {
    float ux = w[3] - w[0], uy = w[4] - w[1], uz = w[5] - w[2];
    float vx = w[6] - w[0], vy = w[7] - w[1], vz = w[8] - w[2];
    float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    float l = sqrtf(nx * nx + ny * ny + nz * nz);
    if (l < 1e-9f) return 0;
    float cz = nz / l;
    if (want_up ? cz < WALK_NZ : cz > -WALK_NZ) return 0;
    float den = (w[4] - w[7]) * (w[0] - w[6]) + (w[6] - w[3]) * (w[1] - w[7]);
    if (fabsf(den) < 1e-9f) return 0;
    float l1 = ((w[4] - w[7]) * (x - w[6]) + (w[6] - w[3]) * (y - w[7])) / den;
    float l2 = ((w[7] - w[1]) * (x - w[6]) + (w[0] - w[6]) * (y - w[7])) / den;
    float l3 = 1.0f - l1 - l2;
    if (l1 < -1e-4f || l2 < -1e-4f || l3 < -1e-4f) return 0;
    *z = l1 * w[2] + l2 * w[5] + l3 * w[8];
    return 1;
}

/* highest upward-facing surface at (x,y) that is not above zref; -1e9 if none */
static float scan_down(const MapScene *sc, float x, float y, float zref) {
    float best = -1e9f;
    for (int i = 0; i < sc->n; i++) {
        const MapBlock *b = &sc->d[i];
        TriIt it;
        float w[9], z;
        if (!block_near(sc, b, x - 0.01f, y - 0.01f, x + 0.01f, y + 0.01f, -1e8f, zref)) continue;
        if (!it_begin(&it, sc, b)) continue;
        while (it_next(&it, w))
            if (tri_z_at(w, x, y, 1, &z) && z <= zref && z > best) best = z;
    }
    return best;
}

/* lowest downward-facing surface at (x,y) that is not below zref; 1e9 if none */
static float scan_up(const MapScene *sc, float x, float y, float zref) {
    float best = 1e9f;
    for (int i = 0; i < sc->n; i++) {
        const MapBlock *b = &sc->d[i];
        TriIt it;
        float w[9], z;
        if (!block_near(sc, b, x - 0.01f, y - 0.01f, x + 0.01f, y + 0.01f, zref, 1e8f)) continue;
        if (!it_begin(&it, sc, b)) continue;
        while (it_next(&it, w))
            if (tri_z_at(w, x, y, 0, &z) && z >= zref && z < best) best = z;
    }
    return best;
}

/* ---------------- wall sliding (cylinder vs steep triangles, 2D) ---------------- */
static void seg_closest(float px, float py, float ax, float ay, float bx, float by, float *qx, float *qy) {
    float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    float t = l2 > 1e-12f ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    *qx = ax + dx * t;
    *qy = ay + dy * t;
}

/* closest point of the triangle's XY projection to (px,py); returns 1 if the point is inside it */
static int closest_2d(float px, float py, const float w[9], float *qx, float *qy) {
    float ax = w[0], ay = w[1], bx = w[3], by = w[4], cx = w[6], cy = w[7];
    float den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
    if (fabsf(den) > 1e-9f) {
        float l1 = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / den;
        float l2 = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / den;
        if (l1 >= 0.0f && l2 >= 0.0f && 1.0f - l1 - l2 >= 0.0f) { *qx = px; *qy = py; return 1; }
    }
    float bd = 1e30f, tx, ty;
    for (int e = 0; e < 3; e++) {
        const float *p = w + e * 3, *q = w + ((e + 1) % 3) * 3;
        seg_closest(px, py, p[0], p[1], q[0], q[1], &tx, &ty);
        float d2 = (px - tx) * (px - tx) + (py - ty) * (py - ty);
        if (d2 < bd) { bd = d2; *qx = tx; *qy = ty; }
    }
    return 0;
}

static void wall_resolve(const MapScene *sc, float *px, float *py, float ox, float oy, float zfeet) {
    const float zlo = zfeet + WALK_STEP + 0.02f, zhi = zfeet + WALK_HEIGHT;
    const float R = WALK_RADIUS;
    for (int iter = 0; iter < 3; iter++) {
        int hit = 0;
        for (int i = 0; i < sc->n; i++) {
            const MapBlock *b = &sc->d[i];
            TriIt it;
            float w[9];
            if (!block_near(sc, b, *px - R, *py - R, *px + R, *py + R, zlo, zhi)) continue;
            if (!it_begin(&it, sc, b)) continue;
            while (it_next(&it, w)) {
                float zmin = fminf(w[2], fminf(w[5], w[8])), zmax = fmaxf(w[2], fmaxf(w[5], w[8]));
                if (zmax < zlo || zmin > zhi) continue;
                float ux = w[3] - w[0], uy = w[4] - w[1], uz = w[5] - w[2];
                float vx = w[6] - w[0], vy = w[7] - w[1], vz = w[8] - w[2];
                float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
                float l = sqrtf(nx * nx + ny * ny + nz * nz);
                if (l < 1e-9f || fabsf(nz / l) >= WALK_NZ) continue;
                float qx, qy;
                int inside = closest_2d(*px, *py, w, &qx, &qy);
                float dx = *px - qx, dy = *py - qy, d2 = dx * dx + dy * dy;
                if (inside || d2 < 1e-10f) {
                    float hl = sqrtf(nx * nx + ny * ny);
                    if (hl < 1e-9f) continue;
                    nx /= hl; ny /= hl;
                    if ((ox - w[0]) * nx + (oy - w[1]) * ny < 0.0f) { nx = -nx; ny = -ny; }
                    *px = qx + nx * R;
                    *py = qy + ny * R;
                    hit = 1;
                } else if (d2 < R * R) {
                    float d = sqrtf(d2), k = (R - d) / d;
                    *px += dx * k;
                    *py += dy * k;
                    hit = 1;
                }
            }
        }
        if (!hit) break;
    }
}

/* ---------------- player ---------------- */
void walk_enter(Walker *w, const MapScene *s, const OrbitCam *cam) {
    float fl = scan_down(s, cam->target.x, cam->target.y, 50.0f);
    w->active = 1;
    w->x = cam->target.x;
    w->y = cam->target.y;
    w->z = fl > -1e8f ? fl : 0.0f;
    w->yaw = cam->yaw + PI_F; /* look the way the orbit camera was looking */
    w->pitch = 0.0f;
    w->vz = 0.0f;
    w->grounded = 1;
    w->spawn[0] = w->x; w->spawn[1] = w->y; w->spawn[2] = w->z;
    w->move_x = w->move_y = 0.0f;
    w->look_dx = w->look_dy = 0.0f;
    w->look_sens = 0.003f;
    w->jump = 0;
}

void walk_exit(Walker *w) {
    w->active = 0;
    w->move_x = w->move_y = 0.0f;
    w->look_dx = w->look_dy = 0.0f;
    w->jump = 0;
}

static void step(Walker *w, const MapScene *s, float h) {
    float fx = cosf(w->yaw), fy = sinf(w->yaw);
    float rx = fy, ry = -fx;
    float mx = w->move_x, my = w->move_y;
    float ml = sqrtf(mx * mx + my * my);
    if (ml > 1.0f) { mx /= ml; my /= ml; }
    const float ox = w->x, oy = w->y;
    float nx = ox, ny = oy;

    if (ml > 1e-4f) {
        nx = ox + (fx * my + rx * mx) * WALK_SPEED * h;
        ny = oy + (fy * my + ry * mx) * WALK_SPEED * h;
        wall_resolve(s, &nx, &ny, ox, oy, w->z);
    }

    float z0 = w->z, z1 = z0;
    if (w->grounded && w->jump) { w->vz = WALK_JUMP_V; w->grounded = 0; }
    w->jump = 0;
    if (!w->grounded) {
        w->vz -= WALK_GRAVITY * h;
        if (w->vz < -30.0f) w->vz = -30.0f;
        z1 = z0 + w->vz * h;
    }

    float zref = (w->grounded ? z0 : (z1 > z0 ? z1 : z0)) + (w->grounded ? WALK_STEP : 0.05f);
    float fl = scan_down(s, nx, ny, zref);
    if (w->grounded) {
        if (fl > -1e8f && fl >= z0 - WALK_STEP) {
            z1 = fl;                       /* follow stairs / ramps up and down */
        } else {
            w->grounded = 0;               /* walked off an edge */
            w->vz = 0.0f;
        }
    } else if (fl > -1e8f && z1 <= fl && w->vz <= 0.0f) {
        z1 = fl;                           /* landed */
        w->vz = 0.0f;
        w->grounded = 1;
    } else if (w->vz > 0.0f) {
        float c = scan_up(s, nx, ny, z0 + WALK_HEIGHT - 0.05f);
        if (z1 + WALK_HEIGHT > c) { z1 = c - WALK_HEIGHT; w->vz = 0.0f; } /* bumped the ceiling */
    }

    w->x = nx;
    w->y = ny;
    w->z = z1;
    if (w->z < -40.0f) { /* fell out of the map */
        w->x = w->spawn[0]; w->y = w->spawn[1]; w->z = w->spawn[2] + 0.5f;
        w->vz = 0.0f;
        w->grounded = 0;
    }
}

void walk_update(Walker *w, const MapScene *s, float dt) {
    if (!w->active) return;
    if (dt > 0.05f) dt = 0.05f;
    if (dt < 0.0f) dt = 0.0f;
    w->yaw -= w->look_dx * w->look_sens;
    w->pitch -= w->look_dy * w->look_sens;
    w->look_dx = w->look_dy = 0.0f;
    if (w->pitch > 1.45f) w->pitch = 1.45f;
    if (w->pitch < -1.45f) w->pitch = -1.45f;
    int n = (int)ceilf(dt * 60.0f);
    if (n < 1) n = 1;
    float h = dt / (float)n;
    for (int i = 0; i < n; i++) step(w, s, h);
}

void walk_camera(const Walker *w, OrbitCam *c) {
    float cp = cosf(w->pitch), sp = sinf(w->pitch);
    float fx = cp * cosf(w->yaw), fy = cp * sinf(w->yaw), fz = sp;
    c->target = v3(w->x + fx, w->y + fy, w->z + WALK_EYE + fz);
    c->dist = 1.0f;
    c->yaw = w->yaw + PI_F;
    c->pitch = -w->pitch;
}

/* ---------------- touch layout ---------------- */
void walk_layout_joy(int sw, int sh, float dp, WalkCircle *c) {
    (void)sw;
    c->r = 64.0f * dp;
    c->cx = 36.0f * dp + c->r;
    c->cy = (float)sh - 56.0f * dp - c->r;
}

void walk_layout_jump(int sw, int sh, float dp, WalkCircle *c) {
    c->r = 42.0f * dp;
    c->cx = (float)sw - 40.0f * dp - c->r;
    c->cy = (float)sh - 70.0f * dp - c->r;
}
