/*
 * GWAPIS.H - what the 3D page of GWPANEL reports: the OpenGL driver programs
 * get (vendor, renderer, version, GLSL), Vulkan (instance and devices),
 * Direct3D 9 (adapters) and DirectDraw. Everything is looked up at run time;
 * nothing is needed. (WINVBE's settings program has the same file.)
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWAPIS_H
#define GPUWIN_GWAPIS_H

/* text built up line by line */
#define TX_MAX 12288
static char tx[TX_MAX];
static int tx_len;

static void t_add(const char *fmt, ...)
{
    char b[1100];
    va_list ap;
    int n, i;

    va_start(ap, fmt);
    n = wvsprintfA(b, fmt, ap);
    va_end(ap);
    if (n < 0 || tx_len + n + 3 > TX_MAX) return;
    for (i = 0; i < n; i++) tx[tx_len++] = b[i];
    tx[tx_len++] = '\r';
    tx[tx_len++] = '\n';
    tx[tx_len] = 0;
}

typedef HGLRC (WINAPI *P_wglCreateContext)(HDC);
typedef BOOL (WINAPI *P_wglMakeCurrent)(HDC, HGLRC);
typedef BOOL (WINAPI *P_wglDeleteContext)(HGLRC);
typedef const unsigned char *(WINAPI *P_glGetString)(unsigned);
typedef int (WINAPI *P_ChoosePixelFormat)(HDC, const PIXELFORMATDESCRIPTOR *);
typedef BOOL (WINAPI *P_SetPixelFormat)(HDC, int, const PIXELFORMATDESCRIPTOR *);

static void api_opengl(void)
{
    HMODULE gl = LoadLibraryA("OPENGL32.DLL"), g = GetModuleHandleA("GDI32.DLL");
    P_wglCreateContext cc;
    P_wglMakeCurrent mc;
    P_wglDeleteContext dc_;
    P_glGetString gs;
    P_ChoosePixelFormat cpf = g ? (P_ChoosePixelFormat)GetProcAddress(g, "ChoosePixelFormat") : NULL;
    P_SetPixelFormat spf = g ? (P_SetPixelFormat)GetProcAddress(g, "SetPixelFormat") : NULL;
    PIXELFORMATDESCRIPTOR pfd;
    HWND w;
    HDC dc;
    HGLRC rc;
    int pf;

    t_add("OpenGL:");
    if (!gl || !cpf || !spf) {
        t_add("  OPENGL32.DLL not found");
        return;
    }
    cc = (P_wglCreateContext)GetProcAddress(gl, "wglCreateContext");
    mc = (P_wglMakeCurrent)GetProcAddress(gl, "wglMakeCurrent");
    dc_ = (P_wglDeleteContext)GetProcAddress(gl, "wglDeleteContext");
    gs = (P_glGetString)GetProcAddress(gl, "glGetString");
    w = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 16, 16, NULL, NULL, hinst, NULL);
    dc = w ? GetDC(w) : NULL;
    memset(&pfd, 0, sizeof(pfd));
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pf = dc ? cpf(dc, &pfd) : 0;
    if (cc && mc && gs && pf && spf(dc, pf, &pfd) && (rc = cc(dc)) != NULL) {
        const unsigned char *v;

        mc(dc, rc);
        v = gs(0x1F00);
        t_add("  Vendor: %s", v ? (const char *)v : "?");
        v = gs(0x1F01);
        t_add("  Renderer: %s", v ? (const char *)v : "?");
        v = gs(0x1F02);
        t_add("  Version: %s", v ? (const char *)v : "?");
        v = gs(0x8B8C);
        if (v)
            t_add("  GLSL: %s", (const char *)v);
        mc(NULL, NULL);
        if (dc_)
            dc_(rc);
    } else {
        t_add("  no OpenGL context");
    }
    if (dc)
        ReleaseDC(w, dc);
    if (w)
        DestroyWindow(w);
}

/* Vulkan: the loader's instance and its devices (the structures' first fields) */
typedef struct { int sType; const void *pNext; const char *app; unsigned appv; const char *eng; unsigned engv;
         unsigned api; } VKAPP;
typedef struct { int sType; const void *pNext; unsigned flags; const VKAPP *app; unsigned nl; const char *const *l;
         unsigned ne; const char *const *e; } VKICI;
typedef int (WINAPI *P_vkCreateInstance)(const VKICI *, const void *, void **);
typedef int (WINAPI *P_vkEnumPD)(void *, unsigned *, void **);
typedef void (WINAPI *P_vkGetPDP)(void *, void *);
typedef void (WINAPI *P_vkDestroyInstance)(void *, const void *);
typedef void *(WINAPI *P_vkGetInstanceProcAddr)(void *, const char *);
typedef int (WINAPI *P_vkEnumInstVer)(unsigned *);

