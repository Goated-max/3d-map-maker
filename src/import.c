#include "import.h"
#include "math3d.h"
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IMP_MAX_FILE (64u * 1024u * 1024u)
#define IMP_MAX_V    200000   /* per mesh, after welding (same limit as .map files) */
#define IMP_MAX_F    200000

static const char *g_err;     /* first error message, NULL = none */
static int         g_added;   /* blocks added by the current import */
static int         g_first;   /* index of the first block of the current import */

static void fail(const char *m) { if (!g_err) g_err = m; }

/* ---------------- little-endian readers ---------------- */
static uint32_t ru32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t ru64(const uint8_t *p) { return (uint64_t)ru32(p) | ((uint64_t)ru32(p + 4) << 32); }
static float rf32(const uint8_t *p) { uint32_t u = ru32(p); float f; memcpy(&f, &u, 4); return f; }
static double rf64(const uint8_t *p) { uint64_t u = ru64(p); double d; memcpy(&d, &u, 8); return d; }

static uint8_t *read_file(const char *path, size_t *n_out) {
    FILE *f = fopen(path, "rb");
    if (!f) { fail("Cannot open file"); return NULL; }
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0) sz = ftell(f);
    if (sz < 8 || (unsigned long)sz > IMP_MAX_FILE || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        fail(sz > 0 ? "File too large (64 MB limit)" : "File is empty");
        return NULL;
    }
    uint8_t *b = (uint8_t *)malloc((size_t)sz + 1);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b);
        fclose(f);
        fail("Could not read file");
        return NULL;
    }
    fclose(f);
    b[sz] = 0;
    *n_out = (size_t)sz;
    return b;
}

int import_is_project(const char *path) {
    uint8_t h[4];
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(h, 1, 4, f);
    fclose(f);
    return n == 4 && ru32(h) == 0x50414D4Du;
}

/* ---------------- raw triangle / quad soup (final Z-up coordinates) ---------------- */
typedef struct {
    float *v; int nv, capv;
    int   *f; int nf, capf;      /* 4 ints per face, [3] = -1 for a triangle */
} Raw;

static void raw_free(Raw *r) { free(r->v); free(r->f); memset(r, 0, sizeof *r); }

static int raw_vert(Raw *r, const float *p) {
    if (r->nv >= r->capv) {
        int nc = r->capv ? r->capv * 2 : 1024;
        float *q = (float *)realloc(r->v, (size_t)nc * 3 * sizeof(float));
        if (!q) { fail("Out of memory"); return -1; }
        r->v = q; r->capv = nc;
    }
    memcpy(r->v + r->nv * 3, p, 3 * sizeof(float));
    return r->nv++;
}

/* c == NULL -> triangle. flip reverses the winding. */
static int raw_face(Raw *r, const float *a, const float *b, const float *c, const float *d, int flip) {
    if (r->nf >= IMP_MAX_F) { fail("Too many polygons (limit 200000 per mesh)"); return 0; }
    if (r->nf >= r->capf) {
        int nc = r->capf ? r->capf * 2 : 1024;
        int *q = (int *)realloc(r->f, (size_t)nc * 4 * sizeof(int));
        if (!q) { fail("Out of memory"); return 0; }
        r->f = q; r->capf = nc;
    }
    const float *src[4] = { a, b, c, d };
    int n = d ? 4 : 3, id[4] = { -1, -1, -1, -1 };
    for (int i = 0; i < n; i++) {
        int k = flip ? n - 1 - i : i;
        id[i] = raw_vert(r, src[k]);
        if (id[i] < 0) return 0;
    }
    memcpy(r->f + r->nf * 4, id, sizeof id);
    r->nf++;
    return 1;
}

/* ---------------- weld + build EditableMesh + add block ---------------- */
static int quant(float v, float lo, float cell) { return (int)floorf((v - lo) / cell + 0.5f); }

static int raw_to_block(const Raw *r, MapScene *s, const char *name, const float col[3]) {
    if (r->nf <= 0 || r->nv <= 0) return 0;
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < r->nv; i++)
        for (int a = 0; a < 3; a++) {
            float v = r->v[i * 3 + a];
            if (!isfinite(v)) { fail("File contains invalid numbers"); return -1; }
            if (v < mn[a]) mn[a] = v;
            if (v > mx[a]) mx[a] = v;
        }
    float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
    float cell = sqrtf(dx * dx + dy * dy + dz * dz) * 1e-5f;
    if (cell < 1e-7f) cell = 1e-7f;

    unsigned tsz = 1024;
    while (tsz < (unsigned)r->nv * 2u) tsz <<= 1;
    int *tab = (int *)malloc((size_t)tsz * sizeof(int));
    int *map = (int *)malloc((size_t)r->nv * sizeof(int));
    float *wv = (float *)malloc((size_t)r->nv * 3 * sizeof(float));
    int *kq = (int *)malloc((size_t)r->nv * 3 * sizeof(int));
    if (!tab || !map || !wv || !kq) { free(tab); free(map); free(wv); free(kq); fail("Out of memory"); return -1; }
    memset(tab, 0xFF, (size_t)tsz * sizeof(int));
    const float piv[3] = { 0.5f * (mn[0] + mx[0]), 0.5f * (mn[1] + mx[1]), mn[2] };
    int nw = 0;
    for (int i = 0; i < r->nv; i++) {
        const float *p = r->v + i * 3;
        int qx = quant(p[0], mn[0], cell), qy = quant(p[1], mn[1], cell), qz = quant(p[2], mn[2], cell);
        unsigned h = ((unsigned)qx * 73856093u) ^ ((unsigned)qy * 19349663u) ^ ((unsigned)qz * 83492791u);
        h &= tsz - 1;
        for (;;) {
            int e = tab[h];
            if (e < 0) {
                tab[h] = nw;
                kq[nw * 3] = qx; kq[nw * 3 + 1] = qy; kq[nw * 3 + 2] = qz;
                wv[nw * 3] = p[0] - piv[0]; wv[nw * 3 + 1] = p[1] - piv[1]; wv[nw * 3 + 2] = p[2] - piv[2];
                map[i] = nw++;
                break;
            }
            if (kq[e * 3] == qx && kq[e * 3 + 1] == qy && kq[e * 3 + 2] == qz) { map[i] = e; break; }
            h = (h + 1) & (tsz - 1);
        }
    }
    free(tab); free(kq);
    if (nw > IMP_MAX_V) { free(map); free(wv); fail("Too many vertices (limit 200000 per mesh)"); return -1; }

    int *wf = (int *)malloc((size_t)r->nf * 4 * sizeof(int));
    if (!wf) { free(map); free(wv); fail("Out of memory"); return -1; }
    int nwf = 0;
    for (int f = 0; f < r->nf; f++) {
        const int *fv = r->f + f * 4;
        int n = fv[3] < 0 ? 3 : 4, q[4], c = 0;
        for (int k = 0; k < n; k++) {
            int v = map[fv[k]];
            if (c == 0 || q[c - 1] != v) q[c++] = v;
        }
        if (c > 1 && q[c - 1] == q[0]) c--;
        if (c < 3) continue;
        if (c == 4 && (q[0] == q[2] || q[1] == q[3])) continue;
        if (c == 3 && (q[0] == q[2])) continue;
        wf[nwf * 4] = q[0]; wf[nwf * 4 + 1] = q[1]; wf[nwf * 4 + 2] = q[2]; wf[nwf * 4 + 3] = c == 4 ? q[3] : -1;
        nwf++;
    }
    free(map);
    if (nwf == 0) { free(wv); free(wf); return 0; }

    EditableMesh m;
    emesh_init(&m);
    int cv = nw > 8 ? nw : 8, cf = nwf > 8 ? nwf : 8;
    m.v = (float *)malloc((size_t)cv * 3 * sizeof(float));
    m.vs = (uint8_t *)calloc((size_t)cv, 1);
    m.f = (int *)malloc((size_t)cf * 4 * sizeof(int));
    m.fs = (uint8_t *)calloc((size_t)cf, 1);
    if (!m.v || !m.vs || !m.f || !m.fs) { emesh_free(&m); free(wv); free(wf); fail("Out of memory"); return -1; }
    memcpy(m.v, wv, (size_t)nw * 3 * sizeof(float));
    memcpy(m.f, wf, (size_t)nwf * 4 * sizeof(int));
    m.nv = nw; m.nf = nwf; m.capv = cv; m.capf = cf;
    free(wv); free(wf);
    emesh_rebuild_edges(&m);

    int bi = scene_add_mesh(s, &m, name, col, piv);
    if (bi < 0) { emesh_free(&m); fail("Scene is full (8192 blocks)"); return -1; }
    g_added++;
    return 1;
}

