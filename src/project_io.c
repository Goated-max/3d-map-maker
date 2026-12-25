#include "project_io.h"
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#endif
#ifdef __ANDROID__
#include <jni.h>
#include <SDL.h>
#endif

#define CK(x) do { if (!(x)) return 0; } while (0)

#define PROJ_MAGIC      0x50414D4Du /* bytes "MMAP" */
#define PROJ_VER        1u
#define PROJ_MAX_BLOCKS 8192
#define PROJ_MAX_VERTS  200000
#define PROJ_MAX_FACES  200000
#define PROJ_MAX_FILE   (64u * 1024u * 1024u)
#define NAME_LEN        24

typedef char name_len_check[(sizeof(((MapBlock *)0)->name) == NAME_LEN) ? 1 : -1];

/* ---------------- byte buffer (little-endian) ---------------- */
typedef struct { uint8_t *d; size_t n, cap; } Buf;

static int buf_put(Buf *b, const void *s, size_t c) {
    if (b->n + c > b->cap) {
        size_t nc = b->cap ? b->cap : 4096;
        while (nc < b->n + c) nc *= 2;
        uint8_t *p = (uint8_t *)realloc(b->d, nc);
        if (!p) return 0;
        b->d = p; b->cap = nc;
    }
    memcpy(b->d + b->n, s, c);
    b->n += c;
    return 1;
}

