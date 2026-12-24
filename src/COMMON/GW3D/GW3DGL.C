/*
 * GW3DGL.C - the OpenGL scenes of the 3D test.
 *   OpenGL 1:  functions of OpenGL 1.0 only (Windows NT 3.5 has no newer);
 *              lights, a texture and display lists
 *   GLSL:      vertex and fragment shaders in the newest language the driver
 *              has, 1.10 to 4.60, buffers; a core profile where there is one
 *   OpenGL 4:  tessellation control, evaluation and geometry shaders: a ball
 *              of 20 patches that grows spikes
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>
#include "GW3D.H"

/* ---------------- functions ---------------- */

#define FN(n) static __typeof__(&n) p_##n;
#define GL10(X) X(glClear) X(glClearColor) X(glViewport) X(glEnable) X(glDisable) X(glMatrixMode) X(glLoadMatrixf) \
    X(glLightfv) X(glLightModelfv) X(glMaterialfv) X(glMaterialf) X(glColor3f) X(glBegin) X(glEnd) X(glVertex3fv) \
    X(glNormal3fv) X(glTexCoord2fv) X(glTexImage2D) X(glTexParameteri) X(glTexEnvi) X(glGetString) X(glGetIntegerv) \
    X(glNewList) X(glEndList) X(glCallList) X(glDeleteLists) X(glPixelStorei) X(glGetError) X(glFlush) X(glLoadIdentity)
#define GL11(X) X(glDrawElements) X(glGenTextures) X(glBindTexture) X(glDrawArrays)
GL10(FN)
GL11(FN)
#undef FN
#define FN(t, n) static t p_##n;
#define GL20(X) X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource) \
    X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
    X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
    X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
    X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv) X(PFNGLUNIFORM1FPROC, glUniform1f) \
    X(PFNGLUNIFORM1IPROC, glUniform1i) X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation) \
    X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLBINDBUFFERPROC, glBindBuffer) X(PFNGLBUFFERDATAPROC, glBufferData) \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)
#define GL30(X) X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)
GL20(FN)
GL30(FN)
#undef FN
static PFNGLPATCHPARAMETERIPROC p_glPatchParameteri;

static HMODULE lib;
static HDC dc;
static HGLRC rc;
static __typeof__(&wglCreateContext) p_wglCreateContext;
static __typeof__(&wglMakeCurrent) p_wglMakeCurrent;
static __typeof__(&wglDeleteContext) p_wglDeleteContext;
static __typeof__(&wglGetProcAddress) p_wglGetProcAddress;
static __typeof__(&ChoosePixelFormat) p_ChoosePixelFormat;
static __typeof__(&SetPixelFormat) p_SetPixelFormat;
static __typeof__(&DescribePixelFormat) p_DescribePixelFormat;
static __typeof__(&SwapBuffers) p_SwapBuffers;

static int gl_error(const char *what)
{
    GLenum e = p_glGetError();
    if (!e) return 0;
    say(l_note, "OpenGL error %X (%s)", e, what);
    return 1;
}