static const float kDefCol[3] = { 0.70f, 0.72f, 0.76f };

/* Auto-fit: keep very large (cm) or tiny models inside the viewport range; pull far-away models near the origin. */
static float finish_scene(MapScene *s) {
    if (g_added <= 0) return 1.0f;
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (int i = g_first; i < s->n; i++) {
        const MapBlock *b = &s->d[i];
        const EditableMesh *m = &s->m[b->mesh];
        for (int v = 0; v < m->nv; v++)
            for (int a = 0; a < 3; a++) {
                float w = m->v[v * 3 + a] + b->pos[a];
                if (w < mn[a]) mn[a] = w;
                if (w > mx[a]) mx[a] = w;
            }
    }
    float dim = fmaxf(mx[0] - mn[0], fmaxf(mx[1] - mn[1], mx[2] - mn[2]));
    float fac = 1.0f;
    if (dim > 64.0f) { while (dim * fac > 64.0f && fac > 1e-4f) fac *= 0.1f; }
    else if (dim > 1e-9f && dim < 0.1f) { while (dim * fac < 0.1f && fac < 1e4f) fac *= 10.0f; }
    float sh[3] = { 0, 0, 0 };
    float cx = 0.5f * (mn[0] + mx[0]) * fac, cy = 0.5f * (mn[1] + mx[1]) * fac, cz = 0.5f * (mn[2] + mx[2]) * fac;
    if (fabsf(cx) > 40.0f || fabsf(cy) > 40.0f || fabsf(cz) > 40.0f) { sh[0] = -cx; sh[1] = -cy; sh[2] = -mn[2] * fac; }
    for (int i = g_first; i < s->n; i++) {
        MapBlock *b = &s->d[i];
        EditableMesh *m = &s->m[b->mesh];
        if (fac != 1.0f) for (int k = 0; k < m->nv * 3; k++) m->v[k] *= fac;
        for (int a = 0; a < 3; a++) b->pos[a] = b->pos[a] * fac + sh[a];
    }
    return fac;
}

/* ---------------- tiny inflate (RFC 1951, for zlib-compressed FBX arrays) ---------------- */
typedef struct {
    const uint8_t *in; size_t inlen, incnt;
    uint8_t *out; size_t outlen, outcnt;
    unsigned bitbuf; int bitcnt;
    int err;
} Inf;
typedef struct { short count[16]; short symbol[288]; } Huff;

static int inf_bits(Inf *s, int need) {
    unsigned long val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->incnt >= s->inlen) { s->err = 1; return 0; }
        val |= (unsigned long)s->in[s->incnt++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = (unsigned)(val >> need);
    s->bitcnt -= need;
    return (int)(val & ((1UL << need) - 1));
}

static int inf_decode(Inf *s, const Huff *h) {
    int len, code = 0, first = 0, count, index = 0;
    for (len = 1; len <= 15; len++) {
        code |= inf_bits(s, 1);
        if (s->err) return -1;
        count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    return -1;
}

static int inf_construct(Huff *h, const short *length, int n) {
    short offs[16];
    int left = 1;
    for (int l = 0; l <= 15; l++) h->count[l] = 0;
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 0;
    for (int l = 1; l <= 15; l++) { left <<= 1; left -= h->count[l]; if (left < 0) return left; }
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (short)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++) if (length[i]) h->symbol[offs[length[i]]++] = (short)i;
    return left;
}

