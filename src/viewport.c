#include "viewport.h"
#include <GLES2/gl2.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/log.h>
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "viewport", __VA_ARGS__)
#else
#include <stdio.h>
#define LOGE(...) fprintf(stderr, __VA_ARGS__)
#endif

/* ---- flat dynamic arrays, integer-indexed ---- */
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
        int nc = a->cap ? a->cap : 64;
        while (nc < a->n + c) nc *= 2;
        uint16_t *p = (uint16_t *)realloc(a->d, (size_t)nc * sizeof(uint16_t));
        if (!p) return 0;
        a->d = p; a->cap = nc;
    }
    memcpy(a->d + a->n, s, (size_t)c * sizeof(uint16_t));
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
    "varying vec3 vN;\n"
    "void main(){ vN = aNrm; gl_Position = uMVP * vec4(aPos, 1.0); }\n";

static const char *MESH_FS =
    "#version 100\n"
    "precision mediump float;\n"
    "varying vec3 vN;\n"
    "uniform vec3 uLight;\n"
    "void main(){\n"
    "  float d = max(dot(normalize(vN), uLight), 0.0);\n"
    "  vec3 c = vec3(0.62, 0.65, 0.72) * (0.28 + 0.72 * d);\n"
    "  gl_FragColor = vec4(c, 1.0);\n"
    "}\n";

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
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
    glBindAttribLocation(p, 1, a1);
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
    GLuint gridProg, meshProg;
    GLint gridMVP, meshMVP, meshLight;
    GLuint gridVbo, cubeVbo, cubeIbo;
    int gridVerts, cubeIdx;
    FArr cubeV;  /* 6 floats/vertex: pos, normal */
    IArr cubeI;
    FArr gridV;  /* 6 floats/vertex: pos, color */
} g;

/* normal(3) + 4 CCW corners(12); cube spans x,y in [-1,1], z in [0,2] */
static const float kFace[6][15] = {
    { 1, 0, 0,   1,-1,0,  1, 1,0,  1, 1,2,  1,-1,2 },
    {-1, 0, 0,  -1, 1,0, -1,-1,0, -1,-1,2, -1, 1,2 },
    { 0, 1, 0,   1, 1,0, -1, 1,0, -1, 1,2,  1, 1,2 },
    { 0,-1, 0,  -1,-1,0,  1,-1,0,  1,-1,2, -1,-1,2 },
    { 0, 0, 1,  -1,-1,2,  1,-1,2,  1, 1,2, -1, 1,2 },
    { 0, 0,-1,  -1, 1,0,  1, 1,0,  1,-1,0, -1,-1,0 },
};

static void build_cube(void) {
    for (int f = 0; f < 6; f++) {
        uint16_t base = (uint16_t)(g.cubeV.n / 6);
        for (int k = 0; k < 4; k++) {
            float v[6];
            memcpy(v, &kFace[f][3 + k * 3], 3 * sizeof(float));
            memcpy(v + 3, &kFace[f][0], 3 * sizeof(float));
            farr_push(&g.cubeV, v, 6);
        }
        uint16_t idx[6] = { base, (uint16_t)(base + 1), (uint16_t)(base + 2),
                            base, (uint16_t)(base + 2), (uint16_t)(base + 3) };
        iarr_push(&g.cubeI, idx, 6);
    }
}

static void build_grid(void) {
    const int N = 10;
    for (int i = -N; i <= N; i++) {
        float gr = (i % 5 == 0) ? 0.36f : 0.24f;
        float cy[3] = { gr, gr, gr }; /* line parallel to Y at x=i */
        float cx[3] = { gr, gr, gr }; /* line parallel to X at y=i */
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
    g.gridProg = make_prog(GRID_VS, GRID_FS, "aCol");
    g.meshProg = make_prog(MESH_VS, MESH_FS, "aNrm");
    if (!g.gridProg || !g.meshProg) return 0;
    g.gridMVP = glGetUniformLocation(g.gridProg, "uMVP");
    g.meshMVP = glGetUniformLocation(g.meshProg, "uMVP");
    g.meshLight = glGetUniformLocation(g.meshProg, "uLight");

    build_grid();
    build_cube();
    g.gridVerts = g.gridV.n / 6;
    g.cubeIdx = g.cubeI.n;

    glGenBuffers(1, &g.gridVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.gridVbo);
    glBufferData(GL_ARRAY_BUFFER, g.gridV.n * (GLsizeiptr)sizeof(float), g.gridV.d, GL_STATIC_DRAW);

    glGenBuffers(1, &g.cubeVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.cubeVbo);
    glBufferData(GL_ARRAY_BUFFER, g.cubeV.n * (GLsizeiptr)sizeof(float), g.cubeV.d, GL_STATIC_DRAW);

    glGenBuffers(1, &g.cubeIbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.cubeIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, g.cubeI.n * (GLsizeiptr)sizeof(uint16_t), g.cubeI.d, GL_STATIC_DRAW);

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    free(g.gridV.d); g.gridV.d = NULL; g.gridV.n = g.gridV.cap = 0;
    return 1;
}

void viewport_shutdown(void) {
    if (g.gridVbo) glDeleteBuffers(1, &g.gridVbo);
    if (g.cubeVbo) glDeleteBuffers(1, &g.cubeVbo);
    if (g.cubeIbo) glDeleteBuffers(1, &g.cubeIbo);
    if (g.gridProg) glDeleteProgram(g.gridProg);
    if (g.meshProg) glDeleteProgram(g.meshProg);
    free(g.cubeV.d);
    free(g.cubeI.d);
    free(g.gridV.d);
    memset(&g, 0, sizeof g);
}

void viewport_render(const OrbitCam *cam, int w, int h, int show_grid) {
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
    }

    glUseProgram(g.meshProg);
    glUniformMatrix4fv(g.meshMVP, 1, GL_FALSE, vp.m);
    glUniform3f(g.meshLight, 0.35f, -0.55f, 0.76f);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glBindBuffer(GL_ARRAY_BUFFER, g.cubeVbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.cubeIbo);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (const void *)0);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (const void *)12);
    glDrawElements(GL_TRIANGLES, g.cubeIdx, GL_UNSIGNED_SHORT, (const void *)0);

    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glDisable(GL_CULL_FACE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}
