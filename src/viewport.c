#include "viewport.h"
#ifdef _WIN32
#include "gl_compat.h"
#else
#include <GLES2/gl2.h>
#endif
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifdef __ANDROID__
#include <android/log.h>
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "viewport", __VA_ARGS__)
#else
#include <stdio.h>
#define LOGE(...) fprintf(stderr, __VA_ARGS__)
#endif

/* ---- flat dynamic array (grid build) ---- */
typedef struct { float *d; int n, cap; } FArr;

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

/* ---- shaders ---- */
static const char *GRID_VS =
    "#version 100\n"
    "attribute vec3 aPos;\n"
    "attribute vec3 aCol;\n"
    "uniform mat4 uMVP;\n"
    "varying vec3 vCol;\n"
    "void main(){ vCol = aCol; gl_Position = uMVP * vec4(aPos, 1.0); }\n";

static const char *GRID_FS =
    "#version 100\n"
    "precision mediump float;\n"
    "varying vec3 vCol;\n"
    "void main(){ gl_FragColor = vec4(vCol, 1.0); }\n";

static const char *MESH_VS =
    "#version 100\n"
    "attribute vec3 aPos;\n"
    "attribute vec3 aNrm;\n"
    "uniform mat4 uMVP;\n"
    "uniform mat3 uNrm;\n"
    "varying vec3 vN;\n"
    "void main(){ vN = uNrm * aNrm; gl_Position = uMVP * vec4(aPos, 1.0); }\n";

static const char *MESH_FS =
    "#version 100\n"
    "precision mediump float;\n"
    "varying vec3 vN;\n"
    "uniform vec3 uLight;\n"
    "uniform vec3 uCol;\n"
    "void main(){\n"
    "  float d = max(dot(normalize(vN), uLight), 0.0);\n"
    "  gl_FragColor = vec4(uCol * (0.28 + 0.72 * d), 1.0);\n"
    "}\n";

static const char *LINE_VS =
    "#version 100\n"
    "attribute vec3 aPos;\n"
    "uniform mat4 uMVP;\n"
    "void main(){ gl_Position = uMVP * vec4(aPos, 1.0); }\n";

static const char *LINE_FS =
    "#version 100\n"
    "precision mediump float;\n"
    "uniform vec3 uColor;\n"
    "void main(){ gl_FragColor = vec4(uColor, 1.0); }\n";

static const char *POINT_VS =
    "#version 100\n"
    "attribute vec3 aPos;\n"
    "uniform mat4 uMVP;\n"
    "uniform float uSize;\n"
    "void main(){ gl_Position = uMVP * vec4(aPos, 1.0); gl_PointSize = uSize; }\n";

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
#ifdef _WIN32
    /* GLSL ES 1.00 -> desktop GLSL 1.20: swap the version line, drop the precision line */
    const char *body = strchr(src, '\n') + 1;
    if (strncmp(body, "precision", 9) == 0) body = strchr(body, '\n') + 1;
    const char *parts[2] = { "#version 120\n", body };
    glShaderSource(s, 2, parts, NULL);
#else
    glShaderSource(s, 1, &src, NULL);