static int inf_codes(Inf *s, const Huff *lc, const Huff *dc) {
    static const short lens[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const short lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const short dists[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const short dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    int sym;
    do {
        sym = inf_decode(s, lc);
        if (sym < 0 || s->err) return -1;
        if (sym < 256) {
            if (s->outcnt >= s->outlen) return -1;
            s->out[s->outcnt++] = (uint8_t)sym;
        } else if (sym > 256) {
            sym -= 257;
            if (sym >= 29) return -1;
            int len = lens[sym] + inf_bits(s, lext[sym]);
            sym = inf_decode(s, dc);
            if (sym < 0 || sym >= 30 || s->err) return -1;
            unsigned dist = (unsigned)dists[sym] + (unsigned)inf_bits(s, dext[sym]);
            if (s->err || dist > s->outcnt || s->outcnt + (size_t)len > s->outlen) return -1;
            while (len--) { s->out[s->outcnt] = s->out[s->outcnt - dist]; s->outcnt++; }
        }
    } while (sym != 256);
    return 0;
}

/* zlib stream -> exactly outlen bytes. Returns 1 on success. */
static int zinflate(const uint8_t *in, size_t inlen, uint8_t *out, size_t outlen) {
    Inf s;
    memset(&s, 0, sizeof s);
    if (inlen < 3) return 0;
    s.in = in + 2; s.inlen = inlen - 2; s.out = out; s.outlen = outlen;
    int last;
    do {
        last = inf_bits(&s, 1);
        int type = inf_bits(&s, 2);
        if (s.err) return 0;
        if (type == 0) {
            s.bitbuf = 0; s.bitcnt = 0;
            if (s.incnt + 4 > s.inlen) return 0;
            unsigned len = s.in[s.incnt] | (s.in[s.incnt + 1] << 8);
            unsigned nlen = s.in[s.incnt + 2] | (s.in[s.incnt + 3] << 8);
            s.incnt += 4;
            if (len != (~nlen & 0xFFFFu) || s.incnt + len > s.inlen || s.outcnt + len > s.outlen) return 0;
            memcpy(s.out + s.outcnt, s.in + s.incnt, len);
            s.incnt += len; s.outcnt += len;
        } else if (type == 1 || type == 2) {
            Huff lc, dc;
            short lengths[320];
            if (type == 1) {
                int i;
                for (i = 0; i < 144; i++) lengths[i] = 8;
                for (; i < 256; i++) lengths[i] = 9;
                for (; i < 280; i++) lengths[i] = 7;
                for (; i < 288; i++) lengths[i] = 8;
                inf_construct(&lc, lengths, 288);
                for (i = 0; i < 30; i++) lengths[i] = 5;
                inf_construct(&dc, lengths, 30);
            } else {
                static const short order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
                int nlen = inf_bits(&s, 5) + 257, ndist = inf_bits(&s, 5) + 1, ncode = inf_bits(&s, 4) + 4;
                if (s.err || nlen > 286 || ndist > 30) return 0;
                int i;
                for (i = 0; i < 19; i++) lengths[i] = 0;
                for (i = 0; i < ncode; i++) lengths[order[i]] = (short)inf_bits(&s, 3);
                if (s.err) return 0;
                Huff cl;
                if (inf_construct(&cl, lengths, 19) != 0) return 0;
                short ll[320];
                i = 0;
                while (i < nlen + ndist) {
                    int sym = inf_decode(&s, &cl);
                    if (sym < 0 || s.err) return 0;
                    if (sym < 16) ll[i++] = (short)sym;
                    else {
                        int len = 0, rep;
                        if (sym == 16) { if (i == 0) return 0; len = ll[i - 1]; rep = 3 + inf_bits(&s, 2); }
                        else if (sym == 17) rep = 3 + inf_bits(&s, 3);
                        else rep = 11 + inf_bits(&s, 7);
                        if (s.err || i + rep > nlen + ndist) return 0;
                        while (rep--) ll[i++] = (short)len;
                    }
                }
                if (ll[256] == 0) return 0;
                int e1 = inf_construct(&lc, ll, nlen);
                if (e1 < 0 || (e1 > 0 && nlen - lc.count[0] != 1)) return 0;
                int e2 = inf_construct(&dc, ll + nlen, ndist);
                if (e2 < 0 || (e2 > 0 && ndist - dc.count[0] != 1)) return 0;
            }
            if (inf_codes(&s, &lc, &dc) != 0) return 0;
        } else return 0;
    } while (!last);
    return s.outcnt == outlen;
}

/* ---------------- OBJ (Y-up -> Z-up) ---------------- */
static int num_f(const uint8_t **pp, const uint8_t *end, float *out) {
    const uint8_t *p = *pp;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p >= end || *p == '\n' || *p == '\r') return 0;
    char *e;
    double d = strtod((const char *)p, &e);
    if ((const uint8_t *)e == p) return 0;
    *out = (float)d;
    *pp = (const uint8_t *)e;
    return 1;
}

typedef struct { float *v; int n, cap; } FVec;

static int fvec_push3(FVec *a, float x, float y, float z) {
    if (a->n >= a->cap) {
        int nc = a->cap ? a->cap * 2 : 4096;
        float *p = (float *)realloc(a->v, (size_t)nc * 3 * sizeof(float));
        if (!p) { fail("Out of memory"); return 0; }
        a->v = p; a->cap = nc;
    }
    a->v[a->n * 3] = x; a->v[a->n * 3 + 1] = y; a->v[a->n * 3 + 2] = z;
    a->n++;
    return 1;
}

static int obj_flush(Raw *r, MapScene *s, const char *name) {
    int rc = raw_to_block(r, s, name, kDefCol);
    raw_free(r);
    return rc >= 0;
}

static int imp_obj(MapScene *s, const uint8_t *buf, size_t n) {
    FVec gv = { 0 };
    Raw raw = { 0 };
    char name[24] = "Obj";
    int ok = 1, nf_total = 0;
    const uint8_t *p = buf, *end = buf + n;
    while (p < end && ok && !g_err) {
        const uint8_t *le = p;
        while (le < end && *le != '\n') le++;
        const uint8_t *q = p;
        while (q < le && (*q == ' ' || *q == '\t')) q++;
        if (q + 1 < le && q[0] == 'v' && (q[1] == ' ' || q[1] == '\t')) {
            const uint8_t *t = q + 1;
            float x, y, z;
            if (num_f(&t, le, &x) && num_f(&t, le, &y) && num_f(&t, le, &z))
                ok = fvec_push3(&gv, x, -z, y);
        } else if (q + 1 < le && q[0] == 'f' && (q[1] == ' ' || q[1] == '\t')) {
            int idx[64], c = 0;
            const uint8_t *t = q + 1;
            while (t < le && c < 64) {
                while (t < le && (*t == ' ' || *t == '\t' || *t == '\r')) t++;
                if (t >= le) break;
                char *e;
                long v = strtol((const char *)t, &e, 10);
                if ((const uint8_t *)e == t) break;
                t = (const uint8_t *)e;
                while (t < le && *t != ' ' && *t != '\t' && *t != '\r') t++;
                long gi = v > 0 ? v - 1 : (v < 0 ? (long)gv.n + v : -1);
                if (gi < 0 || gi >= gv.n) { c = 0; break; }
                idx[c++] = (int)gi;
            }
            if (c >= 3) {
                nf_total++;
                if (c == 3) ok = raw_face(&raw, gv.v + idx[0] * 3, gv.v + idx[1] * 3, gv.v + idx[2] * 3, NULL, 0);
                else if (c == 4) ok = raw_face(&raw, gv.v + idx[0] * 3, gv.v + idx[1] * 3, gv.v + idx[2] * 3, gv.v + idx[3] * 3, 0);
                else for (int k = 1; k + 1 < c && ok; k++)
                    ok = raw_face(&raw, gv.v + idx[0] * 3, gv.v + idx[k] * 3, gv.v + idx[k + 1] * 3, NULL, 0);
            }
        } else if (q < le && (q[0] == 'o' || q[0] == 'g') && q + 1 < le && (q[1] == ' ' || q[1] == '\t')) {
            ok = obj_flush(&raw, s, name);
            const uint8_t *t = q + 1;
            while (t < le && (*t == ' ' || *t == '\t')) t++;
            int j = 0;
            while (t < le && *t != '\r' && j < 23) name[j++] = (char)*t++;
            name[j] = 0;
            if (!j) snprintf(name, sizeof name, "Obj");
        }
        p = le + 1;
    }
    if (ok && !g_err) ok = obj_flush(&raw, s, name);
    raw_free(&raw);
    free(gv.v);
    if (!nf_total && !g_err) fail("No polygons found in OBJ");
    return ok && !g_err;
}

/* ---------------- STL (Z-up, binary or ASCII) ---------------- */
static int stl_is_binary(const uint8_t *b, size_t n) {
    if (n < 84) return 0;
    uint32_t nt = ru32(b + 80);
    return nt > 0 && 84u + 50u * (size_t)nt == n;
}

static int imp_stl(MapScene *s, const uint8_t *b, size_t n) {
    Raw raw = { 0 };
    int ok = 1;
    if (stl_is_binary(b, n)) {
        uint32_t nt = ru32(b + 80);
        if (nt > IMP_MAX_F) { fail("Too many triangles (limit 200000)"); return 0; }
        for (uint32_t t = 0; t < nt && ok; t++) {
            const uint8_t *q = b + 84 + 50u * t + 12;
            float v[9];
            for (int k = 0; k < 9; k++) v[k] = rf32(q + k * 4);
            ok = raw_face(&raw, v, v + 3, v + 6, NULL, 0);
        }
    } else {
        const uint8_t *p = b, *end = b + n;
        float v[9];
        int c = 0;
        while (p < end && ok) {
            const uint8_t *le = p;
            while (le < end && *le != '\n') le++;
            const uint8_t *q = p;
            while (q < le && (*q == ' ' || *q == '\t')) q++;
            if (le - q > 7 && memcmp(q, "vertex", 6) == 0) {
                const uint8_t *t = q + 6;
                if (num_f(&t, le, &v[c * 3]) && num_f(&t, le, &v[c * 3 + 1]) && num_f(&t, le, &v[c * 3 + 2])) {
                    if (++c == 3) { ok = raw_face(&raw, v, v + 3, v + 6, NULL, 0); c = 0; }
                }
            }
            p = le + 1;
        }
    }
    if (ok && !g_err) {
        if (raw.nf == 0) fail("No triangles found in STL");
        else ok = raw_to_block(&raw, s, "STL", kDefCol) >= 0;
    }
    raw_free(&raw);
    return ok && !g_err;
}

/* ---------------- tiny JSON (flat token array, integer-indexed) ---------------- */
typedef struct { int type, start, end, size; } JTok; /* type 0 obj, 1 arr, 2 str, 3 prim; obj size = #keys, key size = 1 */
typedef struct { const char *s; JTok *t; int n, cap; } Json;

static int jnew(Json *J, int type, int start) {
    if (J->n >= J->cap) {
        int nc = J->cap ? J->cap * 2 : 1024;
        JTok *p = (JTok *)realloc(J->t, (size_t)nc * sizeof(JTok));
        if (!p) return -1;
        J->t = p; J->cap = nc;
    }
    J->t[J->n].type = type; J->t[J->n].start = start; J->t[J->n].end = start; J->t[J->n].size = 0;
    return J->n++;
}

static void jws(const Json *J, int *p, int len) {
    while (*p < len && (J->s[*p] == ' ' || J->s[*p] == '\t' || J->s[*p] == '\n' || J->s[*p] == '\r')) (*p)++;
}

static int jval(Json *J, int *p, int len, int depth) {
    jws(J, p, len);
    if (*p >= len || depth > 40) return -1;
    char c = J->s[*p];
    if (c == '{' || c == '[') {
        const char close = c == '{' ? '}' : ']';
        int o = jnew(J, c == '{' ? 0 : 1, *p);
        if (o < 0) return -1;
        (*p)++;
        jws(J, p, len);
        if (*p < len && J->s[*p] == close) { (*p)++; J->t[o].end = *p; return o; }
        for (;;) {
            if (c == '{') {
                jws(J, p, len);
                if (*p >= len || J->s[*p] != '"') return -1;
                int k = jval(J, p, len, depth + 1);
                if (k < 0) return -1;
                J->t[k].size = 1;
                jws(J, p, len);
                if (*p >= len || J->s[*p] != ':') return -1;
                (*p)++;
            }
            if (jval(J, p, len, depth + 1) < 0) return -1;
            J->t[o].size++;
            jws(J, p, len);
            if (*p >= len) return -1;
            if (J->s[*p] == ',') { (*p)++; continue; }
            if (J->s[*p] == close) { (*p)++; break; }
            return -1;
        }
        J->t[o].end = *p;
        return o;
    }
    if (c == '"') {
        int st = ++(*p);
        while (*p < len && J->s[*p] != '"') { if (J->s[*p] == '\\') (*p)++; (*p)++; }
        if (*p >= len) return -1;
        int t = jnew(J, 2, st);
        if (t < 0) return -1;
        J->t[t].end = *p;
        (*p)++;
        return t;
    }
    int st = *p;
    while (*p < len && J->s[*p] != ',' && J->s[*p] != '}' && J->s[*p] != ']' && J->s[*p] > ' ') (*p)++;
    if (*p == st) return -1;
    int t = jnew(J, 3, st);
    if (t < 0) return -1;
    J->t[t].end = *p;
    return t;
}

static int jskip(const Json *J, int i) {
    int j = i + 1;
    for (int c = 0; c < J->t[i].size; c++) j = jskip(J, j);
    return j;
}

static int jstreq(const Json *J, int t, const char *s) {
    size_t n = strlen(s);
    return J->t[t].type == 2 && (size_t)(J->t[t].end - J->t[t].start) == n && memcmp(J->s + J->t[t].start, s, n) == 0;
}

static int jget(const Json *J, int obj, const char *key) {
    if (obj < 0 || J->t[obj].type != 0) return -1;
    int k = obj + 1;
    for (int c = 0; c < J->t[obj].size; c++) {
        if (jstreq(J, k, key)) return k + 1;
        k = jskip(J, k);
    }
    return -1;
}

static int jat(const Json *J, int arr, int idx) {
    if (arr < 0 || J->t[arr].type != 1 || idx < 0 || idx >= J->t[arr].size) return -1;
    int k = arr + 1;
    while (idx--) k = jskip(J, k);
    return k;
}

static int jcount(const Json *J, int arr) { return (arr >= 0 && J->t[arr].type == 1) ? J->t[arr].size : 0; }

static double jnum(const Json *J, int t, double def) {
    if (t < 0 || J->t[t].type != 3) return def;
    char b[40];
    int n = J->t[t].end - J->t[t].start;
    if (n <= 0 || n >= (int)sizeof b) return def;
    memcpy(b, J->s + J->t[t].start, (size_t)n);
    b[n] = 0;
    return strtod(b, NULL);
}

static int *jindex(const Json *J, int arr, int *n_out) {
    int n = jcount(J, arr);
    *n_out = n;
    if (!n) return NULL;
    int *ix = (int *)malloc((size_t)n * sizeof(int));
    if (!ix) { *n_out = 0; return NULL; }
    int k = arr + 1;
    for (int i = 0; i < n; i++) { ix[i] = k; k = jskip(J, k); }
    return ix;
}

/* ---------------- GLB ---------------- */
typedef struct {
    Json J;
    const uint8_t *bin; size_t binlen;
    int *acc, nacc, *bv, nbv, *mat, nmat, *msh, nmsh, *nod, nnod;
    MapScene *sc;
    int visits;
} Glb;

static int glb_ncomp(const Json *J, int t) {
    static const char *nm[7] = { "SCALAR", "VEC2", "VEC3", "VEC4", "MAT2", "MAT3", "MAT4" };
    static const int nc[7] = { 1, 2, 3, 4, 4, 9, 16 };
    for (int i = 0; i < 7; i++) if (t >= 0 && jstreq(J, t, nm[i])) return nc[i];
    return 0;
}

static int glb_csize(int ct) {
    switch (ct) { case 5120: case 5121: return 1; case 5122: case 5123: return 2; case 5125: case 5126: return 4; default: return 0; }
}

typedef struct { const uint8_t *p; size_t stride; int count, ncomp, ct, norm; } Acc;

static int glb_acc(const Glb *G, int ai, Acc *a) {
    if (ai < 0 || ai >= G->nacc) return 0;
    const Json *J = &G->J;
    int t = G->acc[ai];
    int bvi = (int)jnum(J, jget(J, t, "bufferView"), -1);
    a->ct = (int)jnum(J, jget(J, t, "componentType"), 0);
    a->count = (int)jnum(J, jget(J, t, "count"), 0);
    a->ncomp = glb_ncomp(J, jget(J, t, "type"));
    int nt = jget(J, t, "normalized");
    a->norm = nt >= 0 && J->t[nt].type == 3 && J->s[J->t[nt].start] == 't';
    int cs = glb_csize(a->ct);
    if (bvi < 0 || bvi >= G->nbv || !cs || !a->ncomp || a->count <= 0 || jget(J, t, "sparse") >= 0) return 0;
    int b = G->bv[bvi];
    if ((int)jnum(J, jget(J, b, "buffer"), 0) != 0) return 0;
    double off = jnum(J, jget(J, b, "byteOffset"), 0) + jnum(J, jget(J, t, "byteOffset"), 0);
    double stride = jnum(J, jget(J, b, "byteStride"), 0);
    size_t esz = (size_t)cs * (size_t)a->ncomp;
    if (stride < (double)esz) stride = (double)esz;
    if (off < 0 || off + stride * (double)(a->count - 1) + (double)esz > (double)G->binlen) return 0;
    a->p = G->bin + (size_t)off;
    a->stride = (size_t)stride;
    return 1;
}

static double acc_val(const Acc *a, int i, int c) {
    const uint8_t *p = a->p + (size_t)i * a->stride + (size_t)c * (size_t)glb_csize(a->ct);
    switch (a->ct) {
    case 5126: return rf32(p);
    case 5125: return (double)ru32(p);
    case 5123: { double v = (double)(p[0] | (p[1] << 8)); return a->norm ? v / 65535.0 : v; }
    case 5122: { double v = (double)(int16_t)(p[0] | (p[1] << 8)); return a->norm ? fmax(v / 32767.0, -1.0) : v; }
    case 5121: return a->norm ? p[0] / 255.0 : (double)p[0];
    default:   { double v = (double)(int8_t)p[0]; return a->norm ? fmax(v / 127.0, -1.0) : v; }
    }
}

static mat4 m_trs(const float T[3], const float Q[4], const float S[3]) {
    float x = Q[0], y = Q[1], z = Q[2], w = Q[3];
    float n = sqrtf(x * x + y * y + z * z + w * w);
    if (n > 1e-8f) { x /= n; y /= n; z /= n; w /= n; } else { x = y = z = 0; w = 1; }
    float R[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                   2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                   2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) };
    mat4 m = mat4_identity();
    for (int c = 0; c < 3; c++) {
        for (int r = 0; r < 3; r++) m.m[c * 4 + r] = R[r * 3 + c] * S[c];
        m.m[12 + c] = T[c];
    }
    return m;
}