static int put_u32(Buf *b, uint32_t v) {
    uint8_t t[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    return buf_put(b, t, 4);
}

static int put_f32(Buf *b, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return put_u32(b, u);
}

/* ---------------- serialize ---------------- */
static int blk_mesh(const MapScene *s, int i) {
    int mi = s->d[i].mesh;
    return (mi >= 0 && mi < s->nm && s->m[mi].v) ? mi : -1;
}

static int serialize_body(const MapScene *s, Buf *o, const int *map, const int *inv, int nm) {
    CK(put_u32(o, PROJ_MAGIC));
    CK(put_u32(o, PROJ_VER));
    CK(put_u32(o, (uint32_t)s->n));
    CK(put_u32(o, (uint32_t)nm));
    for (int i = 0; i < s->n; i++) {
        const MapBlock *b = &s->d[i];
        const float *arr[4] = { b->pos, b->rot, b->scale, b->color };
        int src = blk_mesh(s, i);
        int mi = src >= 0 ? map[src] : -1;
        char nm_buf[NAME_LEN];
        CK(put_u32(o, (uint32_t)b->type));
        for (int q = 0; q < 4; q++)
            for (int a = 0; a < 3; a++) CK(put_f32(o, arr[q][a]));
        CK(put_u32(o, b->visible ? 1u : 0u));
        CK(put_u32(o, (uint32_t)mi));
        memset(nm_buf, 0, sizeof nm_buf);
        strncpy(nm_buf, b->name, NAME_LEN - 1);
        CK(buf_put(o, nm_buf, NAME_LEN));
    }
    for (int j = 0; j < nm; j++) {
        const EditableMesh *m = &s->m[inv[j]];
        CK(put_u32(o, (uint32_t)m->nv));
        CK(put_u32(o, (uint32_t)m->nf));
        for (int a = 0; a < m->nv * 3; a++) CK(put_f32(o, m->v[a]));
        for (int a = 0; a < m->nf * 4; a++) CK(put_u32(o, (uint32_t)m->f[a]));
    }
    return 1;
}

/* Linked instances share one mesh record in the file. */
static int serialize(const MapScene *s, Buf *o) {
    int nm = 0, ok;
    int *map = NULL, *inv = NULL;
    if (s->nm > 0) {
        map = (int *)malloc((size_t)s->nm * 2 * sizeof(int));
        if (!map) return 0;
        inv = map + s->nm;
        for (int i = 0; i < s->nm; i++) map[i] = -1;
    }
    for (int i = 0; i < s->n; i++) {
        int mi = blk_mesh(s, i);
        if (mi >= 0 && map[mi] < 0) { map[mi] = nm; inv[nm++] = mi; }
    }
    ok = serialize_body(s, o, map, inv, nm);
    free(map);
    return ok;
}

/* ---------------- parse ---------------- */
typedef struct { const uint8_t *d; size_t n, p; int bad; } Rd;

static uint32_t rd_u32(Rd *r) {
    if (r->bad || r->n - r->p < 4) { r->bad = 1; return 0; }
    const uint8_t *q = r->d + r->p;
    r->p += 4;
    return (uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24);
}

static int32_t rd_i32(Rd *r) { return (int32_t)rd_u32(r); }

static float rd_f32(Rd *r) {
    uint32_t u = rd_u32(r);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static void rd_bytes(Rd *r, void *dst, size_t c) {
    if (r->bad || r->n - r->p < c) { r->bad = 1; return; }
    memcpy(dst, r->d + r->p, c);
    r->p += c;
}

static int mesh_alloc(EditableMesh *m, int nv, int nf) {
    int cv = nv > 8 ? nv : 8, cf = nf > 8 ? nf : 8;
    emesh_init(m);
    m->v  = (float *)malloc((size_t)cv * 3 * sizeof(float));
    m->vs = (uint8_t *)calloc((size_t)cv, 1);
    m->f  = (int *)malloc((size_t)cf * 4 * sizeof(int));
    m->fs = (uint8_t *)calloc((size_t)cf, 1);
    if (!m->v || !m->vs || !m->f || !m->fs) { emesh_free(m); return 0; }
    m->capv = cv; m->capf = cf; m->nv = nv; m->nf = nf;
    return 1;
}

/* Fills t (zeroed by caller). On failure the caller frees t with scene_free. */
static int parse(MapScene *t, const uint8_t *data, size_t n) {
    Rd r;
    r.d = data; r.n = n; r.p = 0; r.bad = 0;
    if (rd_u32(&r) != PROJ_MAGIC || rd_u32(&r) != PROJ_VER) return 0;
    uint32_t nb = rd_u32(&r), nm = rd_u32(&r);
    if (r.bad || nb > PROJ_MAX_BLOCKS || nm > nb) return 0;
    if (nb) {
        t->d = (MapBlock *)malloc((size_t)nb * sizeof(MapBlock));
        if (!t->d) return 0;
        t->cap = (int)nb;
    }
    if (nm) {
        t->m = (EditableMesh *)calloc((size_t)nm, sizeof(EditableMesh));
        if (!t->m) return 0;
        t->capm = t->nm = (int)nm;
    }

    for (uint32_t i = 0; i < nb; i++) {
        MapBlock *b = &t->d[i];
        float *arr[4];
        memset(b, 0, sizeof *b);
        arr[0] = b->pos; arr[1] = b->rot; arr[2] = b->scale; arr[3] = b->color;
        int32_t type = rd_i32(&r);
        if (type < 0 || type >= BLK_COUNT) goto fail;
        b->type = type;
        for (int q = 0; q < 4; q++)
            for (int a = 0; a < 3; a++) {
                float v = rd_f32(&r);
                if (!isfinite(v)) goto fail;
                arr[q][a] = v;
            }
        for (int a = 0; a < 3; a++) {
            if (b->scale[a] < 0.01f) b->scale[a] = 0.01f;
            if (b->color[a] < 0.0f) b->color[a] = 0.0f;
            if (b->color[a] > 1.0f) b->color[a] = 1.0f;
        }
        b->visible = rd_u32(&r) ? 1 : 0;
        int32_t mi = rd_i32(&r);
        if (mi < -1 || mi >= (int32_t)nm) goto fail;
        b->mesh = mi;
        rd_bytes(&r, b->name, NAME_LEN);
        b->name[NAME_LEN - 1] = 0;
        if (r.bad) goto fail;
        t->n = (int)i + 1;
    }

    for (uint32_t j = 0; j < nm; j++) {
        int32_t nv = rd_i32(&r), nf = rd_i32(&r);
        if (r.bad || nv < 1 || nv > PROJ_MAX_VERTS || nf < 1 || nf > PROJ_MAX_FACES) goto fail;
        if ((size_t)nv * 12u + (size_t)nf * 16u > r.n - r.p) goto fail;
        EditableMesh *m = &t->m[j];
        if (!mesh_alloc(m, nv, nf)) goto fail;
        for (int a = 0; a < nv * 3; a++) {
            m->v[a] = rd_f32(&r);
            if (!isfinite(m->v[a])) goto fail;
        }
        for (int a = 0; a < nf * 4; a++) m->f[a] = rd_i32(&r);
        if (r.bad) goto fail;
        for (int f = 0; f < nf; f++) {
            const int *fv = m->f + f * 4;
            for (int k = 0; k < 3; k++) if (fv[k] < 0 || fv[k] >= nv) goto fail;
            if (fv[3] != -1 && (fv[3] < 0 || fv[3] >= nv)) goto fail;
        }
        emesh_rebuild_edges(m);
    }
    return !r.bad;
fail:
    return 0;
}

int project_load_file(MapScene *s, const char *path, char *msg, int cap) {
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(msg, (size_t)cap, "Cannot open %s", path); return 0; }
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0) sz = ftell(f);
    if (sz < 16 || (unsigned long)sz > PROJ_MAX_FILE || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        snprintf(msg, (size_t)cap, "Not a valid .map file");
        return 0;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        snprintf(msg, (size_t)cap, "Could not read file");
        return 0;
    }
    fclose(f);
    MapScene t;
    memset(&t, 0, sizeof t);
    int ok = parse(&t, buf, (size_t)sz);
    free(buf);
    if (!ok) {
        scene_free(&t);
        snprintf(msg, (size_t)cap, "Invalid or corrupt .map file");
        return 0;
    }
    scene_free(s);
    *s = t;
    snprintf(msg, (size_t)cap, "Loaded %d block%s", s->n, s->n == 1 ? "" : "s");
    return 1;
}

