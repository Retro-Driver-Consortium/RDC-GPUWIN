/*
 * GWGLES.C - LIBGLES1.DLL and LIBGLES2.DLL: OpenGL ES on the OpenGL that is
 * installed. BUILD.PY makes a jump for each function; the first call finds
 * where it goes: the driver's function of that name (wglGetProcAddress),
 * OPENGL32.DLL's, or, where the context is not an OpenGL ES one (GWEGL.C asks
 * the driver for one first), the functions here:
 *   ES 1: fixed point numbers and the float forms of the matrix functions
 *   ES 2: shaders of the ES language for GLSL 1.20, precisions, the limits
 *         that OpenGL counts in floats
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#if GW_ES == 1
#define GL_API
#include <GLES/gl.h>
#else
#define GL_APICALL
#define GL_GLES_PROTOTYPES 0
#include <GLES3/gl32.h>
#endif

extern FARPROC gw_gl[];
extern const FARPROC gw_none[], gw_own[];
extern const char gw_names[];
static HMODULE ogl, egl;
static PROC (WINAPI *p_gpa)(LPCSTR);
static HGLRC (WINAPI *p_cur)(void);
static int (WINAPI *p_native)(void);

void *memset(void *d, int c, size_t n) { BYTE *p = d; while (n--) *p++ = (BYTE)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { BYTE *p = d; const BYTE *q = s; while (n--) *p++ = *q++; return d; }

/* a function of OpenGL itself, by the name given */
static FARPROC gl(const char *n)
{
    FARPROC f;
    if (!ogl) {
        ogl = LoadLibraryA("OPENGL32.DLL");
        if (!ogl) return NULL;
        p_gpa = (void *)GetProcAddress(ogl, "wglGetProcAddress");
        p_cur = (void *)GetProcAddress(ogl, "wglGetCurrentContext");
    }
    f = GetProcAddress(ogl, n);
    if (!f && p_gpa) f = (FARPROC)p_gpa(n);
    return (UINT_PTR)f <= 3 ? NULL : f;
}

FARPROC WINAPI gw_find(DWORD i)
{
    const char *n = gw_names;
    FARPROC f;
    DWORD k = i;

    while (k--) { while (*n) n++; n++; }
    gl("glGetError");
    if (!p_cur || !p_cur()) return gw_none[i];          /* no context yet: ask again at the next call */
    if (!egl) {
        egl = LoadLibraryA("LIBEGL.DLL");
        if (egl) p_native = (void *)GetProcAddress(egl, "GwEglNative");
    }
    f = gw_own[i] && !(p_native && p_native()) ? gw_own[i] : gl(n);
    if (!f) f = gw_own[i];
    if (!f) return gw_none[i];
    gw_gl[i] = f;
    return f;
}

BOOL WINAPI GwEntry(HINSTANCE h, DWORD why, LPVOID r)
{
    (void)h; (void)why; (void)r;
    return TRUE;
}

#define ES(ret, name, args) ret WINAPI es_##name args
#define GLF(name, args) static void (WINAPI *f) args; if (!f) f = (void *)gl(#name); if (f) f
#define GLD(name) static void (WINAPI *f)(double); if (!f) f = (void *)gl(#name); if (f) f

