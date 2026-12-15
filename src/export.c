#include "export.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ANDROID__
#include <jni.h>
#include <SDL.h>
#endif

#define CK(x) do { if (!(x)) return 0; } while (0)

/* ---------------- byte buffer ---------------- */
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

static int buf_fmt(Buf *b, const char *fmt, ...) {
    char t[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof t) return 0;
    return buf_put(b, t, (size_t)n);
}

static int put_u32(Buf *b, uint32_t v) {
    uint8_t t[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    return buf_put(b, t, 4);
}

static int put_u16(Buf *b, uint16_t v) {
    uint8_t t[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    return buf_put(b, t, 2);
}

static int put_f32(Buf *b, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return put_u32(b, u);
}

/* ---------------- triangle soup (world space, flat normals) ---------------- */
typedef struct { float *d; int n, cap; } FA;
typedef struct { int first, count, mat; char name[48]; float mn[3], mx[3]; } Obj;
typedef struct {
    FA p, n;                 /* 3 floats / vertex */
    Obj *o; int no, capo;
    float mat[64][3]; int nmat;
    int up_y;
    float sc;
} Soup;

static int fa_push(FA *a, const float *s, int c) {
    if (a->n + c > a->cap) {
        int nc = a->cap ? a->cap : 3072;
        while (nc < a->n + c) nc *= 2;
        float *p = (float *)realloc(a->d, (size_t)nc * sizeof(float));
        if (!p) return 0;
        a->d = p; a->cap = nc;
    }
    memcpy(a->d + a->n, s, (size_t)c * sizeof(float));
    a->n += c;
    return 1;
}

static void soup_free(Soup *s) { free(s->p.d); free(s->n.d); free(s->o); memset(s, 0, sizeof *s); }

static void cv(const Soup *s, const float *in, float *out) {
    if (s->up_y) { out[0] = in[0]; out[1] = in[2]; out[2] = -in[1]; }
    else { out[0] = in[0]; out[1] = in[1]; out[2] = in[2]; }
}

static int soup_mat(Soup *s, const float *c) {
    for (int i = 0; i < s->nmat; i++)
        if (s->mat[i][0] == c[0] && s->mat[i][1] == c[1] && s->mat[i][2] == c[2]) return i;
    if (s->nmat >= 64) return 63;
    memcpy(s->mat[s->nmat], c, 3 * sizeof(float));
    return s->nmat++;
}

static int soup_obj(Soup *s, const MapBlock *b, int bi) {
    if (s->no >= s->capo) {
        int nc = s->capo ? s->capo * 2 : 64;
        Obj *p = (Obj *)realloc(s->o, (size_t)nc * sizeof(Obj));
        if (!p) return -1;
        s->o = p; s->capo = nc;
    }
    Obj *o = &s->o[s->no];
    memset(o, 0, sizeof *o);
    snprintf(o->name, sizeof o->name, "%s_%d", block_type_name(b->type), bi);
    o->mat = soup_mat(s, b->color);
    o->first = s->p.n / 3;
    for (int a = 0; a < 3; a++) { o->mn[a] = 1e30f; o->mx[a] = -1e30f; }
    return s->no++;
}

static int soup_tri(Soup *s, int oi, const float *a, const float *b, const float *c) {
    float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
    float w[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
    float n[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] };
    float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (l > 1e-12f) { n[0] /= l; n[1] /= l; n[2] /= l; } else { n[0] = 0; n[1] = 0; n[2] = 1; }
    float cn[3];
    cv(s, n, cn);
    const float *src[3] = { a, b, c };
    for (int k = 0; k < 3; k++) {
        float p[3];
        cv(s, src[k], p);
        p[0] *= s->sc; p[1] *= s->sc; p[2] *= s->sc;
        if (!fa_push(&s->p, p, 3) || !fa_push(&s->n, cn, 3)) return 0;
        Obj *o = &s->o[oi];
        for (int q = 0; q < 3; q++) {
            if (p[q] < o->mn[q]) o->mn[q] = p[q];
            if (p[q] > o->mx[q]) o->mx[q] = p[q];
        }
    }
    s->o[oi].count += 3;
    return 1;
}

static int soup_build(const MapScene *sc, int up_y, float scale, Soup *s) {
    memset(s, 0, sizeof *s);
    s->up_y = up_y;
    s->sc = scale;
    int nvf = 0, ni = 0;
    const float *V = prim_verts(&nvf);
    const uint16_t *I = prim_indices(&ni);
    if (!V || !I) return 0;
    for (int bi = 0; bi < sc->n; bi++) {
        const MapBlock *b = &sc->d[bi];
        Xf x;
        block_xf(b, &x);
        int oi = soup_obj(s, b, bi);
        if (oi < 0) { soup_free(s); return 0; }
        if (b->mesh >= 0 && b->mesh < sc->nm && sc->m[b->mesh].v) {
            const EditableMesh *m = &sc->m[b->mesh];
            float *w = (float *)malloc((size_t)(m->nv > 0 ? m->nv : 1) * 3 * sizeof(float));
            if (!w) { soup_free(s); return 0; }
            for (int i = 0; i < m->nv; i++) xf_apply(&x, m->v + i * 3, w + i * 3);
            for (int f = 0; f < m->nf; f++) {
                const int *fv = m->f + f * 4;
                int n = fv[3] < 0 ? 3 : 4;
                for (int k = 1; k + 1 < n; k++)
                    if (!soup_tri(s, oi, w + fv[0] * 3, w + fv[k] * 3, w + fv[k + 1] * 3)) {
                        free(w); soup_free(s); return 0;
                    }
            }
            free(w);
        } else {
            int first, count;
            prim_tri_range(b->type, &first, &count);
            for (int k = first; k < first + count; k += 3) {
                float w[9];
                for (int j = 0; j < 3; j++) xf_apply(&x, V + I[k + j] * 6, w + j * 3);
                if (!soup_tri(s, oi, w, w + 3, w + 6)) { soup_free(s); return 0; }
            }
        }
        if (s->o[oi].count == 0) s->no--;
    }
    return s->no > 0;
}

/* ---------------- OBJ + MTL ---------------- */
static int write_obj(const Soup *s, const char *base, Buf *obj, Buf *mtl) {
    CK(buf_fmt(obj, "# Mesh map export (Y-up)\nmtllib %s.mtl\n", base));
    for (int i = 0; i < s->no; i++) {
        const Obj *o = &s->o[i];
        CK(buf_fmt(obj, "o %s\nusemtl Mat_%d\n", o->name, o->mat));
        for (int k = 0; k < o->count; k++) {
            const float *p = s->p.d + (o->first + k) * 3;
            CK(buf_fmt(obj, "v %.5f %.5f %.5f\n", p[0], p[1], p[2]));
        }
        for (int k = 0; k < o->count; k++) {
            const float *n = s->n.d + (o->first + k) * 3;
            CK(buf_fmt(obj, "vn %.4f %.4f %.4f\n", n[0], n[1], n[2]));
        }
        for (int t = 0; t < o->count / 3; t++) {
            int a = o->first + t * 3 + 1;
            CK(buf_fmt(obj, "f %d//%d %d//%d %d//%d\n", a, a, a + 1, a + 1, a + 2, a + 2));
        }
    }
    for (int m = 0; m < s->nmat; m++)
        CK(buf_fmt(mtl, "newmtl Mat_%d\nKd %.4f %.4f %.4f\nKa 0.2 0.2 0.2\nKs 0 0 0\nillum 1\n\n",
                   m, s->mat[m][0], s->mat[m][1], s->mat[m][2]));
    return 1;
}

/* ---------------- binary STL (Z-up) ---------------- */
static int write_stl(const Soup *s, Buf *b) {
    char hdr[80];
    memset(hdr, 0, sizeof hdr);
    snprintf(hdr, sizeof hdr, "Mesh map export");
    CK(buf_put(b, hdr, 80));
    CK(put_u32(b, (uint32_t)(s->p.n / 9)));
    for (int t = 0; t < s->p.n / 9; t++) {
        const float *n = s->n.d + t * 9, *p = s->p.d + t * 9;
        for (int k = 0; k < 3; k++) CK(put_f32(b, n[k]));
        for (int k = 0; k < 9; k++) CK(put_f32(b, p[k]));
        CK(put_u16(b, 0));
    }
    return 1;
}

/* ---------------- binary glTF 2.0 (root node -> child node + mesh per block, indexed) ---------------- */
static int write_glb(const Soup *s, Buf *out) {
    Buf js = { 0 };
    const int no = s->no;
    uint32_t bin = 0;
    for (int i = 0; i < no; i++) bin += (uint32_t)s->o[i].count * 28u;
    int bad = 0;

    bad = !buf_fmt(&js, "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Mesh\"},\"scene\":0,"
                        "\"scenes\":[{\"name\":\"Map\",\"nodes\":[0]}],"
                        "\"nodes\":[{\"name\":\"Map\",\"children\":[");
    for (int i = 0; i < no && !bad; i++) bad = !buf_fmt(&js, i ? ",%d" : "%d", i + 1);
    bad = bad || !buf_fmt(&js, "]}");
    for (int i = 0; i < no && !bad; i++)
        bad = !buf_fmt(&js, ",{\"name\":\"%s\",\"mesh\":%d}", s->o[i].name, i);

    bad = bad || !buf_fmt(&js, "],\"meshes\":[");
    for (int i = 0; i < no && !bad; i++)
        bad = !buf_fmt(&js, "%s{\"name\":\"%s\",\"primitives\":[{\"attributes\":{\"POSITION\":%d,\"NORMAL\":%d},"
                            "\"indices\":%d,\"material\":%d,\"mode\":4}]}",
                       i ? "," : "", s->o[i].name, 3 * i, 3 * i + 1, 3 * i + 2, s->o[i].mat);

    bad = bad || !buf_fmt(&js, "],\"materials\":[");
    for (int m = 0; m < s->nmat && !bad; m++)
        bad = !buf_fmt(&js, "%s{\"name\":\"Mat_%d\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[%.4f,%.4f,%.4f,1],"
                            "\"metallicFactor\":0,\"roughnessFactor\":0.9}}",
                       m ? "," : "", m, s->mat[m][0], s->mat[m][1], s->mat[m][2]);

    bad = bad || !buf_fmt(&js, "],\"accessors\":[");
    for (int i = 0; i < no && !bad; i++) {
        const Obj *o = &s->o[i];
        uint32_t n = (uint32_t)o->count;
        bad = !buf_fmt(&js, "%s{\"bufferView\":%d,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\","
                            "\"min\":[%.5f,%.5f,%.5f],\"max\":[%.5f,%.5f,%.5f]},"
                            "{\"bufferView\":%d,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\"},"
                            "{\"bufferView\":%d,\"componentType\":5125,\"count\":%u,\"type\":\"SCALAR\"}",
                       i ? "," : "", 3 * i, n, o->mn[0], o->mn[1], o->mn[2], o->mx[0], o->mx[1], o->mx[2],
                       3 * i + 1, n, 3 * i + 2, n);
    }

    bad = bad || !buf_fmt(&js, "],\"bufferViews\":[");
    uint32_t off = 0;
    for (int i = 0; i < no && !bad; i++) {
        uint32_t n = (uint32_t)s->o[i].count;
        bad = !buf_fmt(&js, "%s{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"byteStride\":12,\"target\":34962},"
                            "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"byteStride\":12,\"target\":34962},"
                            "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34963}",
                       i ? "," : "", off, n * 12u, off + n * 12u, n * 12u, off + n * 24u, n * 4u);
        off += n * 28u;
    }
    bad = bad || !buf_fmt(&js, "],\"buffers\":[{\"byteLength\":%u}]}", bin);
    while (!bad && (js.n % 4)) bad = !buf_put(&js, " ", 1);
    if (bad) { free(js.d); return 0; }

    uint32_t total = 12u + 8u + (uint32_t)js.n + 8u + bin;
    int ok = put_u32(out, 0x46546C67) && put_u32(out, 2) && put_u32(out, total) &&
             put_u32(out, (uint32_t)js.n) && put_u32(out, 0x4E4F534A) && buf_put(out, js.d, js.n) &&
             put_u32(out, bin) && put_u32(out, 0x004E4942);
    free(js.d);
    if (!ok) return 0;

    for (int i = 0; i < no; i++) {
        const Obj *o = &s->o[i];
        const float *p = s->p.d + o->first * 3, *nn = s->n.d + o->first * 3;
        for (int k = 0; k < o->count * 3; k++) CK(put_f32(out, p[k]));
        for (int k = 0; k < o->count * 3; k++) CK(put_f32(out, nn[k]));
        for (int k = 0; k < o->count; k++) CK(put_u32(out, (uint32_t)k));
    }
    return 1;
}

/* ---------------- ASCII FBX 7.4 ---------------- */
static int write_fbx(const Soup *s, Buf *b) {
    const int no = s->no, nm = s->nmat;
    CK(buf_fmt(b, "; FBX 7.4.0 project file\nFBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n"
                  "\tFBXVersion: 7400\n\tCreator: \"Mesh\"\n}\n"));
    CK(buf_fmt(b, "GlobalSettings:  {\n\tVersion: 1000\n\tProperties70:  {\n"
                  "\t\tP: \"UpAxis\", \"int\", \"Integer\", \"\",1\n"
                  "\t\tP: \"UpAxisSign\", \"int\", \"Integer\", \"\",1\n"
                  "\t\tP: \"FrontAxis\", \"int\", \"Integer\", \"\",2\n"
                  "\t\tP: \"FrontAxisSign\", \"int\", \"Integer\", \"\",1\n"
                  "\t\tP: \"CoordAxis\", \"int\", \"Integer\", \"\",0\n"
                  "\t\tP: \"CoordAxisSign\", \"int\", \"Integer\", \"\",1\n"
                  "\t\tP: \"UnitScaleFactor\", \"double\", \"Number\", \"\",100\n\t}\n}\n"));
    CK(buf_fmt(b, "Definitions:  {\n\tVersion: 100\n\tCount: %d\n"
                  "\tObjectType: \"Model\" {\n\t\tCount: %d\n\t}\n"
                  "\tObjectType: \"Geometry\" {\n\t\tCount: %d\n\t}\n"
                  "\tObjectType: \"Material\" {\n\t\tCount: %d\n\t}\n}\n", 2 * no + nm, no, no, nm));
    CK(buf_fmt(b, "Objects:  {\n"));
    for (int i = 0; i < no; i++) {
        const Obj *o = &s->o[i];
        int nv = o->count;
        CK(buf_fmt(b, "\tGeometry: %d, \"Geometry::%s\", \"Mesh\" {\n\t\tVertices: *%d {\n\t\t\ta: ",
                   100000 + i, o->name, nv * 3));
        for (int k = 0; k < nv; k++) {
            const float *p = s->p.d + (o->first + k) * 3;
            CK(buf_fmt(b, k ? ",%.5f,%.5f,%.5f" : "%.5f,%.5f,%.5f", p[0], p[1], p[2]));
        }
        CK(buf_fmt(b, "\n\t\t}\n\t\tPolygonVertexIndex: *%d {\n\t\t\ta: ", nv));
        for (int t = 0; t < nv / 3; t++)
            CK(buf_fmt(b, t ? ",%d,%d,%d" : "%d,%d,%d", t * 3, t * 3 + 1, -(t * 3 + 2) - 1));
        CK(buf_fmt(b, "\n\t\t}\n\t\tGeometryVersion: 124\n\t\tLayerElementNormal: 0 {\n\t\t\tVersion: 101\n"
                      "\t\t\tName: \"\"\n\t\t\tMappingInformationType: \"ByPolygonVertex\"\n"
                      "\t\t\tReferenceInformationType: \"Direct\"\n\t\t\tNormals: *%d {\n\t\t\t\ta: ", nv * 3));
        for (int k = 0; k < nv; k++) {
            const float *n = s->n.d + (o->first + k) * 3;
            CK(buf_fmt(b, k ? ",%.4f,%.4f,%.4f" : "%.4f,%.4f,%.4f", n[0], n[1], n[2]));
        }
        CK(buf_fmt(b, "\n\t\t\t}\n\t\t}\n\t\tLayerElementMaterial: 0 {\n\t\t\tVersion: 101\n\t\t\tName: \"\"\n"
                      "\t\t\tMappingInformationType: \"AllSame\"\n\t\t\tReferenceInformationType: \"IndexToDirect\"\n"
                      "\t\t\tMaterials: *1 {\n\t\t\t\ta: 0\n\t\t\t}\n\t\t}\n"
                      "\t\tLayer: 0 {\n\t\t\tVersion: 100\n"
                      "\t\t\tLayerElement:  {\n\t\t\t\tType: \"LayerElementNormal\"\n\t\t\t\tTypedIndex: 0\n\t\t\t}\n"
                      "\t\t\tLayerElement:  {\n\t\t\t\tType: \"LayerElementMaterial\"\n\t\t\t\tTypedIndex: 0\n\t\t\t}\n"
                      "\t\t}\n\t}\n"));
    }
    for (int i = 0; i < no; i++)
        CK(buf_fmt(b, "\tModel: %d, \"Model::%s\", \"Mesh\" {\n\t\tVersion: 232\n\t\tProperties70:  {\n\t\t}\n"
                      "\t\tShading: T\n\t\tCulling: \"CullingOff\"\n\t}\n", 200000 + i, s->o[i].name));
    for (int m = 0; m < nm; m++)
        CK(buf_fmt(b, "\tMaterial: %d, \"Material::Mat_%d\", \"\" {\n\t\tVersion: 102\n\t\tShadingModel: \"lambert\"\n"
                      "\t\tMultiLayer: 0\n\t\tProperties70:  {\n"
                      "\t\t\tP: \"DiffuseColor\", \"Color\", \"\", \"A\",%.4f,%.4f,%.4f\n\t\t}\n\t}\n",
                   300000 + m, m, s->mat[m][0], s->mat[m][1], s->mat[m][2]));
    CK(buf_fmt(b, "}\nConnections:  {\n"));
    for (int i = 0; i < no; i++)
        CK(buf_fmt(b, "\tC: \"OO\",%d,0\n\tC: \"OO\",%d,%d\n\tC: \"OO\",%d,%d\n",
                   200000 + i, 100000 + i, 200000 + i, 300000 + s->o[i].mat, 200000 + i));
    CK(buf_fmt(b, "}\n"));
    return 1;
}

/* ---------------- delivery: SAF picker (Android) with file fallback ---------------- */
static volatile int g_res_seq = 0, g_res_ok = 0;
static char g_res_name[256];
static unsigned g_tmp_id = 0;

#ifdef __ANDROID__
JNIEXPORT void JNICALL Java_com_lowpoly_mesh_MainActivity_nativeSaveResult(JNIEnv *env, jclass cls,
                                                                           jboolean ok, jstring name) {
    (void)cls;
    const char *s = name ? (*env)->GetStringUTFChars(env, name, NULL) : NULL;
    snprintf(g_res_name, sizeof g_res_name, "%s", s ? s : "");
    if (s) (*env)->ReleaseStringUTFChars(env, name, s);
    g_res_ok = ok ? 1 : 0;
    g_res_seq++;
}

static int saf_request(const char *name, const Buf *b) {
    const char *dir = SDL_AndroidGetInternalStoragePath();
    if (!dir) return 0;
    char path[640];
    snprintf(path, sizeof path, "%s/export_%u.tmp", dir, ++g_tmp_id);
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

int export_scene(const MapScene *sc, const char *name, int fmt, float scale, char *msg, int cap) {
    if (sc->n <= 0) { snprintf(msg, (size_t)cap, "Nothing to export"); return 0; }
    if (!(scale >= 0.001f)) scale = 0.001f;
    if (scale > 1000.0f) scale = 1000.0f;
    char base[64], fname[96], path[640];
    clean_name(name, base, sizeof base);
    Soup s;
    if (!soup_build(sc, fmt != EXP_STL, scale, &s)) { snprintf(msg, (size_t)cap, "Export failed (no geometry / memory)"); return 0; }
    Buf out = { 0 }, mtl = { 0 };
    const char *ext = "";
    int ok = 0;
    switch (fmt) {
    case EXP_FBX: ext = "fbx"; ok = write_fbx(&s, &out); break;
    case EXP_GLB: ext = "glb"; ok = write_glb(&s, &out); break;
    case EXP_OBJ: ext = "obj"; ok = write_obj(&s, base, &out, &mtl); break;
    case EXP_STL: ext = "stl"; ok = write_stl(&s, &out); break;
    default: break;
    }
    soup_free(&s);
    if (!ok) {
        free(out.d); free(mtl.d);
        snprintf(msg, (size_t)cap, "Export failed (out of memory)");
        return 0;
    }
    snprintf(fname, sizeof fname, "%s.%s", base, ext);
    int r = deliver(fname, &out, path, sizeof path);
    int r2 = r;
    if (fmt == EXP_OBJ && r) {
        char mname[96];
        snprintf(mname, sizeof mname, "%s.mtl", base);
        r2 = deliver(mname, &mtl, path, sizeof path);
        if (r2 == 0) r = 0;
        else if (r2 == 2) r = 2;
    }
    free(out.d); free(mtl.d);
    if (r == 2) {
        if (fmt == EXP_OBJ) snprintf(msg, (size_t)cap, "Choose where to save %s and %s.mtl", fname, base);
        else snprintf(msg, (size_t)cap, "Choose where to save %s", fname);
    } else if (r == 1) {
        snprintf(msg, (size_t)cap, "Saved %s", path);
    } else {
        snprintf(msg, (size_t)cap, "Could not save %s", fname);
    }
    return r;
}

int export_poll(char *msg, int cap) {
    static int seen = 0;
    if (g_res_seq == seen) return 0;
    seen = g_res_seq;
    snprintf(msg, (size_t)cap, g_res_ok ? "Saved: %s" : "Save cancelled: %s", g_res_name);
    return 1;
}
