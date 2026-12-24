/*
 * GW3DES.C - the OpenGL ES scene of the 3D test: libEGL.dll and libGLESv2.dll,
 * a context of OpenGL ES 3 (GLSL ES 3.00) or 2 (1.00), the picture with vertex
 * and pixel shaders; and, once at the start, a context of OpenGL ES 1.1 from
 * libGLESv1_CM.dll that fills a pbuffer with fixed point numbers.
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define KHRONOS_STATIC 1
#include <EGL/egl.h>
#define GL_APICALL
#define GL_GLES_PROTOTYPES 1
#include <GLES3/gl3.h>
#include "GW3D.H"

static HMODULE egl, es, es1;
static EGLDisplay dpy;
static EGLSurface surf;
static EGLContext ctx;
static GLuint prog, vbo[4], tx;
static GLint u_mvp, u_mv, u_ring;

#define EGLF(X) X(eglGetDisplay) X(eglInitialize) X(eglChooseConfig) X(eglBindAPI) X(eglCreateContext) X(eglCreateWindowSurface) \
    X(eglCreatePbufferSurface) X(eglMakeCurrent) X(eglSwapBuffers) X(eglSwapInterval) X(eglDestroyContext) X(eglDestroySurface) \
    X(eglTerminate) X(eglQueryString) X(eglGetError)
#define ESF(X) X(glGetString) X(glClearColor) X(glClear) X(glViewport) X(glEnable) X(glCreateShader) X(glShaderSource) X(glCompileShader) \
    X(glGetShaderiv) X(glGetShaderInfoLog) X(glCreateProgram) X(glAttachShader) X(glBindAttribLocation) X(glLinkProgram) \
    X(glGetProgramiv) X(glGetProgramInfoLog) X(glUseProgram) X(glGetUniformLocation) X(glUniformMatrix4fv) X(glUniform1f) X(glUniform1i) \
    X(glGenBuffers) X(glBindBuffer) X(glBufferData) X(glDeleteBuffers) X(glVertexAttribPointer) X(glEnableVertexAttribArray) \
    X(glGenTextures) X(glBindTexture) X(glTexImage2D) X(glTexParameteri) X(glDeleteTextures) X(glDeleteProgram) X(glDrawElements) \
    X(glGetError) X(glPixelStorei)
#define FN(n) static __typeof__(&n) p_##n;
EGLF(FN)
ESF(FN)
#undef FN

static const char vs[] =
    "attribute vec3 pos;\nattribute vec3 nrm;\nattribute vec2 uv;\nuniform mat4 mvp;\nuniform mat4 mv;\n"
    "varying highp vec3 n;\nvarying highp vec3 e;\nvarying mediump vec2 t;\n"
    "void main() {\n  gl_Position = mvp * vec4(pos, 1.0);\n  n = (mv * vec4(nrm, 0.0)).xyz;\n  e = (mv * vec4(pos, 1.0)).xyz;\n  t = uv;\n}\n";
static const char ps[] =
    "precision highp float;\nuniform sampler2D pic;\nuniform float ring;\n"
    "varying highp vec3 n;\nvarying highp vec3 e;\nvarying mediump vec2 t;\n"
    "void main() {\n  vec3 l = vec3(0.324443, 0.486664, 0.811107), m = normalize(n);\n"
    "  float d = max(dot(m, l), 0.0), s = pow(max(dot(reflect(-l, m), normalize(-e)), 0.0), 30.0);\n"
    "  vec3 stripe = mix(vec3(0.86, 0.13, 0.09), vec3(1.0, 0.68, 0.16), step(0.5, fract(t.x * 1.2 + t.y)));\n"
    "  vec3 c = mix(TEX(pic, t).rgb, stripe, ring);\n"
    "  COL = vec4(c * (0.2 + 0.85 * d) + 0.4 * s, 1.0);\n}\n";

static GLuint shader(GLenum kind, int es3, const char *text)
{
    static char log[200];
    const char *s[3];
    GLuint h = p_glCreateShader(kind);
    GLint ok = 0;

    s[0] = es3 ? "#version 300 es\n" : "#version 100\n";
    if (kind == GL_VERTEX_SHADER) s[1] = es3 ? "#define attribute in\n#define varying out\n" : "";
    else s[1] = es3 ? "#define varying in\n#define TEX texture\nout mediump vec4 COL;\n" : "#define TEX texture2D\n#define COL gl_FragColor\n";
    s[2] = text;
    p_glShaderSource(h, 3, s, NULL);
    p_glCompileShader(h);
    p_glGetShaderiv(h, GL_COMPILE_STATUS, &ok);
    if (ok) return h;
    p_glGetShaderInfoLog(h, sizeof(log) - 1, NULL, log);
    say(l_note, "%s shader: %s", (LPSTR)(kind == GL_VERTEX_SHADER ? "Vertex" : "Pixel"), (LPSTR)log);
    return 0;
}

static int functions(void)
{
    if (egl) return 1;
    egl = LoadLibraryA("libEGL.dll");
    es = egl ? LoadLibraryA("libGLESv2.dll") : NULL;
    if (egl && !es) es = LoadLibraryA("LIBGLES2.DLL");          /* disks without long names */
    if (es) {
        int miss = 0;
#define FN(n) if (!(p_##n = (__typeof__(&n))(void *)GetProcAddress(egl, #n))) miss++;
        EGLF(FN)
#undef FN
#define FN(n) if (!(p_##n = (__typeof__(&n))(void *)GetProcAddress(es, #n))) miss++;
        ESF(FN)
#undef FN
        if (!miss) return 1;
    }
    if (egl) FreeLibrary(egl);
    egl = NULL;
    say(l_note, "OpenGL ES (libEGL.dll, libGLESv2.dll) is not installed.");
    return 0;
}