/* a pixel format and a context; the driver's strings */
static int gl_start(void)
{
    HMODULE g = GetModuleHandleA("GDI32.DLL");
    PIXELFORMATDESCRIPTOR f;
    const char *v;
    int pf, i, miss = 0;

    if (!lib) {
        lib = LoadLibraryA("OPENGL32.DLL");
        if (!lib) {
            say(l_note, "OPENGL32.DLL is not on this computer.");
            return 0;
        }
#define FN(n) if (!(p_##n = (__typeof__(&n))(void *)GetProcAddress(lib, #n))) miss++;
        GL10(FN)
        FN(wglCreateContext) FN(wglMakeCurrent) FN(wglDeleteContext)
#undef FN
#define FN(n) p_##n = (__typeof__(&n))(void *)GetProcAddress(lib, #n);
        GL11(FN)
        FN(wglGetProcAddress)
#undef FN
        /* NT 3.1 has these in the OPENGL32.DLL of WINVBE, not in GDI32 */
#define FN(n) p_##n = (__typeof__(&n))(void *)GetProcAddress(g, #n); \
              if (!p_##n) p_##n = (__typeof__(&n))(void *)GetProcAddress(lib, #n); \
              if (!p_##n) miss++;
        FN(ChoosePixelFormat) FN(SetPixelFormat) FN(DescribePixelFormat) FN(SwapBuffers)
#undef FN
        if (miss) {
            say(l_note, "OPENGL32.DLL has not every function of OpenGL 1.0 (%d missing).", miss);
            FreeLibrary(lib);
            lib = NULL;
            return 0;
        }
    }
    dc = GetDC(view);
    memset(&f, 0, sizeof(f));
    f.nSize = sizeof(f);
    f.nVersion = 1;
    f.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    f.iPixelType = PFD_TYPE_RGBA;
    f.cColorBits = 24;
    f.cDepthBits = 24;
    pf = p_ChoosePixelFormat(dc, &f);
    if (!pf || !p_SetPixelFormat(dc, pf, &f)) {
        say(l_note, "No pixel format for OpenGL (error %d).", (int)GetLastError());
        return 0;
    }
    p_DescribePixelFormat(dc, pf, sizeof(f), &f);
    rc = p_wglCreateContext(dc);
    if (!rc || !p_wglMakeCurrent(dc, rc)) {
        say(l_note, "No OpenGL context (error %d).", (int)GetLastError());
        return 0;
    }
    if (p_wglGetProcAddress) {
        PFNWGLSWAPINTERVALEXTPROC si = (PFNWGLSWAPINTERVALEXTPROC)(void *)p_wglGetProcAddress("wglSwapIntervalEXT");
        if (si) si(vsync);
    }
    v = (const char *)p_glGetString(GL_VERSION);
    say(l_api, "OpenGL %s, %d bits color, %d bits depth%s", (LPSTR)(v ? v : "?"), f.cColorBits, f.cDepthBits,
        (LPSTR)(f.dwFlags & PFD_GENERIC_FORMAT ? f.dwFlags & PFD_GENERIC_ACCELERATED ? " (MCD)" : " (GDI Generic)" : ""));
    v = (const char *)p_glGetString(GL_RENDERER);
    i = slen(v ? v : "");
    say(l_dev, "%s, %s", (LPSTR)(i ? v : "?"), (LPSTR)(p_glGetString(GL_VENDOR)));
    return 1;
}

static void gl_stop(void)
{
    if (rc) {
        p_wglMakeCurrent(NULL, NULL);
        p_wglDeleteContext(rc);
        rc = NULL;
    }
    if (dc) {
        ReleaseDC(view, dc);
        dc = NULL;
    }
}

static int gl_version(void)             /* 21, 46 */
{
    const char *v = (const char *)p_glGetString(GL_VERSION);
    int a;
    if (!v) return 0;
    a = num(&v);
    if (*v == '.') v++;
    return a * 10 + (*v >= '0' && *v <= '9' ? *v - '0' : 0);
}

/* ---------------- OpenGL 1 ---------------- */

static void rgba(BYTE *b)               /* the texture in OpenGL's order */
{
    int i;
    for (i = 0; i < TEXN * TEXN; i++, b += 4) {
        b[0] = (BYTE)(tex[i] >> 16); b[1] = (BYTE)(tex[i] >> 8); b[2] = (BYTE)tex[i]; b[3] = 255;
    }
}

static void mesh10(int list, const VTX *v, const WORD *ix, int n)
{
    int i;
    p_glNewList(list, GL_COMPILE);
    p_glBegin(GL_TRIANGLES);
    for (i = 0; i < n; i++) {
        const VTX *p = &v[ix[i]];
        p_glTexCoord2fv(&p->u);
        p_glNormal3fv(&p->nx);
        p_glVertex3fv(&p->x);
    }
    p_glEnd();
    p_glEndList();
}

static int gl1_start(void)
{
    static const GLfloat lpos[4] = { LX, LY, LZ, 0 }, white[4] = { 1, 1, 1, 1 }, dim[4] = { 0.18f, 0.18f, 0.22f, 1 };
    static BYTE pic[TEXN * TEXN * 4];
    float m[16];

    if (!gl_start()) return 0;
    p_glClearColor(CLEAR_R, CLEAR_G, CLEAR_B, 1);
    p_glViewport(0, 0, vw, vh);
    p_glEnable(GL_DEPTH_TEST);
    p_glEnable(GL_LIGHTING);
    p_glEnable(GL_LIGHT0);
    p_glMatrixMode(GL_PROJECTION);
    m_persp(m, (float)vw / vh, 0, 0);
    p_glLoadMatrixf(m);
    p_glMatrixMode(GL_MODELVIEW);
    p_glLoadIdentity();
    p_glLightfv(GL_LIGHT0, GL_POSITION, lpos);
    p_glLightfv(GL_LIGHT0, GL_DIFFUSE, white);
    p_glLightfv(GL_LIGHT0, GL_SPECULAR, white);
    p_glLightModelfv(GL_LIGHT_MODEL_AMBIENT, white);
    p_glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT, dim);
    p_glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, dim);
    p_glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 30);
    rgba(pic);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    p_glTexImage2D(GL_TEXTURE_2D, 0, 3, TEXN, TEXN, 0, GL_RGBA, GL_UNSIGNED_BYTE, pic);
    mesh10(1, cube, cubei, NCUBEI);
    mesh10(2, ring, ringi, NRINGI);
    return !gl_error("setup");
}