static float m_det3(const mat4 *w) {
    const float *m = w->m;
    return m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
}

static void glb_prim(Glb *G, int pt, const mat4 *W, const char *name) {
    const Json *J = &G->J;
    Acc pos, idx;
    int attr = jget(J, pt, "attributes");
    if (!glb_acc(G, (int)jnum(J, jget(J, attr, "POSITION"), -1), &pos) || pos.ncomp != 3) return;
    int mode = (int)jnum(J, jget(J, pt, "mode"), 4);
    if (mode < 4 || mode > 6) return;
    int has_idx = jget(J, pt, "indices") >= 0;
    if (has_idx && (!glb_acc(G, (int)jnum(J, jget(J, pt, "indices"), -1), &idx) || idx.ncomp != 1)) return;
    int ni = has_idx ? idx.count : pos.count;
    long ntri = mode == 4 ? ni / 3 : ni - 2;
    if (ntri <= 0) return;
    if (ntri > IMP_MAX_F) { fail("Model has too many triangles (limit 200000 per mesh)"); return; }

    float col[3] = { kDefCol[0], kDefCol[1], kDefCol[2] };
    int mi = (int)jnum(J, jget(J, pt, "material"), -1);
    if (mi >= 0 && mi < G->nmat) {
        int bc = jget(J, jget(J, G->mat[mi], "pbrMetallicRoughness"), "baseColorFactor");
        if (jcount(J, bc) >= 3)
            for (int k = 0; k < 3; k++) {
                float c = (float)jnum(J, jat(J, bc, k), col[k]);
                col[k] = c < 0 ? 0 : (c > 1 ? 1 : c);
            }
    }

    float *pv = (float *)malloc((size_t)pos.count * 3 * sizeof(float));
    if (!pv) { fail("Out of memory"); return; }
    const float *m = W->m;
    for (int i = 0; i < pos.count; i++) {
        float x = (float)acc_val(&pos, i, 0), y = (float)acc_val(&pos, i, 1), z = (float)acc_val(&pos, i, 2);
        float X = m[0] * x + m[4] * y + m[8] * z + m[12];
        float Y = m[1] * x + m[5] * y + m[9] * z + m[13];
        float Z = m[2] * x + m[6] * y + m[10] * z + m[14];
        pv[i * 3] = X; pv[i * 3 + 1] = -Z; pv[i * 3 + 2] = Y; /* glTF Y-up -> Z-up */
    }
    const int flip = m_det3(W) < 0.0f;
    Raw raw = { 0 };
    int ok = 1;
    for (long t = 0; t < ntri && ok; t++) {
        long k0, k1, k2;
        if (mode == 4) { k0 = t * 3; k1 = k0 + 1; k2 = k0 + 2; }
        else if (mode == 5) { k0 = (t & 1) ? t + 1 : t; k1 = (t & 1) ? t : t + 1; k2 = t + 2; }
        else { k0 = 0; k1 = t + 1; k2 = t + 2; }
        long i0 = has_idx ? (long)acc_val(&idx, (int)k0, 0) : k0;
        long i1 = has_idx ? (long)acc_val(&idx, (int)k1, 0) : k1;
        long i2 = has_idx ? (long)acc_val(&idx, (int)k2, 0) : k2;
        if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= pos.count || i1 >= pos.count || i2 >= pos.count) continue;
        ok = raw_face(&raw, pv + i0 * 3, pv + i1 * 3, pv + i2 * 3, NULL, flip);
    }
    free(pv);
    if (ok && !g_err) ok = raw_to_block(&raw, G->sc, name, col) >= 0;
    raw_free(&raw);
}