/* OpenGL ES 1.1: the middle of a pbuffer cleared and drawn over in fixed point */
static int one(EGLConfig c)
{
    static const EGLint size[] = { EGL_WIDTH, 32, EGL_HEIGHT, 32, EGL_NONE }, v1[] = { EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE };
    static const GLfixed tri[] = { -0x20000, -0x10000, 0x20000, -0x10000, 0, 0x40000 };
    void (WINAPI *clearx)(GLfixed, GLfixed, GLfixed, GLfixed), (WINAPI *clear)(GLbitfield), (WINAPI *colorx)(GLfixed, GLfixed, GLfixed, GLfixed);
    void (WINAPI *on)(GLenum), (WINAPI *vp)(GLint, GLsizei, GLsizei, const void *) = NULL, (WINAPI *draw)(GLenum, GLint, GLsizei);
    void (WINAPI *orthox)(GLfixed, GLfixed, GLfixed, GLfixed, GLfixed, GLfixed), (WINAPI *mode)(GLenum);
    void (WINAPI *read)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *), (WINAPI *vptr)(GLint, GLenum, GLsizei, const void *);
    EGLSurface s;
    EGLContext x;
    BYTE b[4] = { 0, 0, 0, 0 };
    float f[6];
    int i, good = 0;

    (void)vp;
    if (!es1) es1 = LoadLibraryA("libGLESv1_CM.dll");
    if (!es1) es1 = LoadLibraryA("LIBGLES1.DLL");
    if (!es1) return 0;
#define G(p, n) p = (void *)GetProcAddress(es1, n)
    G(clearx, "glClearColorx"); G(clear, "glClear"); G(colorx, "glColor4x"); G(on, "glEnableClientState"); G(draw, "glDrawArrays");
    G(orthox, "glOrthox"); G(mode, "glMatrixMode"); G(read, "glReadPixels"); G(vptr, "glVertexPointer");
#undef G
    if (!clearx || !clear || !colorx || !on || !draw || !orthox || !mode || !read || !vptr) return 0;
    for (i = 0; i < 6; i++) f[i] = tri[i] / 65536.0f;
    s = p_eglCreatePbufferSurface(dpy, c, size);
    x = s ? p_eglCreateContext(dpy, c, EGL_NO_CONTEXT, v1) : NULL;
    if (x && p_eglMakeCurrent(dpy, s, s, x)) {
        clearx(0, 0, 0x10000, 0x10000);
        clear(GL_COLOR_BUFFER_BIT);
        mode(0x1701);                   /* GL_PROJECTION */
        orthox(-0x10000, 0x10000, -0x10000, 0x10000, -0x10000, 0x10000);
        colorx(0x10000, 0x8000, 0, 0x10000);
        on(0x8074);                     /* GL_VERTEX_ARRAY */
        vptr(2, GL_FLOAT, 0, f);
        draw(GL_TRIANGLES, 0, 3);
        read(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, b);
        good = b[0] > 230 && b[1] > 100 && b[1] < 150 && b[2] < 20;
    }
    p_eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (x) p_eglDestroyContext(dpy, x);
    if (s) p_eglDestroySurface(dpy, s);
    return good;
}