#endif
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[256];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        LOGE("shader: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint make_prog(const char *vs, const char *fs, const char *a1) {
    GLuint v = compile(GL_VERTEX_SHADER, vs);
    GLuint f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glBindAttribLocation(p, 0, "aPos");
    if (a1) glBindAttribLocation(p, 1, a1);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[256];
        glGetProgramInfoLog(p, sizeof log, NULL, log);
        LOGE("link: %s", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

/* ---- state ---- */
static struct {
    GLuint gridProg, meshProg, lineProg, pointProg;
    GLint gridMVP, meshMVP, meshNrm, meshLight, meshCol, lineMVP, lineCol;
    GLint pointMVP, pointCol, pointSize;
    float dp;
    FArr tmp; /* per-frame scratch for edited meshes */
    GLuint gridVbo, primVbo, primIbo, lineVbo;
    int gridVerts;
    FArr gridV; /* 6 floats/vertex: pos, color */
} g;

static void build_grid(void) {
    const int N = 10;
    for (int i = -N; i <= N; i++) {
        float gr = (i % 5 == 0) ? 0.36f : 0.24f;
        float cy[3] = { gr, gr, gr };
        float cx[3] = { gr, gr, gr };
        if (i == 0) {
            cy[0] = 0.35f; cy[1] = 0.68f; cy[2] = 0.25f; /* Y axis: green */
            cx[0] = 0.78f; cx[1] = 0.25f; cx[2] = 0.25f; /* X axis: red */
        }
        float a[6] = { (float)i, (float)-N, 0, cy[0], cy[1], cy[2] };
        float b[6] = { (float)i, (float) N, 0, cy[0], cy[1], cy[2] };
        float c[6] = { (float)-N, (float)i, 0, cx[0], cx[1], cx[2] };
        float d[6] = { (float) N, (float)i, 0, cx[0], cx[1], cx[2] };
        farr_push(&g.gridV, a, 6);
        farr_push(&g.gridV, b, 6);
        farr_push(&g.gridV, c, 6);
        farr_push(&g.gridV, d, 6);
    }
}

int viewport_init(void) {
    memset(&g, 0, sizeof g);
#ifdef _WIN32
    if (!gl_compat_load()) return 0;
    glEnable(0x8642); /* GL_VERTEX_PROGRAM_POINT_SIZE */
#endif
    if (!prim_build()) return 0;
    g.gridProg = make_prog(GRID_VS, GRID_FS, "aCol");
    g.meshProg = make_prog(MESH_VS, MESH_FS, "aNrm");
    g.lineProg = make_prog(LINE_VS, LINE_FS, NULL);
    g.pointProg = make_prog(POINT_VS, LINE_FS, NULL);
    if (!g.gridProg || !g.meshProg || !g.lineProg || !g.pointProg) return 0;
    g.pointMVP  = glGetUniformLocation(g.pointProg, "uMVP");
    g.pointCol  = glGetUniformLocation(g.pointProg, "uColor");
    g.pointSize = glGetUniformLocation(g.pointProg, "uSize");
    g.gridMVP   = glGetUniformLocation(g.gridProg, "uMVP");
    g.meshMVP   = glGetUniformLocation(g.meshProg, "uMVP");
    g.meshNrm   = glGetUniformLocation(g.meshProg, "uNrm");
    g.meshLight = glGetUniformLocation(g.meshProg, "uLight");
    g.meshCol   = glGetUniformLocation(g.meshProg, "uCol");
    g.lineMVP   = glGetUniformLocation(g.lineProg, "uMVP");
    g.lineCol   = glGetUniformLocation(g.lineProg, "uColor");

    build_grid();
    g.gridVerts = g.gridV.n / 6;

    int nf = 0, ni = 0, nl = 0;
    const float *pv = prim_verts(&nf);
    const uint16_t *pi = prim_indices(&ni);
    const float *pl = prim_lines(&nl);

    glGenBuffers(1, &g.gridVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.gridVbo);
    glBufferData(GL_ARRAY_BUFFER, g.gridV.n * (GLsizeiptr)sizeof(float), g.gridV.d, GL_STATIC_DRAW);

    glGenBuffers(1, &g.primVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.primVbo);
    glBufferData(GL_ARRAY_BUFFER, nf * (GLsizeiptr)sizeof(float), pv, GL_STATIC_DRAW);

    glGenBuffers(1, &g.lineVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.lineVbo);
    glBufferData(GL_ARRAY_BUFFER, nl * (GLsizeiptr)sizeof(float), pl, GL_STATIC_DRAW);

    glGenBuffers(1, &g.primIbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.primIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * (GLsizeiptr)sizeof(uint16_t), pi, GL_STATIC_DRAW);

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    free(g.gridV.d); g.gridV.d = NULL; g.gridV.n = g.gridV.cap = 0;
    return 1;
}

void viewport_shutdown(void) {
    if (g.gridVbo) glDeleteBuffers(1, &g.gridVbo);
    if (g.primVbo) glDeleteBuffers(1, &g.primVbo);
    if (g.lineVbo) glDeleteBuffers(1, &g.lineVbo);
    if (g.primIbo) glDeleteBuffers(1, &g.primIbo);
    if (g.gridProg) glDeleteProgram(g.gridProg);
    if (g.meshProg) glDeleteProgram(g.meshProg);
    if (g.lineProg) glDeleteProgram(g.lineProg);
    if (g.pointProg) glDeleteProgram(g.pointProg);
    free(g.tmp.d);
    free(g.gridV.d);
    memset(&g, 0, sizeof g);
    prim_free();
}

void viewport_set_dp(float dp) { g.dp = dp; }

static void model_mvp(const mat4 *vp, const MapBlock *b, mat4 *mvp, float nr[9]) {
    float m[16];
    mat4 model;
    block_matrix(b, m, nr);
    memcpy(model.m, m, sizeof model.m);
    *mvp = mat4_mul(*vp, model);
}

/* filter: -1 all faces, 0 unselected only, 1 selected only. Output: pos3+nrm3 per vertex */
static void build_tris(const EditableMesh *m, int filter) {
    g.tmp.n = 0;
    for (int f = 0; f < m->nf; f++) {
        if (filter >= 0 && (m->fs[f] != 0) != filter) continue;
        const int *fv = m->f + f * 4;
        int n = fv[3] < 0 ? 3 : 4;
        const float *a = m->v + fv[0] * 3;
        for (int k = 1; k + 1 < n; k++) {
            const float *b = m->v + fv[k] * 3, *c = m->v + fv[k + 1] * 3;
            float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
            float w[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
            float nn[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] };
            float l = sqrtf(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
            if (l > 1e-12f) { nn[0] /= l; nn[1] /= l; nn[2] /= l; }
            float vt[18] = { a[0], a[1], a[2], nn[0], nn[1], nn[2],
                             b[0], b[1], b[2], nn[0], nn[1], nn[2],
                             c[0], c[1], c[2], nn[0], nn[1], nn[2] };
            farr_push(&g.tmp, vt, 18);
        }
    }
}

/* filter: -1 all, 0 unselected, 1 selected (both endpoints selected) */
static void build_edges(const EditableMesh *m, int filter) {
    g.tmp.n = 0;
    for (int e = 0; e < m->ne; e++) {
        int a = m->e[e * 2], b = m->e[e * 2 + 1];
        int sel = m->vs[a] && m->vs[b];
        if (filter >= 0 && sel != filter) continue;
        farr_push(&g.tmp, m->v + a * 3, 3);
        farr_push(&g.tmp, m->v + b * 3, 3);
    }
}

static void build_points(const EditableMesh *m, int filter) {
    g.tmp.n = 0;
    for (int i = 0; i < m->nv; i++) {
        if (filter >= 0 && (m->vs[i] != 0) != filter) continue;
        farr_push(&g.tmp, m->v + i * 3, 3);
    }
}

static void draw_tmp_tris(void) {
    int n = g.tmp.n / 6;
    if (n < 3) return;
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, g.tmp.d);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, g.tmp.d + 3);
    glDrawArrays(GL_TRIANGLES, 0, n);
}

static void draw_tmp_pos(GLenum mode, int min_n) {
    int n = g.tmp.n / 3;
    if (n < min_n) return;
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, g.tmp.d);
    glDrawArrays(mode, 0, n);
}