static void glb_node(Glb *G, int ni, const mat4 *parent, int depth) {
    const Json *J = &G->J;
    if (ni < 0 || ni >= G->nnod || depth > 40 || ++G->visits > 100000 || g_err) return;
    int nt = G->nod[ni];
    mat4 L = mat4_identity();
    int mt = jget(J, nt, "matrix");
    if (jcount(J, mt) == 16) {
        for (int i = 0; i < 16; i++) L.m[i] = (float)jnum(J, jat(J, mt, i), i % 5 == 0 ? 1 : 0);
    } else {
        float T[3] = { 0, 0, 0 }, Q[4] = { 0, 0, 0, 1 }, S[3] = { 1, 1, 1 };
        int a = jget(J, nt, "translation");
        if (jcount(J, a) == 3) for (int i = 0; i < 3; i++) T[i] = (float)jnum(J, jat(J, a, i), 0);
        a = jget(J, nt, "rotation");
        if (jcount(J, a) == 4) for (int i = 0; i < 4; i++) Q[i] = (float)jnum(J, jat(J, a, i), i == 3 ? 1 : 0);
        a = jget(J, nt, "scale");
        if (jcount(J, a) == 3) for (int i = 0; i < 3; i++) S[i] = (float)jnum(J, jat(J, a, i), 1);
        L = m_trs(T, Q, S);
    }
    mat4 W = mat4_mul(*parent, L);
    char name[24] = "";
    int nn = jget(J, nt, "name");
    int mesh = (int)jnum(J, jget(J, nt, "mesh"), -1);
    if (nn < 0 && mesh >= 0 && mesh < G->nmsh) nn = jget(J, G->msh[mesh], "name");
    if (nn >= 0 && J->t[nn].type == 2) {
        int n = J->t[nn].end - J->t[nn].start;
        if (n > 23) n = 23;
        memcpy(name, J->s + J->t[nn].start, (size_t)n);
        name[n] = 0;
    }
    if (mesh >= 0 && mesh < G->nmsh) {
        int prims = jget(J, G->msh[mesh], "primitives");
        for (int i = 0; i < jcount(J, prims) && !g_err; i++) glb_prim(G, jat(J, prims, i), &W, name);
    }
    int ch = jget(J, nt, "children");
    for (int i = 0; i < jcount(J, ch); i++) glb_node(G, (int)jnum(J, jat(J, ch, i), -1), &W, depth + 1);
}

static int mem_has(const char *h, size_t n, const char *needle) {
    size_t m = strlen(needle);
    for (size_t i = 0; i + m <= n; i++) if (h[i] == needle[0] && memcmp(h + i, needle, m) == 0) return 1;
    return 0;
}

static int imp_glb(MapScene *s, const uint8_t *b, size_t n) {
    if (n < 20 || ru32(b + 4) != 2) { fail("Unsupported GLB version"); return 0; }
    size_t jl = ru32(b + 12);
    if (ru32(b + 16) != 0x4E4F534Au || 20 + jl > n) { fail("Corrupt GLB"); return 0; }
    Glb G;
    memset(&G, 0, sizeof G);
    G.sc = s;
    const char *js = (const char *)b + 20;
    size_t off = 20 + jl;
    while (off + 8 <= n) {
        size_t cl = ru32(b + off);
        if (ru32(b + off + 4) == 0x004E4942u && off + 8 + cl <= n) { G.bin = b + off + 8; G.binlen = cl; break; }
        off += 8 + cl + ((4 - (cl & 3)) & 3);
    }
    if (mem_has(js, jl, "KHR_draco_mesh_compression") || mem_has(js, jl, "EXT_meshopt_compression") ||
        mem_has(js, jl, "KHR_meshopt_compression")) { fail("Compressed GLB (Draco/meshopt) is not supported"); return 0; }
    if (!G.bin) { fail("GLB has no binary data"); return 0; }
    G.J.s = js;
    int p = 0, root = jval(&G.J, &p, (int)jl, 0);
    if (root < 0 || G.J.t[root].type != 0) { free(G.J.t); fail("Corrupt GLB JSON"); return 0; }
    G.acc = jindex(&G.J, jget(&G.J, root, "accessors"), &G.nacc);
    G.bv  = jindex(&G.J, jget(&G.J, root, "bufferViews"), &G.nbv);
    G.mat = jindex(&G.J, jget(&G.J, root, "materials"), &G.nmat);
    G.msh = jindex(&G.J, jget(&G.J, root, "meshes"), &G.nmsh);
    G.nod = jindex(&G.J, jget(&G.J, root, "nodes"), &G.nnod);
    mat4 I = mat4_identity();
    int scenes = jget(&G.J, root, "scenes");
    int si = (int)jnum(&G.J, jget(&G.J, root, "scene"), 0);
    int sn = jget(&G.J, jat(&G.J, scenes, si), "nodes");
    if (sn >= 0 && jcount(&G.J, sn) > 0) {
        for (int i = 0; i < jcount(&G.J, sn) && !g_err; i++) glb_node(&G, (int)jnum(&G.J, jat(&G.J, sn, i), -1), &I, 0);
    } else if (G.nnod > 0) {
        uint8_t *child = (uint8_t *)calloc((size_t)G.nnod, 1);
        if (child) {
            for (int i = 0; i < G.nnod; i++) {
                int ch = jget(&G.J, G.nod[i], "children");
                for (int k = 0; k < jcount(&G.J, ch); k++) {
                    int c = (int)jnum(&G.J, jat(&G.J, ch, k), -1);
                    if (c >= 0 && c < G.nnod) child[c] = 1;
                }
            }
            for (int i = 0; i < G.nnod && !g_err; i++) if (!child[i]) glb_node(&G, i, &I, 0);
            free(child);
        }
    } else {
        for (int i = 0; i < G.nmsh && !g_err; i++) { /* meshes without nodes */
            int prims = jget(&G.J, G.msh[i], "primitives");
            for (int k = 0; k < jcount(&G.J, prims) && !g_err; k++) glb_prim(&G, jat(&G.J, prims, k), &I, "Mesh");
        }
    }
    free(G.J.t); free(G.acc); free(G.bv); free(G.mat); free(G.msh); free(G.nod);
    if (!g_added && !g_err) fail("GLB contains no triangle meshes");
    return !g_err;
}