/* ---------------- delivery: SAF picker (Android) with file fallback ---------------- */
static volatile int g_open_seq = 0;
static char g_open_path[640];

#ifdef __ANDROID__
JNIEXPORT void JNICALL Java_com_lowpoly_mesh_MainActivity_nativeOpenResult(JNIEnv *env, jclass cls, jstring path) {
    (void)cls;
    const char *s = path ? (*env)->GetStringUTFChars(env, path, NULL) : NULL;
    snprintf(g_open_path, sizeof g_open_path, "%s", s ? s : "");
    if (s) (*env)->ReleaseStringUTFChars(env, path, s);
    g_open_seq++;
}

static unsigned g_tmp_id = 0;

static int saf_request(const char *name, const Buf *b) {
    const char *dir = SDL_AndroidGetInternalStoragePath();
    if (!dir) return 0;
    char path[640];
    snprintf(path, sizeof path, "%s/proj_%u.tmp", dir, ++g_tmp_id);
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t w = fwrite(b->d, 1, b->n, f);
    fclose(f);
    if (w != b->n) { remove(path); return 0; }
    JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject act = (jobject)SDL_AndroidGetActivity();
    if (!env || !act) { remove(path); return 0; }
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID mid = (*env)->GetMethodID(env, cls, "requestSave",
                                        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    if (!mid) {
        (*env)->ExceptionClear(env);
        (*env)->DeleteLocalRef(env, cls);
        (*env)->DeleteLocalRef(env, act);
        remove(path);
        return 0;
    }
    jstring jn = (*env)->NewStringUTF(env, name);
    jstring jm = (*env)->NewStringUTF(env, "application/octet-stream");
    jstring jp = (*env)->NewStringUTF(env, path);
    (*env)->CallVoidMethod(env, act, mid, jn, jm, jp);
    (*env)->DeleteLocalRef(env, jn);
    (*env)->DeleteLocalRef(env, jm);
    (*env)->DeleteLocalRef(env, jp);
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    return 1;
}
#endif

static int write_fallback(const char *name, const Buf *b, char *path, int cap) {
    FILE *f = NULL;
#ifdef __ANDROID__
    snprintf(path, (size_t)cap, "/storage/emulated/0/Download/%s", name);
    f = fopen(path, "wb");
    if (!f) {
        const char *ext = SDL_AndroidGetExternalStoragePath();
        snprintf(path, (size_t)cap, "%s/%s", ext ? ext : ".", name);
        f = fopen(path, "wb");
    }
#else
    snprintf(path, (size_t)cap, "./%s", name);
    f = fopen(path, "wb");
#endif
    if (!f) return 0;
    size_t w = fwrite(b->d, 1, b->n, f);
    fclose(f);
    return w == b->n;
}

/* 0 fail, 1 saved to path, 2 picker pending */
static int deliver(const char *name, const Buf *b, char *path, int cap) {
#ifdef __ANDROID__
    if (saf_request(name, b)) return 2;
#endif
    return write_fallback(name, b, path, cap) ? 1 : 0;
}

static void clean_name(const char *in, char *out, int cap) {
    int j = 0;
    for (int i = 0; in && in[i] && j < cap - 1; i++) {
        unsigned char c = (unsigned char)in[i];
        out[j++] = (isalnum(c) || c == '_' || c == '-') ? (char)c : '_';
    }
    out[j] = 0;
    if (j == 0) snprintf(out, (size_t)cap, "map");
}

int project_save(const MapScene *s, const char *name, char *msg, int cap) {
    char base[64], fname[96], path[640];
    Buf b = { 0 };
    clean_name(name, base, sizeof base);
    snprintf(fname, sizeof fname, "%s.map", base);
    if (!serialize(s, &b)) {
        free(b.d);
        snprintf(msg, (size_t)cap, "Save failed (out of memory)");
        return 0;
    }
    int r = deliver(fname, &b, path, sizeof path);
    free(b.d);
    if (r == 2) snprintf(msg, (size_t)cap, "Choose where to save %s", fname);
    else if (r == 1) snprintf(msg, (size_t)cap, "Saved %s", path);
    else snprintf(msg, (size_t)cap, "Could not save %s", fname);
    return r;
}

int project_request_open(void) {
#ifdef __ANDROID__
    JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject act = (jobject)SDL_AndroidGetActivity();
    int ok = 0;
    if (!env || !act) return 0;
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID mid = (*env)->GetMethodID(env, cls, "requestOpen", "()V");
    if (mid) {
        (*env)->CallVoidMethod(env, act, mid);
        ok = 1;
    } else {
        (*env)->ExceptionClear(env);
    }
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    return ok;
#elif defined(_WIN32)
    char file[MAX_PATH] = "", dir[MAX_PATH], tmp[MAX_PATH + 32];
    OPENFILENAMEA o;
    memset(&o, 0, sizeof o);
    o.lStructSize = sizeof o;
    o.lpstrFilter = "3D files\0*.map;*.glb;*.fbx;*.obj;*.stl\0All files\0*.*\0";
    o.lpstrFile = file;
    o.nMaxFile = sizeof file;
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    g_open_path[0] = 0;
    /* hand back a temp copy: the caller deletes the path it receives */
    if (GetOpenFileNameA(&o) && GetTempPathA(sizeof dir, dir)) {
        snprintf(tmp, sizeof tmp, "%smesh_open.tmp", dir);
        if (CopyFileA(file, tmp, FALSE)) snprintf(g_open_path, sizeof g_open_path, "%s", tmp);
    }
    g_open_seq++;
    return 1;
#else
    return 0;
#endif
}

int project_poll_open(char *path, int cap) {
    static int seen = 0;
    if (g_open_seq == seen) return 0;
    seen = g_open_seq;
    if (!g_open_path[0]) return 2;
    snprintf(path, (size_t)cap, "%s", g_open_path);
    return 1;
}

void project_fallback_path(const char *name, char *path, int cap) {
    char base[64];
    clean_name(name, base, sizeof base);
#ifdef __ANDROID__
    snprintf(path, (size_t)cap, "/storage/emulated/0/Download/%s.map", base);
#else
    snprintf(path, (size_t)cap, "./%s.map", base);
#endif
}
