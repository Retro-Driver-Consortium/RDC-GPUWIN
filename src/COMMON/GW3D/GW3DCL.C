/*
 * GW3DCL.C - the OpenCL scene of the 3D test: every pixel is a ray that a
 * kernel follows to the cube (a box with the texture) and the ring (distances
 * to a torus); the picture is read back and goes to the window.
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define CL_TARGET_OPENCL_VERSION 120
#define CL_USE_DEPRECATED_OPENCL_1_2_APIS
#include <CL/cl.h>
#include "GW3D.H"

#define FNS(X) X(clGetPlatformIDs) X(clGetPlatformInfo) X(clGetDeviceIDs) X(clGetDeviceInfo) X(clCreateContext) X(clCreateCommandQueue) \
    X(clCreateBuffer) X(clCreateProgramWithSource) X(clBuildProgram) X(clGetProgramBuildInfo) X(clCreateKernel) X(clSetKernelArg) \
    X(clEnqueueNDRangeKernel) X(clGetEventInfo) X(clReleaseEvent) X(clEnqueueReadBuffer) X(clFinish) X(clReleaseMemObject) X(clReleaseKernel) X(clReleaseProgram) \
    X(clReleaseCommandQueue) X(clReleaseContext)
#define FN(n) static __typeof__(&n) p_##n;
FNS(FN)
#undef FN

static HMODULE lib;
static cl_context ctx;
static cl_command_queue q;
static cl_program prog;
static cl_kernel ker;
static cl_mem out, pic;
static DWORD *bits;

static const char text[] =
    "float2 box(float3 o, float3 d, float s) {\n"
    "  float3 k = 1.0f / d, a = (-s - o) * k, b = (s - o) * k, n = fmin(a, b), f = fmax(a, b);\n"
    "  return (float2)(fmax(fmax(n.x, n.y), n.z), fmin(fmin(f.x, f.y), f.z));\n}\n"
    "float torus(float3 p) { return length((float2)(length(p.xy) - 1.85f, p.z)) - 0.24f; }\n"
    "float3 turn(__constant float *m, float3 v) {\n"            /* into the object's space: the matrix turned over */
    "  return (float3)(dot(v, (float3)(m[0], m[1], m[2])), dot(v, (float3)(m[4], m[5], m[6])), dot(v, (float3)(m[8], m[9], m[10])));\n}\n"
    "__kernel void scene(__global uint *o, __global const uint *tex, __constant float *m, int w, int h) {\n"
    "  int x = get_global_id(0), y = get_global_id(1), i;\n"
    "  float asp = (float)w / h, near = 1e9f;\n"
    "  float3 d = normalize((float3)((2.0f * (x + 0.5f) / w - 1.0f) * asp / 2.1f, (1.0f - 2.0f * (y + 0.5f) / h) / 2.1f, -1.0f));\n"
    "  float3 l = (float3)(0.324443f, 0.486664f, 0.811107f), eye = (float3)(0.0f, 0.0f, 5.2f), c = (float3)(0.055f, 0.070f, 0.135f), n = 0.0f;\n"
    "  float3 p = turn(m, eye), r = turn(m, d), ll = turn(m, l), base = 0.0f;\n"
    "  float2 t = box(p, r, 0.75f);\n"
    "  if (t.x < t.y && t.x > 0.0f) {\n"
    "    float3 a = p + r * t.x, b = fabs(a);\n"
    "    float2 uv = b.x > b.y && b.x > b.z ? a.zy : b.y > b.z ? a.xz : a.xy;\n"
    "    int2 q = clamp(convert_int2((uv / 1.5f + 0.5f) * 64.0f), 0, 63);\n"
    "    uint k = tex[q.y * 64 + q.x];\n"
    "    base = (float3)(k >> 16 & 255, k >> 8 & 255, k & 255) / 255.0f;\n"
    "    n = b.x > b.y && b.x > b.z ? (float3)(sign(a.x), 0.0f, 0.0f) : b.y > b.z ? (float3)(0.0f, sign(a.y), 0.0f) : (float3)(0.0f, 0.0f, sign(a.z));\n"
    "    n.xyz = (float3)(dot(n, ll), 0.0f, 0.0f);\n    near = t.x;\n  }\n"
    "  m += 16;\n  p = turn(m, eye); r = turn(m, d); ll = turn(m, l);\n"
    "  t = box(p, r, 2.1f);\n"
    "  if (t.x < t.y) {\n"
    "    float s = fmax(t.x, 0.0f), k = 1.0f;\n"
    "    for (i = 0; i < 96 && s < t.y && s < near; i++) { k = torus(p + r * s); if (k < 0.0015f) break; s += k; }\n"
    "    if (k < 0.003f && s < near) {\n"
    "      float3 a = p + r * s, b = normalize((float3)(a.x, a.y, 0.0f)) * 1.85f;\n"
    "      float u = atan2(a.y, a.x) / 6.2831853f * 10.0f * 1.2f;\n"
    "      base = u - floor(u) < 0.5f ? (float3)(0.86f, 0.13f, 0.09f) : (float3)(1.0f, 0.68f, 0.16f);\n"
    "      n = (float3)(dot(normalize(a - b), ll), 0.0f, 0.0f);\n      near = s;\n    }\n  }\n"
    "  if (near < 1e8f) c = base * (0.2f + 0.85f * fmax(n.x, 0.0f)) + 0.3f * pown(fmax(n.x, 0.0f), 30);\n"
    "  uint3 z = convert_uint3(clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);\n"
    "  o[y * w + x] = z.x << 16 | z.y << 8 | z.z;\n}\n";