static int es_start(void)
{
    static const EGLint want[] = { EGL_RED_SIZE, 5, EGL_GREEN_SIZE, 5, EGL_BLUE_SIZE, 5, EGL_DEPTH_SIZE, 16, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    static BYTE pic[TEXN * TEXN * 4];
    static char log[200];
    EGLint at[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLConfig c;
    EGLint n = 0;
    GLuint a, b;
    GLint ok = 0;
    int i, es3, v1;

    if (!functions()) return 0;
    dpy = p_eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!p_eglInitialize(dpy, NULL, NULL)) { say(l_note, "EGL found no OpenGL: error %04X", p_eglGetError()); return 0; }
    if (!p_eglChooseConfig(dpy, want, &c, 1, &n) || !n) { say(l_note, "EGL has no configuration for OpenGL ES 2."); return 0; }
    p_eglBindAPI(EGL_OPENGL_ES_API);
    v1 = one(c);
    surf = p_eglCreateWindowSurface(dpy, c, view, NULL);
    ctx = surf ? p_eglCreateContext(dpy, c, EGL_NO_CONTEXT, at) : NULL;
    if (surf && !ctx) { at[1] = 2; ctx = p_eglCreateContext(dpy, c, EGL_NO_CONTEXT, at); }
    if (!ctx || !p_eglMakeCurrent(dpy, surf, surf, ctx)) { say(l_note, "No OpenGL ES context: error %04X", p_eglGetError()); return 0; }
    es3 = at[1] == 3;
    p_eglSwapInterval(dpy, vsync);
    say(l_api, "%s; OpenGL ES 1.1 %s", (LPSTR)p_glGetString(GL_VERSION), (LPSTR)(v1 ? "works too" : "DOES NOT WORK"));
    say(l_dev, "%s; EGL %s", (LPSTR)p_glGetString(GL_RENDERER), (LPSTR)p_eglQueryString(dpy, EGL_VERSION));
    a = shader(GL_VERTEX_SHADER, es3, vs);
    b = a ? shader(GL_FRAGMENT_SHADER, es3, ps) : 0;
    if (!b) return 0;
    prog = p_glCreateProgram();
    p_glAttachShader(prog, a);
    p_glAttachShader(prog, b);
    p_glBindAttribLocation(prog, 0, "pos");
    p_glBindAttribLocation(prog, 1, "nrm");
    p_glBindAttribLocation(prog, 2, "uv");
    p_glLinkProgram(prog);
    p_glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) { p_glGetProgramInfoLog(prog, sizeof(log) - 1, NULL, log); say(l_note, "Linking: %s", (LPSTR)log); return 0; }
    p_glUseProgram(prog);
    u_mvp = p_glGetUniformLocation(prog, "mvp");
    u_mv = p_glGetUniformLocation(prog, "mv");
    u_ring = p_glGetUniformLocation(prog, "ring");
    p_glUniform1i(p_glGetUniformLocation(prog, "pic"), 0);
    p_glGenBuffers(4, vbo);
    for (i = 0; i < 2; i++) {
        p_glBindBuffer(GL_ARRAY_BUFFER, vbo[i]);
        p_glBufferData(GL_ARRAY_BUFFER, i ? sizeof(ring) : sizeof(cube), i ? ring : cube, GL_STATIC_DRAW);
        p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[2 + i]);
        p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, i ? sizeof(ringi) : sizeof(cubei), i ? ringi : cubei, GL_STATIC_DRAW);
    }
    for (i = 0; i < 3; i++) p_glEnableVertexAttribArray(i);
    for (i = 0; i < TEXN * TEXN; i++) {
        pic[i * 4] = (BYTE)(tex[i] >> 16); pic[i * 4 + 1] = (BYTE)(tex[i] >> 8); pic[i * 4 + 2] = (BYTE)tex[i]; pic[i * 4 + 3] = 255;
    }
    p_glGenTextures(1, &tx);
    p_glBindTexture(GL_TEXTURE_2D, tx);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEXN, TEXN, 0, GL_RGBA, GL_UNSIGNED_BYTE, pic);
    p_glEnable(GL_DEPTH_TEST);
    p_glClearColor(CLEAR_R, CLEAR_G, CLEAR_B, 1);
    p_glViewport(0, 0, vw, vh);
    ok = p_glGetError();
    if (ok) { say(l_note, "OpenGL ES error %04X", (unsigned)ok); return 0; }
    return 1;
}

static int es_frame(float t)
{
    float p[16], m[16], o[16];
    int i;

    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    m_persp(p, (float)vw / vh, 0, 0);
    for (i = 0; i < 2; i++) {
        m_model(m, t, i);
        m_mul(o, p, m);
        p_glUniformMatrix4fv(u_mvp, 1, GL_FALSE, o);
        p_glUniformMatrix4fv(u_mv, 1, GL_FALSE, m);
        p_glUniform1f(u_ring, (float)i);
        p_glBindBuffer(GL_ARRAY_BUFFER, vbo[i]);
        p_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(VTX), (void *)0);
        p_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(VTX), (void *)12);
        p_glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(VTX), (void *)24);
        p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[2 + i]);
        p_glDrawElements(GL_TRIANGLES, i ? NRINGI : NCUBEI, GL_UNSIGNED_SHORT, (void *)0);
    }
    i = p_glGetError();
    if (i) { say(l_note, "OpenGL ES error %04X while drawing", (unsigned)i); return 0; }
    return p_eglSwapBuffers(dpy, surf);
}

static void es_stop(void)
{
    if (!egl) return;
    if (ctx) {
        if (prog) p_glDeleteProgram(prog);
        if (vbo[0]) p_glDeleteBuffers(4, vbo);
        if (tx) p_glDeleteTextures(1, &tx);
    }
    if (dpy) p_eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (ctx) p_eglDestroyContext(dpy, ctx);
    if (surf) p_eglDestroySurface(dpy, surf);
    prog = tx = 0;
    vbo[0] = 0;
    ctx = NULL;
    surf = NULL;
}

const SCENE s_gles = { es_start, es_frame, es_stop };