static int gl1_frame(float t)
{
    static const GLfloat white[4] = { 1, 1, 1, 1 }, gold[4] = { 1.0f, 0.68f, 0.16f, 1 };
    float m[16];

    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    m_model(m, t, 0);
    p_glLoadMatrixf(m);
    p_glEnable(GL_TEXTURE_2D);
    p_glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, white);
    p_glCallList(1);
    m_model(m, t, 1);
    p_glLoadMatrixf(m);
    p_glDisable(GL_TEXTURE_2D);
    p_glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, gold);
    p_glCallList(2);
    if (gl_error("drawing")) return 0;
    return p_SwapBuffers(dc);
}

const SCENE s_gl1 = { gl1_start, gl1_frame, gl_stop };

/* ---------------- OpenGL with shaders ---------------- */

static GLuint prog, vbo[4], vao[2];
static GLint u_mvp, u_mv, u_ring, u_time;
static int core;                        /* a core profile: vertex array objects are needed */

static int load20(void)
{
    int miss = 0;
    if (!p_wglGetProcAddress) return 0;
#define FN(t, n) if (!(p_##n = (t)(void *)p_wglGetProcAddress(#n))) miss++;
    GL20(FN)
#undef FN
#define FN(t, n) p_##n = (t)(void *)p_wglGetProcAddress(#n);
    GL30(FN)
    FN(PFNGLPATCHPARAMETERIPROC, glPatchParameteri)
#undef FN
    return !miss && p_glDrawElements && p_glGenTextures && p_glBindTexture;
}

/* the newest core context the driver makes, instead of the first one */
static void newest(void)
{
    static const BYTE v[] = { 46, 45, 44, 43, 42, 41, 40, 33, 32 };
    PFNWGLCREATECONTEXTATTRIBSARBPROC cc = p_wglGetProcAddress ?
        (PFNWGLCREATECONTEXTATTRIBSARBPROC)(void *)p_wglGetProcAddress("wglCreateContextAttribsARB") : NULL;
    int i;
    core = 0;
    if (!cc) return;
    for (i = 0; i < (int)sizeof(v); i++) {
        int a[] = { WGL_CONTEXT_MAJOR_VERSION_ARB, v[i] / 10, WGL_CONTEXT_MINOR_VERSION_ARB, v[i] % 10,
                    WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0 };
        HGLRC n = cc(dc, NULL, a);
        if (n && p_wglMakeCurrent(dc, n)) {
            PFNWGLSWAPINTERVALEXTPROC si = (PFNWGLSWAPINTERVALEXTPROC)(void *)p_wglGetProcAddress("wglSwapIntervalEXT");
            p_wglDeleteContext(rc);
            rc = n;
            core = 1;
            if (si) si(vsync);
            return;
        }
        if (n) p_wglDeleteContext(n);
    }
    p_wglMakeCurrent(dc, rc);
}

static int shader(GLenum type, const char *what, const char *head, const char *body)
{
    const GLchar *s[2];
    GLuint h = p_glCreateShader(type);
    GLint ok = 0;
    char log[200];
    s[0] = head; s[1] = body;
    p_glShaderSource(h, 2, s, NULL);
    p_glCompileShader(h);
    p_glGetShaderiv(h, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        log[0] = 0;
        p_glGetShaderInfoLog(h, sizeof(log), NULL, log);
        say(l_note, "%s shader: %s", (LPSTR)what, (LPSTR)log);
        return 0;
    }
    p_glAttachShader(prog, h);
    return 1;
}