#if GW_ES == 1
#define X(v) ((float)(v) * (1.0f / 65536))
#define D(v) ((double)(v) * (1.0 / 65536))
static GLfixed fx(float v)
{
    float x = v * 65536;
    return x >= 2147483520.0f ? 0x7FFFFFFF : x <= -2147483648.0f ? (GLfixed)0x80000000 : (GLfixed)(x + (x < 0 ? -0.5f : 0.5f));
}
/* values that are names, not numbers, stay as they are in fixed point calls */
static int is_name(GLenum p)
{
    return p == GL_FOG_MODE || p == GL_TEXTURE_MIN_FILTER || p == GL_TEXTURE_MAG_FILTER || p == GL_TEXTURE_WRAP_S || p == GL_TEXTURE_WRAP_T ||
           p == GL_GENERATE_MIPMAP || p == GL_TEXTURE_ENV_MODE || (p >= 0x8571 && p <= 0x8572) || (p >= 0x8580 && p <= 0x859A) ||
           p == GL_COORD_REPLACE_OES || p == GL_LIGHT_MODEL_TWO_SIDE;
}
static int count(GLenum p)      /* numbers behind a pointer */
{
    switch (p) {
    case GL_AMBIENT: case GL_DIFFUSE: case GL_SPECULAR: case GL_EMISSION: case GL_AMBIENT_AND_DIFFUSE: case GL_POSITION:
    case GL_FOG_COLOR: case GL_LIGHT_MODEL_AMBIENT: case GL_TEXTURE_ENV_COLOR: return 4;
    case GL_SPOT_DIRECTION: case GL_POINT_DISTANCE_ATTENUATION: return 3;
    }
    return 1;
}
static void many(GLfloat *o, GLenum p, const GLfixed *v)
{
    int i, n = count(p);
    for (i = 0; i < n; i++) o[i] = is_name(p) ? (float)v[i] : X(v[i]);
}