static void api_vulkan(void)
{
    HMODULE vk = LoadLibraryA("VULKAN-1.DLL");
    P_vkGetInstanceProcAddr gipa;
    P_vkCreateInstance ci;
    P_vkEnumInstVer ev;
    VKAPP app;
    VKICI ici;
    void *inst = NULL, *pd[8];
    unsigned n = 8, i, ver = 0;
    static unsigned char props[8192];

    t_add("Vulkan:");
    if (!vk) {
        t_add("  VULKAN-1.DLL not found");
        return;
    }
    gipa = (P_vkGetInstanceProcAddr)GetProcAddress(vk, "vkGetInstanceProcAddr");
    ci = gipa ? (P_vkCreateInstance)gipa(NULL, "vkCreateInstance") : NULL;
    ev = gipa ? (P_vkEnumInstVer)gipa(NULL, "vkEnumerateInstanceVersion") : NULL;
    if (ev && !ev(&ver))
        t_add("  Instance version %u.%u.%u", ver >> 22, (ver >> 12) & 0x3ff, ver & 0xfff);
    memset(&app, 0, sizeof(app));
    app.sType = 0;          /* VK_STRUCTURE_TYPE_APPLICATION_INFO */
    app.app = "WINVBECF";
    app.api = ver ? ver : (1u << 22);
    memset(&ici, 0, sizeof(ici));
    ici.sType = 1;          /* VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO */
    ici.app = &app;
    if (!ci || ci(&ici, NULL, &inst)) {
        t_add("  no instance");
        return;
    }
    {
        P_vkEnumPD ep = (P_vkEnumPD)gipa(inst, "vkEnumeratePhysicalDevices");
        P_vkGetPDP gp = (P_vkGetPDP)gipa(inst, "vkGetPhysicalDeviceProperties");
        P_vkDestroyInstance di = (P_vkDestroyInstance)gipa(inst, "vkDestroyInstance");

        if (ep && gp && !ep(inst, &n, pd)) {
            for (i = 0; i < n; i++) {
                unsigned *u = (unsigned *)props;

                memset(props, 0, sizeof(props));
                gp(pd[i], props);
                t_add("  Device %u: %s, Vulkan %u.%u.%u, driver %08X, %04X:%04X", i,
                      (const char *)(props + 20), u[0] >> 22, (u[0] >> 12) & 0x3ff, u[0] & 0xfff, u[1],
                      u[2], u[3]);
            }
            if (!n)
                t_add("  no devices");
        }
        if (di)
            di(inst, NULL);
    }
}

/* Direct3D 9: IDirect3D9::GetAdapterCount and GetAdapterIdentifier (slots 4, 5) */
typedef void *(WINAPI *P_Direct3DCreate9)(unsigned);
typedef struct {
    char Driver[512], Description[512], DeviceName[32];
    LARGE_INTEGER DriverVersion;
    DWORD VendorId, DeviceId, SubSysId, Revision;
    GUID id;
    DWORD WHQL;
} D3DID9;

static void api_d3d9(void)
{
    HMODULE d = LoadLibraryA("D3D9.DLL");
    P_Direct3DCreate9 cr = d ? (P_Direct3DCreate9)GetProcAddress(d, "Direct3DCreate9") : NULL;
    void **obj;
    void **vt;
    unsigned i, n;
    D3DID9 id;

    t_add("Direct3D 9:");
    if (!cr || !(obj = cr(32))) {
        t_add("  D3D9.DLL not found or no Direct3D 9");
        return;
    }
    vt = *(void ***)obj;
    n = ((unsigned (WINAPI *)(void *))vt[4])(obj);
    for (i = 0; i < n && i < 4; i++) {
        memset(&id, 0, sizeof(id));
        if (!((long (WINAPI *)(void *, unsigned, DWORD, D3DID9 *))vt[5])(obj, i, 0, &id))
            t_add("  Adapter %u: %s (%s), %04X:%04X", i, id.Description, id.Driver, id.VendorId, id.DeviceId);
    }
    ((unsigned (WINAPI *)(void *))vt[2])(obj);
}

static void api_report(HWND edit)
{
    HCURSOR c = SetCursor(LoadCursor(NULL, IDC_WAIT));
    HKEY k;
    char v[40];

    tx_len = 0;
    tx[0] = 0;
    api_opengl();
    t_add("");
    api_vulkan();
    t_add("");
    api_d3d9();
    t_add("");
    v[0] = 0;
    if (!RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\DirectX", 0, KEY_READ, &k)) {
        DWORD n = sizeof(v) - 1;
        if (RegQueryValueExA(k, "Version", NULL, NULL, (BYTE *)v, &n) == ERROR_SUCCESS) v[n] = 0;
        RegCloseKey(k);
    }
    t_add("DirectX: %s", v[0] ? v : GetModuleHandleA("DDRAW.DLL") || LoadLibraryA("DDRAW.DLL") ? "DirectDraw only" :
          "not installed");
    SetWindowTextA(edit, tx);
    SetCursor(c);
}

#endif /* GPUWIN_GWAPIS_H */