static int link_program(void)
{
    GLint ok = 0;
    char log[200];
    p_glBindAttribLocation(prog, 0, "apos");
    p_glBindAttribLocation(prog, 1, "anorm");
    p_glBindAttribLocation(prog, 2, "auv");
    p_glLinkProgram(prog);
    p_glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        log[0] = 0;
        p_glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        say(l_note, "The program did not link: %s", (LPSTR)log);
        return 0;
    }
    p_glUseProgram(prog);
    u_mvp = p_glGetUniformLocation(prog, "mvp");
    u_mv = p_glGetUniformLocation(prog, "mv");
    u_ring = p_glGetUniformLocation(prog, "ring");
    u_time = p_glGetUniformLocation(prog, "time");
    return 1;
}

static void attribs(void)
{
    p_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(VTX), (void *)offsetof(VTX, x));
    p_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(VTX), (void *)offsetof(VTX, nx));
    p_glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(VTX), (void *)offsetof(VTX, u));
    p_glEnableVertexAttribArray(0);
    p_glEnableVertexAttribArray(1);
    p_glEnableVertexAttribArray(2);
}

/* GLSL 1.10 to 4.60: the words that changed are macros */
static const char vs20[] =
    "ATTR vec3 apos; ATTR vec3 anorm; ATTR vec2 auv;\n"
    "uniform mat4 mvp; uniform mat4 mv;\n"
    "VOUT vec3 n; VOUT vec3 p; VOUT vec2 uv;\n"
    "void main() {\n"
    "  gl_Position = mvp * vec4(apos, 1.0);\n"
    "  p = (mv * vec4(apos, 1.0)).xyz;\n"
    "  n = (mv * vec4(anorm, 0.0)).xyz;\n"
    "  uv = auv;\n"
    "}\n";
static const char fs20[] =
    "FIN vec3 n; FIN vec3 p; FIN vec2 uv;\n"
    "uniform sampler2D tex; uniform float ring;\n"
    "void main() {\n"
    "  vec3 N = normalize(n), L = vec3(0.324443, 0.486664, 0.811107), V = normalize(-p);\n"
    "  vec3 c = TEX(tex, uv).rgb;\n"
    "  if (ring > 0.5) {\n"
    "    float s = fract(uv.x + uv.y * 2.0);\n"
    "    c = mix(vec3(1.0, 0.62, 0.10), vec3(0.86, 0.12, 0.10), smoothstep(0.46, 0.50, s) - smoothstep(0.96, 1.0, s));\n"
    "  }\n"
    "  float d = max(dot(N, L), 0.0), s = pow(max(dot(N, normalize(L + V)), 0.0), 48.0);\n"
    "  FRAG = vec4(c * (0.16 + 0.84 * d) + vec3(0.6) * s, 1.0);\n"
    "}\n";

static void texture20(void)
{
    static BYTE pic[TEXN * TEXN * 4];
    GLuint t;
    rgba(pic);
    p_glGenTextures(1, &t);
    p_glBindTexture(GL_TEXTURE_2D, t);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEXN, TEXN, 0, GL_RGBA, GL_UNSIGNED_BYTE, pic);
}

static int gl2_start(void)
{
    char head[320], line[256];
    const char *v;
    int glsl, i;

    if (!gl_start()) return 0;
    if (gl_version() < 20 || !load20()) {
        say(l_note, "Shaders need OpenGL 2.0: this driver has %s.", (LPSTR)p_glGetString(GL_VERSION));
        return 0;
    }
    newest();
    if (core && !load20()) {
        say(l_note, "The core profile lacks functions.");
        return 0;
    }
    v = (const char *)p_glGetString(GL_SHADING_LANGUAGE_VERSION);
    say(line, "OpenGL %s, GLSL %s", (LPSTR)p_glGetString(GL_VERSION), (LPSTR)(v ? v : "?"));
    lstrcpyA(l_api, line);
    glsl = v ? num(&v) * 100 : 110;
    if (v && *v == '.') { v++; glsl += num(&v); }
    if (glsl < 130)
        wsprintfA(head, "#version %d\n#define ATTR attribute\n#define VOUT varying\n#define FIN varying\n"
                  "#define TEX texture2D\n#define FRAG gl_FragColor\n", glsl < 120 ? 110 : 120);
    else
        wsprintfA(head, "#version %d%s\n#define ATTR in\n#define VOUT out\n#define FIN in\n#define TEX texture\n", glsl,
                  (LPSTR)(glsl >= 150 && core ? " core" : ""));
    prog = p_glCreateProgram();
    if (!shader(GL_VERTEX_SHADER, "Vertex", head, vs20)) return 0;
    if (glsl >= 130) lstrcatA(head, "out vec4 FRAG;\n");
    if (!shader(GL_FRAGMENT_SHADER, "Fragment", head, fs20) || !link_program()) return 0;
    texture20();
    p_glUniform1i(p_glGetUniformLocation(prog, "tex"), 0);
    p_glGenBuffers(4, vbo);
    if (p_glGenVertexArrays && core) p_glGenVertexArrays(2, vao);
    for (i = 0; i < 2; i++) {
        if (core) p_glBindVertexArray(vao[i]);
        p_glBindBuffer(GL_ARRAY_BUFFER, vbo[i * 2]);
        p_glBufferData(GL_ARRAY_BUFFER, i ? sizeof(ring) : sizeof(cube), i ? ring : cube, GL_STATIC_DRAW);
        p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[i * 2 + 1]);
        p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, i ? sizeof(ringi) : sizeof(cubei), i ? ringi : cubei, GL_STATIC_DRAW);
        attribs();
    }
    p_glClearColor(CLEAR_R, CLEAR_G, CLEAR_B, 1);
    p_glViewport(0, 0, vw, vh);
    p_glEnable(GL_DEPTH_TEST);
    return !gl_error("setup");
}