static const EditableMesh *block_mesh(const MapScene *sc, const MapBlock *b) {
    if (b->mesh >= 0 && b->mesh < sc->nm && sc->m[b->mesh].v) return &sc->m[b->mesh];
    return NULL;
}

void viewport_render(const OrbitCam *cam, int w, int h, int show_grid,
                     const MapScene *sc, int edit_block) {
    if (w < 1 || h < 1) return;
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClearColor(0.11f, 0.11f, 0.13f, 1.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    mat4 proj = mat4_perspective(cam->fov, (float)w / (float)h, 0.25f, 200.0f);
    mat4 vp = mat4_mul(proj, cam_view(cam));

    for (int i = 0; i < 8; i++) glDisableVertexAttribArray((GLuint)i);

    if (show_grid) {
        glUseProgram(g.gridProg);
        glUniformMatrix4fv(g.gridMVP, 1, GL_FALSE, vp.m);
        glBindBuffer(GL_ARRAY_BUFFER, g.gridVbo);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (const void *)0);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (const void *)12);
        glDrawArrays(GL_LINES, 0, g.gridVerts);
        glDisableVertexAttribArray(1);
    }

    if (sc && sc->n > 0) {
        const float dp = g.dp > 0.0f ? g.dp : 1.0f;

        /* ---- solid blocks ---- */
        glUseProgram(g.meshProg);
        glUniform3f(g.meshLight, 0.35f, -0.55f, 0.76f);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(GL_CCW);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.0f, 1.0f);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        for (int i = 0; i < sc->n; i++) {
            const MapBlock *b = &sc->d[i];
            if (!b->visible) continue;
            float nr[9];
            mat4 mvp;
            model_mvp(&vp, b, &mvp, nr);
            glUniformMatrix4fv(g.meshMVP, 1, GL_FALSE, mvp.m);
            glUniformMatrix3fv(g.meshNrm, 1, GL_FALSE, nr);
            const EditableMesh *em = block_mesh(sc, b);
            if (em) {
                glBindBuffer(GL_ARRAY_BUFFER, 0);
                if (i == edit_block) {
                    glDisable(GL_CULL_FACE);
                    build_tris(em, 0);
                    glUniform3fv(g.meshCol, 1, b->color);
                    draw_tmp_tris();
                    build_tris(em, 1);
                    glUniform3f(g.meshCol, 1.0f, 0.55f, 0.15f);
                    draw_tmp_tris();
                    glEnable(GL_CULL_FACE);
                } else {
                    build_tris(em, -1);
                    glUniform3fv(g.meshCol, 1, b->color);
                    draw_tmp_tris();
                }
            } else {
                glBindBuffer(GL_ARRAY_BUFFER, g.primVbo);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.primIbo);
                glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (const void *)0);
                glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (const void *)12);
                glUniform3fv(g.meshCol, 1, b->color);
                int first, count;
                prim_tri_range(b->type, &first, &count);
                glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT,
                               (const void *)(uintptr_t)((size_t)first * sizeof(uint16_t)));
            }
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_CULL_FACE);
        glDisableVertexAttribArray(1);

        /* ---- outlines: selected blocks + edit-mode edges ---- */
        glUseProgram(g.lineProg);
        glEnableVertexAttribArray(0);
        for (int i = 0; i < sc->n; i++) {
            const MapBlock *b = &sc->d[i];
            int editing = (i == edit_block);
            if (!b->visible) continue;
            if (!b->selected && !editing) continue;
            mat4 mvp;
            model_mvp(&vp, b, &mvp, NULL);
            glUniformMatrix4fv(g.lineMVP, 1, GL_FALSE, mvp.m);
            const EditableMesh *em = block_mesh(sc, b);
            if (em) {
                glBindBuffer(GL_ARRAY_BUFFER, 0);
                if (editing) {
                    glLineWidth(1.0f);
                    build_edges(em, 0);
                    glUniform3f(g.lineCol, 0.06f, 0.06f, 0.08f);
                    draw_tmp_pos(GL_LINES, 2);
                    glLineWidth(3.0f);
                    build_edges(em, 1);
                    glUniform3f(g.lineCol, 1.0f, 0.85f, 0.10f);
                    draw_tmp_pos(GL_LINES, 2);
                } else {
                    glLineWidth(2.0f);
                    build_edges(em, -1);
                    glUniform3f(g.lineCol, 1.0f, 0.85f, 0.10f);
                    draw_tmp_pos(GL_LINES, 2);
                }
            } else {
                glBindBuffer(GL_ARRAY_BUFFER, g.lineVbo);
                glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (const void *)0);
                glLineWidth(2.0f);
                glUniform3f(g.lineCol, 1.0f, 0.85f, 0.10f);
                int first, count;
                prim_line_range(b->type, &first, &count);
                glDrawArrays(GL_LINES, first, count);
            }
        }

        /* ---- edit-mode vertex dots ---- */
        if (edit_block >= 0 && edit_block < sc->n && sc->d[edit_block].visible) {
            const MapBlock *b = &sc->d[edit_block];
            const EditableMesh *em = block_mesh(sc, b);
            if (em) {
                mat4 mvp;
                model_mvp(&vp, b, &mvp, NULL);
                glUseProgram(g.pointProg);
                glUniformMatrix4fv(g.pointMVP, 1, GL_FALSE, mvp.m);
                glBindBuffer(GL_ARRAY_BUFFER, 0);
                glEnableVertexAttribArray(0);
                build_points(em, 0);
                glUniform1f(g.pointSize, 7.0f * dp);
                glUniform3f(g.pointCol, 0.05f, 0.05f, 0.07f);
                draw_tmp_pos(GL_POINTS, 1);
                build_points(em, 1);
                glUniform1f(g.pointSize, 11.0f * dp);
                glUniform3f(g.pointCol, 1.0f, 0.60f, 0.10f);
                draw_tmp_pos(GL_POINTS, 1);
            }
        }
    }

    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}