/* ---------------- FBX (binary + ASCII share one flat node/property tree) ---------------- */
typedef struct { int name, nlen, parent, p0, np, sub; } FNode;     /* sub = index after last descendant */
typedef struct {
    char t;            /* 'S' string, 'I' integer, 'D' double, 'A' array */
    char et;           /* array element type: d f i l b (binary) or 'A' (ASCII text) */
    int  off, len;     /* S: text; A: data offset and element count */
    int  enc, clen;    /* A: encoding (0 raw, 1 zlib) and stored byte length */
    long long iv;
    double dv;
} FProp;
typedef struct {
    const uint8_t *b; size_t n;
    FNode *nd; int nn, capn;
    FProp *pr; int np, capp;
    int ver;
} Fbx;

static int fb_node(Fbx *F, size_t name, size_t nlen, int parent) {
    if (F->nn >= F->capn) {
        int nc = F->capn ? F->capn * 2 : 1024;
        FNode *p = (FNode *)realloc(F->nd, (size_t)nc * sizeof(FNode));
        if (!p) return -1;
        F->nd = p; F->capn = nc;
    }
    FNode *x = &F->nd[F->nn];
    x->name = (int)name; x->nlen = (int)nlen; x->parent = parent; x->p0 = F->np; x->np = 0; x->sub = F->nn + 1;
    return F->nn++;
}

static FProp *fb_prop(Fbx *F) {
    if (F->np >= F->capp) {
        int nc = F->capp ? F->capp * 2 : 4096;
        FProp *p = (FProp *)realloc(F->pr, (size_t)nc * sizeof(FProp));
        if (!p) return NULL;
        F->pr = p; F->capp = nc;
    }
    FProp *x = &F->pr[F->np++];
    memset(x, 0, sizeof *x);
    return x;
}

static int fb_name_is(const Fbx *F, int ni, const char *s) {
    size_t n = strlen(s);
    return (size_t)F->nd[ni].nlen == n && memcmp(F->b + F->nd[ni].name, s, n) == 0;
}

static int fb_str_is(const Fbx *F, const FProp *p, const char *s) {
    size_t n = strlen(s);
    return p->t == 'S' && (size_t)p->len >= n && memcmp(F->b + p->off, s, n) == 0 && ((size_t)p->len == n || F->b[p->off + n] == 0);
}

static int fb_child(const Fbx *F, int ni, const char *name) {
    for (int j = ni + 1; j < F->nd[ni].sub; j++)
        if (F->nd[j].parent == ni && fb_name_is(F, j, name)) return j;
    return -1;
}

static const FProp *fb_p(const Fbx *F, int ni, int k) {
    return (ni >= 0 && k < F->nd[ni].np) ? &F->pr[F->nd[ni].p0 + k] : NULL;
}

static double fb_num(const FProp *p, double def) { return p && (p->t == 'I' || p->t == 'D') ? p->dv : def; }

/* ---- binary ---- */
static int fb_bin_nodes(Fbx *F, size_t pos, size_t end, int parent, int depth) {
    const size_t hs = F->ver >= 7500 ? 25 : 13;
    const uint8_t *b = F->b;
    while (pos + hs <= end) {
        uint64_t eo, np, pl;
        size_t nl;
        if (F->ver >= 7500) { eo = ru64(b + pos); np = ru64(b + pos + 8); pl = ru64(b + pos + 16); nl = b[pos + 24]; }
        else { eo = ru32(b + pos); np = ru32(b + pos + 4); pl = ru32(b + pos + 8); nl = b[pos + 12]; }
        if (eo == 0) return 1;
        if (eo > end || eo < pos + hs + nl || depth > 40) return 0;
        size_t pp = pos + hs + nl;
        if (pl > eo - pp || np > pl) return 0;
        int ni = fb_node(F, pos + hs, nl, parent);
        if (ni < 0) return 0;
        size_t q = pp, pend = pp + (size_t)pl;
        for (uint64_t k = 0; k < np; k++) {
            if (q >= pend) return 0;
            char t = (char)b[q++];
            FProp *p = fb_prop(F);
            if (!p) return 0;
            size_t need = 0;
            switch (t) {
            case 'Y': need = 2; break;
            case 'C': need = 1; break;
            case 'I': case 'F': need = 4; break;
            case 'D': case 'L': need = 8; break;
            case 'S': case 'R': need = 4; break;
            case 'f': case 'd': case 'i': case 'l': case 'b': need = 12; break;
            default: return 0;
            }
            if (q + need > pend) return 0;
            if (t == 'Y') { p->t = 'I'; p->iv = (int16_t)(b[q] | (b[q + 1] << 8)); p->dv = (double)p->iv; q += 2; }
            else if (t == 'C') { p->t = 'I'; p->iv = b[q] & 1; p->dv = (double)p->iv; q += 1; }
            else if (t == 'I') { p->t = 'I'; p->iv = (int32_t)ru32(b + q); p->dv = (double)p->iv; q += 4; }
            else if (t == 'F') { p->t = 'D'; p->dv = rf32(b + q); q += 4; }
            else if (t == 'D') { p->t = 'D'; p->dv = rf64(b + q); q += 8; }
            else if (t == 'L') { p->t = 'I'; p->iv = (long long)ru64(b + q); p->dv = (double)p->iv; q += 8; }
            else if (t == 'S' || t == 'R') {
                size_t len = ru32(b + q);
                q += 4;
                if (len > pend - q) return 0;
                p->t = 'S'; p->off = (int)q; p->len = (int)len;
                q += len;
            } else {
                size_t alen = ru32(b + q), enc = ru32(b + q + 4), clen = ru32(b + q + 8);
                static const char sz[] = { 'f', 4, 'd', 8, 'i', 4, 'l', 8, 'b', 1 };
                size_t es = 1;
                for (int z = 0; z < 10; z += 2) if (sz[z] == t) es = (size_t)sz[z + 1];
                size_t dsz = enc ? clen : alen * es;
                q += 12;
                if (enc > 1 || dsz > pend - q || alen > 0x7FFFFFFu) return 0;
                p->t = 'A'; p->et = t; p->off = (int)q; p->len = (int)alen; p->enc = (int)enc; p->clen = (int)dsz;
                q += dsz;
            }
            F->nd[ni].np++;
        }
        if (pend < eo && !fb_bin_nodes(F, pend, (size_t)eo, ni, depth + 1)) return 0;
        F->nd[ni].sub = F->nn;
        pos = (size_t)eo;
    }
    return 1;
}

/* ---- ASCII ---- */
static int fa_add_str(Fbx *F, int ni, size_t off, size_t len) {
    FProp *p = fb_prop(F);
    if (!p) return 0;
    p->t = 'S'; p->off = (int)off; p->len = (int)len;
    F->nd[ni].np++;
    return 1;
}