static int gl2_frame(float t)
{
    float mv[16], pr[16], mvp[16];
    int i;

    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    m_persp(pr, (float)vw / vh, 0, 0);
    for (i = 0; i < 2; i++) {
        m_model(mv, t, i);
        m_mul(mvp, pr, mv);
        p_glUniformMatrix4fv(u_mvp, 1, GL_FALSE, mvp);
        p_glUniformMatrix4fv(u_mv, 1, GL_FALSE, mv);
        p_glUniform1f(u_ring, (float)i);
        if (core) p_glBindVertexArray(vao[i]);
        else {
            p_glBindBuffer(GL_ARRAY_BUFFER, vbo[i * 2]);
            p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[i * 2 + 1]);
            attribs();
        }
        p_glDrawElements(GL_TRIANGLES, i ? NRINGI : NCUBEI, GL_UNSIGNED_SHORT, NULL);
    }
    if (gl_error("drawing")) return 0;
    return p_SwapBuffers(dc);
}

const SCENE s_gl2 = { gl2_start, gl2_frame, gl_stop };

/* ---------------- OpenGL 4 ---------------- */

static const char vs40[] = "in vec3 apos; out vec3 vp; void main() { vp = apos; }\n";
static const char tc40[] =
    "layout(vertices = 3) out; in vec3 vp[]; out vec3 cp[];\n"
    "void main() {\n"
    "  cp[gl_InvocationID] = vp[gl_InvocationID];\n"
    "  gl_TessLevelInner[0] = 9.0; gl_TessLevelOuter[0] = gl_TessLevelOuter[1] = gl_TessLevelOuter[2] = 9.0;\n"
    "}\n";
static const char te40[] =
    "layout(triangles, equal_spacing, ccw) in; in vec3 cp[]; out vec3 ep; out float eh; uniform float time;\n"
    "void main() {\n"
    "  vec3 d = normalize(gl_TessCoord.x * cp[0] + gl_TessCoord.y * cp[1] + gl_TessCoord.z * cp[2]);\n"
    "  float h = sin(d.x * 7.0 + time * 1.7) * sin(d.y * 7.0 + time * 1.1) * sin(d.z * 7.0 - time);\n"
    "  eh = h; ep = d * (1.35 + 0.42 * h);\n"
    "}\n";
static const char gs40[] =
    "layout(triangles) in; layout(triangle_strip, max_vertices = 3) out;\n"
    "in vec3 ep[]; in float eh[]; uniform mat4 mvp; uniform mat4 mv; out vec3 n; out vec3 b; out float h;\n"
    "void main() {\n"
    "  vec3 f = normalize(mat3(mv) * cross(ep[1] - ep[0], ep[2] - ep[0]));\n"
    "  for (int i = 0; i < 3; i++) {\n"
    "    n = f; h = eh[i]; b = vec3(i == 0, i == 1, i == 2); gl_Position = mvp * vec4(ep[i], 1.0); EmitVertex();\n"
    "  }\n"
    "  EndPrimitive();\n"
    "}\n";