ES(void, Frustumf, (GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat z))
{ GLF(glFrustum, (double, double, double, double, double, double))(l, r, b, t, n, z); }
ES(void, Orthof, (GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat z))
{ GLF(glOrtho, (double, double, double, double, double, double))(l, r, b, t, n, z); }
ES(void, Frustumx, (GLfixed l, GLfixed r, GLfixed b, GLfixed t, GLfixed n, GLfixed z))
{ GLF(glFrustum, (double, double, double, double, double, double))(D(l), D(r), D(b), D(t), D(n), D(z)); }
ES(void, Orthox, (GLfixed l, GLfixed r, GLfixed b, GLfixed t, GLfixed n, GLfixed z))
{ GLF(glOrtho, (double, double, double, double, double, double))(D(l), D(r), D(b), D(t), D(n), D(z)); }
ES(void, ClipPlanef, (GLenum p, const GLfloat *q))
{ double d[4]; int i; for (i = 0; i < 4; i++) d[i] = q[i]; { GLF(glClipPlane, (GLenum, const double *))(p, d); } }
ES(void, ClipPlanex, (GLenum p, const GLfixed *q))
{ double d[4]; int i; for (i = 0; i < 4; i++) d[i] = D(q[i]); { GLF(glClipPlane, (GLenum, const double *))(p, d); } }
ES(void, GetClipPlanef, (GLenum p, GLfloat *q))
{ double d[4] = { 0, 0, 0, 0 }; int i; { GLF(glGetClipPlane, (GLenum, double *))(p, d); } for (i = 0; i < 4; i++) q[i] = (float)d[i]; }
ES(void, GetClipPlanex, (GLenum p, GLfixed *q))
{ double d[4] = { 0, 0, 0, 0 }; int i; { GLF(glGetClipPlane, (GLenum, double *))(p, d); } for (i = 0; i < 4; i++) q[i] = fx((float)d[i]); }
ES(void, AlphaFuncx, (GLenum a, GLfixed r)) { GLF(glAlphaFunc, (GLenum, GLfloat))(a, X(r)); }
ES(void, ClearColorx, (GLfixed r, GLfixed g, GLfixed b, GLfixed a)) { GLF(glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))(X(r), X(g), X(b), X(a)); }
ES(void, ClearDepthx, (GLfixed d)) { GLD(glClearDepth)(D(d)); }
ES(void, Color4x, (GLfixed r, GLfixed g, GLfixed b, GLfixed a)) { GLF(glColor4f, (GLfloat, GLfloat, GLfloat, GLfloat))(X(r), X(g), X(b), X(a)); }
ES(void, DepthRangex, (GLfixed n, GLfixed f_)) { GLF(glDepthRange, (double, double))(D(n), D(f_)); }
ES(void, Fogx, (GLenum p, GLfixed v)) { GLF(glFogf, (GLenum, GLfloat))(p, is_name(p) ? (float)v : X(v)); }
ES(void, Fogxv, (GLenum p, const GLfixed *v)) { GLfloat o[4]; many(o, p, v); { GLF(glFogfv, (GLenum, const GLfloat *))(p, o); } }
ES(void, GetFixedv, (GLenum p, GLfixed *v))
{
    GLfloat o[16];
    int i, n;
    for (i = 0; i < 16; i++) o[i] = 1e30f;
    { GLF(glGetFloatv, (GLenum, GLfloat *))(p, o); }
    n = p == GL_MODELVIEW_MATRIX || p == GL_PROJECTION_MATRIX || p == GL_TEXTURE_MATRIX ? 16 : 4;
    for (i = 0; i < n && o[i] != 1e30f; i++) v[i] = fx(o[i]);
}
ES(void, GetLightxv, (GLenum l, GLenum p, GLfixed *v))
{ GLfloat o[4]; int i; { GLF(glGetLightfv, (GLenum, GLenum, GLfloat *))(l, p, o); } for (i = 0; i < count(p); i++) v[i] = fx(o[i]); }
ES(void, GetMaterialxv, (GLenum l, GLenum p, GLfixed *v))
{ GLfloat o[4]; int i; { GLF(glGetMaterialfv, (GLenum, GLenum, GLfloat *))(l, p, o); } for (i = 0; i < count(p); i++) v[i] = fx(o[i]); }
ES(void, GetTexEnvxv, (GLenum l, GLenum p, GLfixed *v))
{ GLfloat o[4]; int i; { GLF(glGetTexEnvfv, (GLenum, GLenum, GLfloat *))(l, p, o); } for (i = 0; i < count(p); i++) v[i] = is_name(p) ? (GLfixed)o[i] : fx(o[i]); }
ES(void, GetTexParameterxv, (GLenum l, GLenum p, GLfixed *v))
{ GLfloat o[4]; { GLF(glGetTexParameterfv, (GLenum, GLenum, GLfloat *))(l, p, o); } v[0] = is_name(p) ? (GLfixed)o[0] : fx(o[0]); }
ES(void, LightModelx, (GLenum p, GLfixed v)) { GLF(glLightModelf, (GLenum, GLfloat))(p, is_name(p) ? (float)v : X(v)); }
ES(void, LightModelxv, (GLenum p, const GLfixed *v)) { GLfloat o[4]; many(o, p, v); { GLF(glLightModelfv, (GLenum, const GLfloat *))(p, o); } }
ES(void, Lightx, (GLenum l, GLenum p, GLfixed v)) { GLF(glLightf, (GLenum, GLenum, GLfloat))(l, p, X(v)); }
ES(void, Lightxv, (GLenum l, GLenum p, const GLfixed *v)) { GLfloat o[4]; many(o, p, v); { GLF(glLightfv, (GLenum, GLenum, const GLfloat *))(l, p, o); } }
ES(void, LineWidthx, (GLfixed w)) { GLF(glLineWidth, (GLfloat))(X(w)); }
ES(void, LoadMatrixx, (const GLfixed *m)) { GLfloat o[16]; int i; for (i = 0; i < 16; i++) o[i] = X(m[i]); { GLF(glLoadMatrixf, (const GLfloat *))(o); } }
ES(void, MultMatrixx, (const GLfixed *m)) { GLfloat o[16]; int i; for (i = 0; i < 16; i++) o[i] = X(m[i]); { GLF(glMultMatrixf, (const GLfloat *))(o); } }
ES(void, Materialx, (GLenum l, GLenum p, GLfixed v)) { GLF(glMaterialf, (GLenum, GLenum, GLfloat))(l, p, X(v)); }
ES(void, Materialxv, (GLenum l, GLenum p, const GLfixed *v)) { GLfloat o[4]; many(o, p, v); { GLF(glMaterialfv, (GLenum, GLenum, const GLfloat *))(l, p, o); } }
ES(void, MultiTexCoord4x, (GLenum u, GLfixed s, GLfixed t, GLfixed r, GLfixed q))
{ GLF(glMultiTexCoord4f, (GLenum, GLfloat, GLfloat, GLfloat, GLfloat))(u, X(s), X(t), X(r), X(q)); }
ES(void, Normal3x, (GLfixed x, GLfixed y, GLfixed z)) { GLF(glNormal3f, (GLfloat, GLfloat, GLfloat))(X(x), X(y), X(z)); }
ES(void, PointParameterx, (GLenum p, GLfixed v)) { GLF(glPointParameterf, (GLenum, GLfloat))(p, X(v)); }
ES(void, PointParameterxv, (GLenum p, const GLfixed *v)) { GLfloat o[4]; many(o, p, v); { GLF(glPointParameterfv, (GLenum, const GLfloat *))(p, o); } }
ES(void, PointSizex, (GLfixed s)) { GLF(glPointSize, (GLfloat))(X(s)); }
ES(void, PolygonOffsetx, (GLfixed a, GLfixed b)) { GLF(glPolygonOffset, (GLfloat, GLfloat))(X(a), X(b)); }
ES(void, Rotatex, (GLfixed a, GLfixed x, GLfixed y, GLfixed z)) { GLF(glRotatef, (GLfloat, GLfloat, GLfloat, GLfloat))(X(a), X(x), X(y), X(z)); }
ES(void, Scalex, (GLfixed x, GLfixed y, GLfixed z)) { GLF(glScalef, (GLfloat, GLfloat, GLfloat))(X(x), X(y), X(z)); }
ES(void, Translatex, (GLfixed x, GLfixed y, GLfixed z)) { GLF(glTranslatef, (GLfloat, GLfloat, GLfloat))(X(x), X(y), X(z)); }
ES(void, SampleCoveragex, (GLclampx v, GLboolean i)) { GLF(glSampleCoverage, (GLfloat, GLboolean))(X(v), i); }
ES(void, TexEnvx, (GLenum t, GLenum p, GLfixed v)) { GLF(glTexEnvf, (GLenum, GLenum, GLfloat))(t, p, is_name(p) ? (float)v : X(v)); }
ES(void, TexEnvxv, (GLenum t, GLenum p, const GLfixed *v)) { GLfloat o[4]; many(o, p, v); { GLF(glTexEnvfv, (GLenum, GLenum, const GLfloat *))(t, p, o); } }
ES(void, TexParameterx, (GLenum t, GLenum p, GLfixed v)) { GLF(glTexParameterf, (GLenum, GLenum, GLfloat))(t, p, is_name(p) ? (float)v : X(v)); }
ES(void, TexParameterxv, (GLenum t, GLenum p, const GLfixed *v)) { GLfloat o[4]; many(o, p, v); { GLF(glTexParameterf, (GLenum, GLenum, GLfloat))(t, p, o[0]); } }
/* arrays of points' sizes are OpenGL ES's alone */
ES(void, PointSizePointerOES, (GLenum type, GLsizei stride, const void *p)) { (void)type; (void)stride; (void)p; }
#endif /* 1 */