static int bad(cl_int e, const char *what)
{
    if (e == CL_SUCCESS) return 0;
    if (!l_note[0]) say(l_note, "%s failed: error %d", (LPSTR)what, (int)e);
    return 1;
}

static int functions(void)
{
    int miss = 0;
    if (lib) return 1;
    lib = LoadLibraryA("OPENCL.DLL");
    if (!lib) {
        if (simd_why()) say(l_note, "OpenCL needs SSE2: %s.", (LPSTR)simd_why());
        else say(l_note, "OpenCL (OPENCL.DLL) is not installed.");
        return 0;
    }
#define FN(n) if (!(p_##n = (__typeof__(&n))(void *)GetProcAddress(lib, #n))) miss++;
    FNS(FN)
#undef FN
    if (!miss) return 1;
    say(l_note, "OPENCL.DLL has not every function (%d missing).", miss);
    FreeLibrary(lib);
    lib = NULL;
    return 0;
}

static int cl_start(void)
{
    static char log[250], v[100], c[100], n[100];
    const char *s = text;
    cl_platform_id p;
    cl_device_id d;
    cl_uint units = 0, k = 0;
    cl_int e;

    if (!functions()) return 0;
    if (bad(p_clGetPlatformIDs(1, &p, &k), "clGetPlatformIDs")) {
        if (simd_why()) say(l_note, "OpenCL needs SSE2: %s.", (LPSTR)simd_why());
        return 0;
    }
    if (p_clGetDeviceIDs(p, CL_DEVICE_TYPE_GPU, 1, &d, NULL) != CL_SUCCESS && bad(p_clGetDeviceIDs(p, CL_DEVICE_TYPE_ALL, 1, &d, NULL), "clGetDeviceIDs")) return 0;
    p_clGetDeviceInfo(d, CL_DEVICE_VERSION, sizeof(v) - 1, v, NULL);
    p_clGetDeviceInfo(d, CL_DEVICE_OPENCL_C_VERSION, sizeof(c) - 1, c, NULL);
    p_clGetDeviceInfo(d, CL_DEVICE_NAME, sizeof(n) - 1, n, NULL);
    p_clGetDeviceInfo(d, CL_DEVICE_MAX_COMPUTE_UNITS, sizeof(units), &units, NULL);
    v[60] = c[60] = n[90] = 0;
    say(l_api, "%s, %s", (LPSTR)v, (LPSTR)c);
    say(l_dev, "%s, %d compute unit(s)", (LPSTR)n, (int)units);
    ctx = p_clCreateContext(NULL, 1, &d, NULL, NULL, &e);
    if (bad(e, "clCreateContext")) return 0;
    q = p_clCreateCommandQueue(ctx, d, 0, &e);
    if (bad(e, "clCreateCommandQueue")) return 0;
    prog = p_clCreateProgramWithSource(ctx, 1, &s, NULL, &e);
    if (bad(e, "clCreateProgramWithSource")) return 0;
    e = p_clBuildProgram(prog, 1, &d, "-cl-fast-relaxed-math", NULL, NULL);
    if (e != CL_SUCCESS) {
        p_clGetProgramBuildInfo(prog, d, CL_PROGRAM_BUILD_LOG, sizeof(log) - 1, log, NULL);
        say(l_note, "Building the kernel failed (%d): %s", (int)e, (LPSTR)log);
        return 0;
    }
    ker = p_clCreateKernel(prog, "scene", &e);
    if (bad(e, "clCreateKernel")) return 0;
    out = p_clCreateBuffer(ctx, CL_MEM_WRITE_ONLY, vw * vh * 4, NULL, &e);
    if (bad(e, "clCreateBuffer")) return 0;
    pic = p_clCreateBuffer(ctx, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, sizeof(tex), tex, &e);
    if (bad(e, "clCreateBuffer")) return 0;
    bits = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, vw * vh * 4);
    return bits != NULL;
}