static int fa_nodes(Fbx *F, size_t *pp, int parent, int depth) {
    const uint8_t *b = F->b;
    const size_t n = F->n;
    size_t p = *pp;
    if (depth > 40) return 0;
    for (;;) {
        while (p < n) {
            uint8_t c = b[p];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') p++;
            else if (c == ';') { while (p < n && b[p] != '\n') p++; }
            else break;
        }
        if (p >= n) { *pp = p; return 1; }
        if (b[p] == '}') { *pp = p + 1; return 1; }
        size_t ns = p;
        while (p < n && b[p] != ':' && b[p] != '\n') p++;
        if (p >= n || b[p] != ':') { while (p < n && b[p] != '\n') p++; continue; }
        size_t ne = p++;
        while (ne > ns && (b[ne - 1] == ' ' || b[ne - 1] == '\t')) ne--;
        int ni = fb_node(F, ns, ne - ns, parent);
        if (ni < 0) return 0;
        F->nd[ni].p0 = F->np;
        long arrN = -1;
        for (;;) {
            while (p < n && (b[p] == ' ' || b[p] == '\t')) p++;
            if (p >= n || b[p] == '\n' || b[p] == '\r' || b[p] == '{') break;
            if (b[p] == ',') { p++; continue; }
            if (b[p] == ';') { while (p < n && b[p] != '\n') p++; break; }
            if (b[p] == '"') {
                size_t s = ++p;
                while (p < n && b[p] != '"' && b[p] != '\n') p++;
                if (!fa_add_str(F, ni, s, p - s)) return 0;
                if (p < n && b[p] == '"') p++;
            } else if (b[p] == '*') {
                char *e;
                p++;
                arrN = strtol((const char *)b + p, &e, 10);
                p = (size_t)((const uint8_t *)e - b);
            } else if (isdigit(b[p]) || b[p] == '-' || b[p] == '+' || b[p] == '.') {
                char *e;
                size_t s = p;
                FProp *pr = fb_prop(F);
                if (!pr) return 0;
                pr->dv = strtod((const char *)b + p, &e);
                p = (size_t)((const uint8_t *)e - b);
                if (p == s) { p++; F->np--; continue; }
                int isint = 1;
                for (size_t k = s; k < p; k++) if (b[k] == '.' || b[k] == 'e' || b[k] == 'E') isint = 0;
                pr->t = isint ? 'I' : 'D';
                if (isint) pr->iv = strtoll((const char *)b + s, NULL, 10);
                F->nd[ni].np++;
            } else {
                size_t s = p;
                while (p < n && b[p] != ',' && b[p] != ' ' && b[p] != '\t' && b[p] != '\n' && b[p] != '\r' && b[p] != '{') p++;
                if (!fa_add_str(F, ni, s, p - s)) return 0;
            }
        }
        while (p < n && (b[p] == ' ' || b[p] == '\t' || b[p] == '\r' || b[p] == '\n')) p++;
        if (p < n && b[p] == '{') {
            p++;
            size_t q = p;
            while (q < n && (b[q] == ' ' || b[q] == '\t' || b[q] == '\r' || b[q] == '\n')) q++;
            if (arrN >= 0 && q + 1 < n && b[q] == 'a' && b[q + 1] == ':') {
                size_t s = q + 2, e = s;
                while (e < n && b[e] != '}') e++;
                FProp *pr = fb_prop(F);
                if (!pr) return 0;
                pr->t = 'A'; pr->et = 'A'; pr->off = (int)s; pr->len = (int)(arrN > 0x7FFFFFF ? 0x7FFFFFF : arrN); pr->clen = (int)(e - s);
                F->nd[ni].np++;
                p = e < n ? e + 1 : e;
            } else {
                if (!fa_nodes(F, &p, ni, depth + 1)) return 0;
            }
        }
        F->nd[ni].sub = F->nn;
    }
}

/* ---- array decoding (returns malloc'd, count in *cnt) ---- */
static uint8_t *fb_raw(const Fbx *F, const FProp *p, size_t *es_out, int *cnt) {
    static const char sz[] = { 'f', 4, 'd', 8, 'i', 4, 'l', 8, 'b', 1 };
    size_t es = 1;
    for (int z = 0; z < 10; z += 2) if (sz[z] == p->et) es = (size_t)sz[z + 1];
    size_t total = (size_t)p->len * es;
    uint8_t *out = (uint8_t *)malloc(total ? total : 1);
    if (!out) return NULL;
    if (p->enc == 0) memcpy(out, F->b + p->off, total);
    else if (!zinflate(F->b + p->off, (size_t)p->clen, out, total)) { free(out); return NULL; }
    *es_out = es; *cnt = p->len;
    return out;
}

static double *fb_arr_d(const Fbx *F, const FProp *p, int *cnt) {
    if (!p || p->t != 'A') return NULL;
    double *o = (double *)malloc((size_t)(p->len > 0 ? p->len : 1) * sizeof(double));
    if (!o) return NULL;
    if (p->et == 'A') {
        const char *s = (const char *)F->b + p->off, *e = s + p->clen;
        int k = 0;
        while (k < p->len) {
            while (s < e && (*s == ' ' || *s == ',' || *s == '\n' || *s == '\r' || *s == '\t')) s++;
            if (s >= e) break;
            char *x;
            o[k] = strtod(s, &x);
            if (x == s) break;
            s = x; k++;
        }
        *cnt = k;
        return o;
    }
    size_t es;
    int c;
    uint8_t *r = fb_raw(F, p, &es, &c);
    if (!r) { free(o); return NULL; }
    for (int i = 0; i < c; i++) {
        const uint8_t *q = r + (size_t)i * es;
        switch (p->et) {
        case 'f': o[i] = rf32(q); break;
        case 'd': o[i] = rf64(q); break;
        case 'i': o[i] = (int32_t)ru32(q); break;
        case 'l': o[i] = (double)(int64_t)ru64(q); break;
        default:  o[i] = q[0]; break;
        }
    }
    free(r);
    *cnt = c;
    return o;
}

/* ---- scene extraction ---- */
typedef struct { long long id; char name[24]; float T[3], R[3], PR[3], S[3]; } FModel;

static mat4 m_euler(float rx, float ry, float rz) { /* degrees, R = Rz*Ry*Rx */
    const float d = 0.01745329252f;
    float ca = cosf(rx * d), sa = sinf(rx * d), cb = cosf(ry * d), sb = sinf(ry * d), cc = cosf(rz * d), sc = sinf(rz * d);
    float R[9] = { cc * cb, cc * sb * sa - sc * ca, cc * sb * ca + sc * sa,
                   sc * cb, sc * sb * sa + cc * ca, sc * sb * ca - cc * sa,
                   -sb,     cb * sa,                cb * ca };
    mat4 m = mat4_identity();
    for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) m.m[c * 4 + r] = R[r * 3 + c];
    return m;
}

static mat4 fm_local(const FModel *m) {
    mat4 t = mat4_identity(), s = mat4_identity();
    for (int i = 0; i < 3; i++) { t.m[12 + i] = m->T[i]; s.m[i * 5] = m->S[i]; }
    return mat4_mul(t, mat4_mul(m_euler(m->PR[0], m->PR[1], m->PR[2]), mat4_mul(m_euler(m->R[0], m->R[1], m->R[2]), s)));
}

static void fb_name_copy(const Fbx *F, const FProp *p, char out[24]) {
    out[0] = 0;
    if (!p || p->t != 'S') return;
    const char *s = (const char *)F->b + p->off;
    int len = p->len, st = 0;
    for (int i = 0; i + 1 < len; i++) if (s[i] == ':' && s[i + 1] == ':') { st = i + 2; break; }
    int j = 0;
    for (int i = st; i < len && s[i] && j < 23; i++) out[j++] = s[i];
    out[j] = 0;
}