static const char fs40[] =
    "in vec3 n; in vec3 b; in float h; out vec4 FRAG;\n"
    "void main() {\n"
    "  vec3 c = mix(vec3(0.05, 0.30, 0.85), vec3(1.0, 0.55, 0.08), smoothstep(-0.7, 0.7, h));\n"
    "  float d = abs(dot(normalize(n), vec3(0.324443, 0.486664, 0.811107)));\n"
    "  float e = min(b.x, min(b.y, b.z)), w = fwidth(e);\n"
    "  FRAG = vec4(mix(vec3(0.9, 0.95, 1.0), c * (0.2 + 0.8 * d), smoothstep(0.0, 1.4 * w, e)), 1.0);\n"
    "}\n";

static int gl4_start(void)
{
    static const signed char ico[12][3] = { { -1, 0, 2 }, { 1, 0, 2 }, { -1, 0, -2 }, { 1, 0, -2 }, { 0, 2, 1 }, { 0, 2, -1 },
        { 0, -2, 1 }, { 0, -2, -1 }, { 2, 1, 0 }, { -2, 1, 0 }, { 2, -1, 0 }, { -2, -1, 0 } };      /* 2 stands for 1.618 */
    static const BYTE tri[60] = { 0,4,1, 0,9,4, 9,5,4, 4,5,8, 4,8,1, 8,10,1, 8,3,10, 5,3,8, 5,2,3, 2,7,3, 7,10,3, 7,6,10,
        7,11,6, 11,0,6, 0,1,6, 6,1,10, 9,0,11, 9,11,2, 9,2,5, 7,2,11 };
    static float pos[60 * 3];
    char head[80], line[256];
    int i, j, v;

    if (!gl_start()) return 0;
    if (gl_version() >= 30) newest();
    v = gl_version();
    if (v < 40 || !load20() || !p_glPatchParameteri || !p_glGenVertexArrays) {
        if (simd_why()) say(l_note, "OpenGL 4.6 needs SSE2: %s.", (LPSTR)simd_why());
        else say(l_note, "Tessellation needs OpenGL 4.0: this driver has %s.", (LPSTR)p_glGetString(GL_VERSION));
        l_api[0] = 0;
        return 0;
    }
    say(line, "OpenGL %s, GLSL %s", (LPSTR)p_glGetString(GL_VERSION), (LPSTR)p_glGetString(GL_SHADING_LANGUAGE_VERSION));
    lstrcpyA(l_api, line);
    lstrcpyA(head, "#version 400 core\n");
    prog = p_glCreateProgram();
    if (!shader(GL_VERTEX_SHADER, "Vertex", head, vs40) || !shader(GL_TESS_CONTROL_SHADER, "Tessellation control", head, tc40) ||
        !shader(GL_TESS_EVALUATION_SHADER, "Tessellation evaluation", head, te40) ||
        !shader(GL_GEOMETRY_SHADER, "Geometry", head, gs40) || !shader(GL_FRAGMENT_SHADER, "Fragment", head, fs40) ||
        !link_program()) return 0;
    for (i = 0; i < 60; i++)
        for (j = 0; j < 3; j++) {
            int k = ico[tri[i]][j];
            pos[i * 3 + j] = k == 2 ? 1.618034f : k == -2 ? -1.618034f : (float)k;
        }
    p_glGenVertexArrays(1, vao);
    p_glBindVertexArray(vao[0]);
    p_glGenBuffers(1, vbo);
    p_glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
    p_glBufferData(GL_ARRAY_BUFFER, sizeof(pos), pos, GL_STATIC_DRAW);
    p_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, NULL);
    p_glEnableVertexAttribArray(0);
    p_glPatchParameteri(GL_PATCH_VERTICES, 3);
    p_glClearColor(CLEAR_R, CLEAR_G, CLEAR_B, 1);
    p_glViewport(0, 0, vw, vh);
    p_glEnable(GL_DEPTH_TEST);
    return !gl_error("setup");
}

static int gl4_frame(float t)
{
    float mv[16], pr[16], mvp[16];

    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    m_persp(pr, (float)vw / vh, 0, 0);
    m_model(mv, t * 0.5f, 0);
    m_mul(mvp, pr, mv);
    p_glUniformMatrix4fv(u_mvp, 1, GL_FALSE, mvp);
    p_glUniformMatrix4fv(u_mv, 1, GL_FALSE, mv);
    p_glUniform1f(u_time, t);
    p_glDrawArrays(GL_PATCHES, 0, 60);
    if (gl_error("drawing")) return 0;
    return p_SwapBuffers(dc);
}

const SCENE s_gl4 = { gl4_start, gl4_frame, gl_stop };