static int cl_frame(float t)
{
    BITMAPINFO b;
    size_t g[2];
    float m[32];
    cl_mem mats;
    cl_event ev = NULL;
    cl_int e, st;
    HDC dc;

    m_model(m, t, 0);
    m_model(m + 16, t, 1);
    mats = p_clCreateBuffer(ctx, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, sizeof(m), m, &e);
    if (bad(e, "clCreateBuffer")) return 0;
    p_clSetKernelArg(ker, 0, sizeof(out), &out);
    p_clSetKernelArg(ker, 1, sizeof(pic), &pic);
    p_clSetKernelArg(ker, 2, sizeof(mats), &mats);
    p_clSetKernelArg(ker, 3, sizeof(int), &vw);
    e = p_clSetKernelArg(ker, 4, sizeof(int), &vh);
    g[0] = vw;
    g[1] = vh;
    if (!e) e = p_clEnqueueNDRangeKernel(q, ker, 2, NULL, g, NULL, 0, NULL, &ev);
    if (!e) e = p_clEnqueueReadBuffer(q, out, CL_TRUE, 0, vw * vh * 4, bits, 0, NULL, NULL);
    /* a kernel that failed while it ran says so in its event only */
    st = CL_COMPLETE;
    if (ev && !p_clGetEventInfo(ev, CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof(st), &st, NULL) && st < 0 && !e) e = st;
    if (ev) p_clReleaseEvent(ev);
    p_clReleaseMemObject(mats);
    if (bad(e, "The kernel")) return 0;
    memset(&b, 0, sizeof(b));
    b.bmiHeader.biSize = sizeof(b.bmiHeader);
    b.bmiHeader.biWidth = vw;
    b.bmiHeader.biHeight = -vh;
    b.bmiHeader.biPlanes = 1;
    b.bmiHeader.biBitCount = 32;
    dc = GetDC(view);
    SetDIBitsToDevice(dc, 0, 0, vw, vh, 0, 0, 0, vh, bits, &b, DIB_RGB_COLORS);
    ReleaseDC(view, dc);
    return 1;
}

static void cl_stop(void)
{
    if (!lib) return;
    if (q) p_clFinish(q);
    if (out) p_clReleaseMemObject(out);
    if (pic) p_clReleaseMemObject(pic);
    if (ker) p_clReleaseKernel(ker);
    if (prog) p_clReleaseProgram(prog);
    if (q) p_clReleaseCommandQueue(q);
    if (ctx) p_clReleaseContext(ctx);
    if (bits) HeapFree(GetProcessHeap(), 0, bits);
    out = pic = NULL;
    ker = NULL;
    prog = NULL;
    q = NULL;
    ctx = NULL;
    bits = NULL;
}

const SCENE s_opencl = { cl_start, cl_frame, cl_stop };