#if GW_ES == 2
static const GLubyte *text(GLenum n)
{
    static const GLubyte *(WINAPI *f)(GLenum);
    if (!f) f = (void *)gl("glGetString");
    return f ? f(n) : NULL;
}

static int part(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

/* the word w is there, whole */
static int starts(const char *s, const char *w)
{
    while (*w) if (*s++ != *w++) return 0;
    return !part(*s);
}

/* a shader of the ES language for GLSL 1.20: the names of precisions become
   nothing, "precision ...;" and "#version 100" leave the text, GL_ES is GW_ES */
ES(void, ShaderSource, (GLuint shader, GLsizei n, const GLchar *const *str, const GLint *len))
{
    static const char head[] = "#version 120\n#define GW_ES 1\n#define GW_FRAGMENT_PRECISION_HIGH 1\n#define lowp\n#define mediump\n#define highp\n"
                               "#line 0\n";
    const char *one[2];
    char *b, *o;
    int i, k, total = 0, c = 0;

    for (i = 0; i < n; i++) total += len && len[i] >= 0 ? len[i] : lstrlenA(str[i]);
    b = HeapAlloc(GetProcessHeap(), 0, total + 1);
    if (!b) return;
    for (i = 0, o = b; i < n; i++) {
        k = len && len[i] >= 0 ? len[i] : lstrlenA(str[i]);
        memcpy(o, str[i], k);
        o += k;
    }
    *o = 0;
    for (o = b; *o; o++)                /* names with GL_ are the compiler's own */
        if (o[0] == 'G' && o[1] == 'L' && o[2] == '_' && (o == b || !part(o[-1])) && (starts(o + 3, "ES") || starts(o + 3, "FRAGMENT_PRECISION_HIGH")))
            o[1] = 'W';
    for (o = b; *o; o++) {
        if (c == 1) { if (*o == '\n') c = 0; continue; }                /* comments */
        if (c == 2) { if (o[0] == '*' && o[1] == '/') { c = 0; o++; } continue; }
        if (o[0] == '/' && o[1] == '/') { c = 1; continue; }
        if (o[0] == '/' && o[1] == '*') { c = 2; o++; continue; }
        if (*o == '#') {
            char *p = o + 1;
            while (*p == ' ' || *p == '\t') p++;
            if (p[0] == 'v' && p[1] == 'e' && p[2] == 'r' && p[3] == 's') while (*o && *o != '\n') *o++ = ' ';
            if (!*o) break;
            continue;
        }
        if (o[0] == 'p' && o[1] == 'r' && o[2] == 'e' && o[3] == 'c' && o[4] == 'i' && o[5] == 's' && o[6] == 'i' && o[7] == 'o' && o[8] == 'n' &&
            (o[9] == ' ' || o[9] == '\t') && (o == b || !part(o[-1]))) {
            while (*o && *o != ';') { if (*o != '\n') *o = ' '; o++; }
            if (*o) *o = ' '; else break;
        }
    }
    one[0] = head;
    one[1] = b;
    { GLF(glShaderSource, (GLuint, GLsizei, const char *const *, const GLint *))(shader, 2, one, NULL); }
    HeapFree(GetProcessHeap(), 0, b);
}
ES(void, GetShaderPrecisionFormat, (GLenum s, GLenum t, GLint *range, GLint *prec))
{
    int whole = t >= 0x8DF3;            /* GL_LOW_INT and on */
    (void)s;
    range[0] = whole ? 24 : 127;
    range[1] = whole ? 24 : 127;
    *prec = whole ? 0 : 23;
}
ES(void, ReleaseShaderCompiler, (void)) { }
ES(void, ShaderBinary, (GLsizei n, const GLuint *s, GLenum f, const void *b, GLsizei l)) { (void)n; (void)s; (void)f; (void)b; (void)l; }
ES(const GLubyte *, GetString, (GLenum n))
{
    if (n == GL_VERSION) return (const GLubyte *)"OpenGL ES 2.0 GPUWIN on OpenGL 2.1";
    if (n == GL_SHADING_LANGUAGE_VERSION) return (const GLubyte *)"OpenGL ES GLSL ES 1.00";
    return text(n);
}
ES(void, GetIntegerv, (GLenum p, GLint *v))
{
    int four = 0;
    switch (p) {
    case GL_MAX_VERTEX_UNIFORM_VECTORS: p = 0x8B4A; four = 1; break;    /* the same limits, counted in floats */
    case GL_MAX_FRAGMENT_UNIFORM_VECTORS: p = 0x8B49; four = 1; break;
    case GL_MAX_VARYING_VECTORS: p = 0x8B4B; four = 1; break;
    case GL_SHADER_COMPILER: *v = 1; return;
    case GL_NUM_SHADER_BINARY_FORMATS: *v = 0; return;
    case GL_SHADER_BINARY_FORMATS: return;
    case GL_IMPLEMENTATION_COLOR_READ_FORMAT: *v = GL_RGBA; return;
    case GL_IMPLEMENTATION_COLOR_READ_TYPE: *v = GL_UNSIGNED_BYTE; return;
    }
    { GLF(glGetIntegerv, (GLenum, GLint *))(p, v); }
    if (four) *v /= 4;
}
#endif /* 2 */

/* ---- both ---- */
ES(void, ClearDepthf, (GLfloat d)) { GLD(glClearDepth)(d); }
ES(void, DepthRangef, (GLfloat n, GLfloat z)) { GLF(glDepthRange, (double, double))(n, z); }
/* ---- end ---- */