static int imp_fbx_tree(MapScene *s, Fbx *F) {
    int up = 1;
    double unit = 100.0;
    long long *cc = NULL, *cp = NULL;
    int ncon = 0;
    FModel *mod = NULL;
    int nmod = 0;
    /* settings, models, connections */
    int nm_cap = 0, nc_cap = 0;
    for (int i = 0; i < F->nn; i++) {
        if (fb_name_is(F, i, "P") && F->nd[i].np >= 5) {
            const FProp *k = fb_p(F, i, 0);
            if (fb_str_is(F, k, "UpAxis")) up = (int)fb_num(fb_p(F, i, 4), 1);
            else if (fb_str_is(F, k, "UnitScaleFactor")) { double u = fb_num(fb_p(F, i, 4), 100.0); if (u > 0) unit = u; }
        } else if (fb_name_is(F, i, "Model") && F->nd[i].np >= 2) {
            if (nmod >= nm_cap) {
                nm_cap = nm_cap ? nm_cap * 2 : 16;
                FModel *q = (FModel *)realloc(mod, (size_t)nm_cap * sizeof(FModel));
                if (!q) { fail("Out of memory"); goto done; }
                mod = q;
            }
            FModel *m = &mod[nmod++];
            memset(m, 0, sizeof *m);
            m->id = (long long)fb_num(fb_p(F, i, 0), 0);
            fb_name_copy(F, fb_p(F, i, 1), m->name);
            m->S[0] = m->S[1] = m->S[2] = 1.0f;
            int pr = fb_child(F, i, "Properties70");
            for (int j = pr + 1; pr >= 0 && j < F->nd[pr].sub; j++) {
                if (F->nd[j].parent != pr || !fb_name_is(F, j, "P") || F->nd[j].np < 7) continue;
                const FProp *k = fb_p(F, j, 0);
                float *dst = NULL;
                if (fb_str_is(F, k, "Lcl Translation")) dst = m->T;
                else if (fb_str_is(F, k, "Lcl Rotation")) dst = m->R;
                else if (fb_str_is(F, k, "Lcl Scaling")) dst = m->S;
                else if (fb_str_is(F, k, "PreRotation")) dst = m->PR;
                if (dst) for (int a = 0; a < 3; a++) dst[a] = (float)fb_num(fb_p(F, j, 4 + a), dst[a]);
            }
        } else if (fb_name_is(F, i, "Connections")) {
            for (int j = i + 1; j < F->nd[i].sub; j++) {
                if (F->nd[j].parent != i || !fb_name_is(F, j, "C") || F->nd[j].np < 3) continue;
                if (ncon >= nc_cap) {
                    nc_cap = nc_cap ? nc_cap * 2 : 64;
                    long long *a = (long long *)realloc(cc, (size_t)nc_cap * sizeof(long long));
                    if (a) cc = a;
                    long long *b = (long long *)realloc(cp, (size_t)nc_cap * sizeof(long long));
                    if (b) cp = b;
                    if (!a || !b) { fail("Out of memory"); goto done; }
                }
                cc[ncon] = (long long)fb_num(fb_p(F, j, 1), -1);
                cp[ncon] = (long long)fb_num(fb_p(F, j, 2), -1);
                ncon++;
            }
        }
    }
    {
        const float us = (float)(unit / 100.0);
        for (int i = 0; i < F->nn && !g_err; i++) {
            if (!fb_name_is(F, i, "Geometry") || F->nd[i].np < 3) continue;
            if (!fb_str_is(F, fb_p(F, i, 2), "Mesh")) continue;
            int vi = fb_child(F, i, "Vertices"), pi = fb_child(F, i, "PolygonVertexIndex");
            if (vi < 0 || pi < 0) continue;
            long long gid = (long long)fb_num(fb_p(F, i, 0), -1);
            char name[24];
            fb_name_copy(F, fb_p(F, i, 1), name);

            /* world matrix: geometry -> model -> parent models */
            mat4 W = mat4_identity();
            long long cur = gid;
            int chain[32], nch = 0;
            for (int depth = 0; depth < 32; depth++) {
                int found = -1;
                for (int c = 0; c < ncon && found < 0; c++) {
                    if (cc[c] != cur) continue;
                    for (int m = 0; m < nmod; m++) if (mod[m].id == cp[c]) { found = m; break; }
                }
                if (found < 0) break;
                chain[nch++] = found;
                cur = mod[found].id;
            }
            if (nch > 0 && !name[0]) snprintf(name, sizeof name, "%s", mod[chain[0]].name);
            for (int c = nch - 1; c >= 0; c--) W = mat4_mul(W, fm_local(&mod[chain[c]]));

            int nvd = 0, nid = 0;
            double *vd = fb_arr_d(F, fb_p(F, vi, 0), &nvd);
            double *id = fb_arr_d(F, fb_p(F, pi, 0), &nid);
            if (!vd || !id || nvd < 9 || nid < 3) { free(vd); free(id); continue; }
            int nv = nvd / 3;
            const float *m = W.m;
            const int flip = m_det3(&W) < 0.0f;
            float *pv = (float *)malloc((size_t)nv * 3 * sizeof(float));
            if (!pv) { free(vd); free(id); fail("Out of memory"); break; }
            for (int v = 0; v < nv; v++) {
                float x = (float)vd[v * 3], y = (float)vd[v * 3 + 1], z = (float)vd[v * 3 + 2];
                float X = (m[0] * x + m[4] * y + m[8] * z + m[12]) * us;
                float Y = (m[1] * x + m[5] * y + m[9] * z + m[13]) * us;
                float Z = (m[2] * x + m[6] * y + m[10] * z + m[14]) * us;
                if (up == 2) { pv[v * 3] = X; pv[v * 3 + 1] = Y; pv[v * 3 + 2] = Z; }
                else { pv[v * 3] = X; pv[v * 3 + 1] = -Z; pv[v * 3 + 2] = Y; }
            }
            free(vd);
            Raw raw = { 0 };
            int poly[64], pc = 0, ok = 1;
            for (int k = 0; k < nid && ok; k++) {
                long long ix = (long long)id[k];
                int end = ix < 0;
                if (end) ix = -ix - 1;
                if (ix < 0 || ix >= nv) { pc = 0; continue; }
                if (pc < 64) poly[pc++] = (int)ix;
                if (!end) continue;
                if (pc == 3) ok = raw_face(&raw, pv + poly[0] * 3, pv + poly[1] * 3, pv + poly[2] * 3, NULL, flip);
                else if (pc == 4) ok = raw_face(&raw, pv + poly[0] * 3, pv + poly[1] * 3, pv + poly[2] * 3, pv + poly[3] * 3, flip);
                else for (int t = 1; t + 1 < pc && ok; t++)
                    ok = raw_face(&raw, pv + poly[0] * 3, pv + poly[t] * 3, pv + poly[t + 1] * 3, NULL, flip);
                pc = 0;
            }
            free(pv); free(id);
            if (ok && !g_err) ok = raw_to_block(&raw, s, name[0] ? name : "Mesh", kDefCol) >= 0;
            raw_free(&raw);
        }
    }
done:
    free(mod); free(cc); free(cp);
    if (!g_added && !g_err) fail("FBX contains no polygon meshes");
    return !g_err;
}

static int imp_fbx(MapScene *s, const uint8_t *b, size_t n, int binary) {
    Fbx F;
    memset(&F, 0, sizeof F);
    F.b = b; F.n = n;
    int ok;
    if (binary) {
        F.ver = (int)ru32(b + 23);
        ok = fb_bin_nodes(&F, 27, n, -1, 0);
    } else {
        size_t pos = 0;
        ok = fa_nodes(&F, &pos, -1, 0);
    }
    if (!ok) fail("Corrupt FBX file");
    int r = ok && imp_fbx_tree(s, &F);
    free(F.nd); free(F.pr);
    return r && !g_err;
}

/* ---------------- entry point ---------------- */
int import_file(MapScene *s, const char *path, char *msg, int cap) {
    size_t n = 0;
    g_err = NULL; g_added = 0;
    g_first = s->n;
    uint8_t *b = read_file(path, &n);
    int ok = 0;
    if (b) {
        if (n >= 12 && memcmp(b, "glTF", 4) == 0) ok = imp_glb(s, b, n);
        else if (n >= 27 && memcmp(b, "Kaydara FBX Binary", 18) == 0) ok = imp_fbx(s, b, n, 1);
        else if (mem_has((const char *)b, n < 4096 ? n : 4096, "FBXHeaderExtension") || memcmp(b, "; FBX", 5) == 0) ok = imp_fbx(s, b, n, 0);
        else if (stl_is_binary(b, n) || (n > 6 && memcmp(b, "solid", 5) == 0 && mem_has((const char *)b, n < 4096 ? n : 4096, "facet"))) ok = imp_stl(s, b, n);
        else if (n >= 4 && ru32(b) == 0x50414D4Du) fail("That is a project file: use Load Project");
        else ok = imp_obj(s, b, n);
        free(b);
    }
    if (!ok || g_err || g_added <= 0) {
        /* roll back anything partially added */
        while (s->n > g_first) scene_remove(s, s->n - 1);
        snprintf(msg, (size_t)cap, "Import failed: %s", g_err ? g_err : "no usable geometry (supports GLB, FBX, OBJ, STL)");
        return 0;
    }
    float fac = finish_scene(s);
    int total = g_added;
    if (fac != 1.0f) snprintf(msg, (size_t)cap, "Imported %d block%s (auto-scaled x%g)", total, total == 1 ? "" : "s", (double)fac);
    else snprintf(msg, (size_t)cap, "Imported %d block%s", total, total == 1 ? "" : "s");
    return total;
}
