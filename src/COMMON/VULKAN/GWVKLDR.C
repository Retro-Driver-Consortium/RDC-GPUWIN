/*
 * GWVKLDR.C - VULKAN-1.DLL: a small Vulkan loader for Windows 95 to XP x64
 * and Windows NT 3.x, where the Khronos loader (Windows 7 and later) does
 * not run.
 *
 * Programs find the same functions in it: every core function up to Vulkan
 * 1.4 and the window system functions. Each goes straight to one driver,
 * the first one that has a device:
 *
 *   1. VK_DRIVER_FILES or VK_ICD_FILENAMES in the environment;
 *   2. HKEY_LOCAL_MACHINE\SOFTWARE\Khronos\Vulkan\Drivers, as on Windows
 *      10: the value's name is a manifest (.json, or .jsn where file names
 *      have three letters after the dot) or the driver DLL, its DWORD 0. Drivers of graphics chips go before those that calculate
 *      with the processor (manifests with "gpuwin_software": true);
 *   3. nothing registered: the manifests in the folder of this DLL.
 *
 * One driver at a time and no layers: the driver's objects reach the
 * program unchanged, and nothing is added to a call but one jump.
 * No C runtime; KERNEL32 and ADVAPI32 only.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#include "GWVKEXP.H"
#include "GWSIMD.H"

#define MAXICD 8

typedef VkResult (VKAPI_PTR *NEGOTIATE)(uint32_t *);
typedef struct {
    char dll[MAX_PATH];
    int soft, state;            /* state: 0 not loaded yet, 1 loaded, -1 of no use */
    PFN_vkGetInstanceProcAddr gipa;
} ICD;

static ICD icds[MAXICD];
static int nicd = -1;
static HINSTANCE self;
static ICD *active;             /* the driver the table belongs to */
static CRITICAL_SECTION lk;

/* ---- text ------------------------------------------------------------------ */

static int same(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

static const char *find(const char *s, const char *what)        /* the text behind it */
{
    for (; *s; s++) {
        const char *a = s, *b = what;
        while (*b && *a == *b) a++, b++;
        if (!*b) return b - what + s;
    }
    return NULL;
}

static char *put(char *d, const char *s, const char *end)
{
    while (*s && d < end - 1) *d++ = *s++;
    *d = 0;
    return d;
}

static int ends(const char *s, const char *ext)     /* without case */
{
    int n = lstrlenA(s), k = lstrlenA(ext);
    return n > k && !lstrcmpiA(s + n - k, ext);
}

/* ---- the drivers of this computer ------------------------------------------- */

/* a manifest names its driver: "library_path": "...", from the manifest's own
   folder unless it is a full path or a bare name */
static void add(const char *path)
{
    ICD *d = &icds[nicd];
    char *text, *o, *end = d->dll + sizeof(d->dll);
    const char *p, *base = path, *q;
    DWORD n = 0;
    HANDLE h;

    if (nicd >= MAXICD || !*path) return;
    for (n = 0; n < sizeof(ICD); n++) ((char *)d)[n] = 0;
    n = 0;
    d->soft = d->state = 0;
    if (ends(path, ".dll")) {
        put(d->dll, path, end);
        nicd++;
        return;
    }
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    text = (char *)GlobalAlloc(GMEM_FIXED, 16384);
    if (text && ReadFile(h, text, 16383, &n, NULL) && n) {
        text[n] = 0;
        p = find(text, "\"gpuwin_software\"");
        if (p) {
            while (*p == ' ' || *p == ':') p++;
            d->soft = *p == 't';
        }
        p = find(text, "\"library_path\"");
        if (p) p = find(p, "\"");
        if (p) {
            char lib[MAX_PATH], *l = lib;
            for (; *p && *p != '"' && l < lib + sizeof(lib) - 1; p++) {
                if (*p == '\\' && p[1]) p++;
                *l++ = *p == '/' ? '\\' : *p;
            }
            *l = 0;
            o = d->dll;
            for (q = path; *q; q++) if (*q == '\\' || *q == '/' || *q == ':') base = q + 1;
            if (!(lib[0] == '\\' || (lib[0] && lib[1] == ':'))) {
                l = lib[0] == '.' && lib[1] == '\\' ? lib + 2 : lib;
                for (q = path; q < base && o < end - 1; ) *o++ = *q++;
                put(o, l, end);
                /* a bare name that is not beside the manifest: where Windows looks */
                if (l == lib && !find(lib, "\\") && GetFileAttributesA(d->dll) == 0xFFFFFFFF) put(d->dll, lib, end);
            } else
                put(o, lib, end);
            if (d->dll[0]) nicd++;
        }
    }
    if (text) GlobalFree(text);
    CloseHandle(h);
}

static void add_list(const char *var)
{
    char list[1024], *p = list, *q;
    DWORD n = GetEnvironmentVariableA(var, list, sizeof(list));
    if (!n || n >= sizeof(list)) return;
    while (*p) {
        for (q = p; *q && *q != ';'; q++) ;
        if (*q) *q++ = 0;
        add(p);
        p = q;
    }
}

static void find_drivers(void)
{
    HKEY k;
    int i, j;

    nicd = 0;
    add_list("VK_DRIVER_FILES");
    if (!nicd) add_list("VK_ICD_FILENAMES");
    if (!nicd && !RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Khronos\\Vulkan\\Drivers", 0, KEY_READ, &k)) {
        for (i = 0; i < 64; i++) {
            char name[MAX_PATH];
            DWORD nn = sizeof(name), v = 1, nv = sizeof(v), type = 0;
            LONG r = RegEnumValueA(k, i, name, &nn, NULL, &type, (BYTE *)&v, &nv);
            if (r == ERROR_NO_MORE_ITEMS) break;
            if (!r && (type == REG_DWORD || type == REG_BINARY) && !v) add(name);
        }
        RegCloseKey(k);
    }
    if (!nicd) {
        char path[MAX_PATH + 16], *p;
        WIN32_FIND_DATAA f;
        HANDLE h;
        p = path + GetModuleFileNameA(self, path, MAX_PATH);
        while (p > path && p[-1] != '\\') p--;
        for (i = 0; i < 2 && !nicd; i++) {
            put(p, i ? "*.jsn" : "*.json", path + sizeof(path));
            h = FindFirstFileA(path, &f);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                put(p, f.cFileName, path + sizeof(path));
                add(path);
            } while (FindNextFileA(h, &f));
            FindClose(h);
        }
    }
    for (i = 1; i < nicd; i++)                  /* graphics chips first */
        for (j = i; j && icds[j - 1].soft > icds[j].soft; j--) {
            ICD t = icds[j];
            icds[j] = icds[j - 1];
            icds[j - 1] = t;
        }
}

/* ---- a driver that calculates with the processor needs SSE2 ------------------- */

static int sse2(void) { return (gw_simd() & GW_SIMD_SSE2) != 0; }

/* ---- loading ---------------------------------------------------------------- */

static int load(ICD *d)
{
    HMODULE m;
    NEGOTIATE neg;
    uint32_t v = 5;
    UINT mode;

    if (d->state) return d->state > 0;
    d->state = -1;
    if (d->soft && !sse2()) return 0;
    mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    m = LoadLibraryExA(d->dll, NULL, find(d->dll, "\\") ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
    SetErrorMode(mode);
    if (!m) return 0;
    neg = (NEGOTIATE)(void *)GetProcAddress(m, "vk_icdNegotiateLoaderICDInterfaceVersion");
    d->gipa = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(m, "vk_icdGetInstanceProcAddr");
    if (!d->gipa) d->gipa = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(m, "vkGetInstanceProcAddr");
    if (!d->gipa || (neg && neg(&v) != VK_SUCCESS)) {
        FreeLibrary(m);
        return 0;
    }
    d->state = 1;
    return 1;
}

/* the driver for questions before there is an instance: the active one, else
   the first that loads */
static ICD *first(void)
{
    ICD *d = active;
    int i;

    if (d) return d;
    EnterCriticalSection(&lk);
    if (nicd < 0) find_drivers();
    for (i = 0; i < nicd && !d; i++) if (load(&icds[i])) d = &icds[i];
    LeaveCriticalSection(&lk);
    return d;
}

/* ---- the functions of the loader itself ------------------------------------- */

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t *v)
{
    ICD *d = first();
    PFN_vkEnumerateInstanceVersion f = d ? (PFN_vkEnumerateInstanceVersion)d->gipa(NULL, "vkEnumerateInstanceVersion")
                                         : NULL;
    *v = VK_API_VERSION_1_0;
    return f ? f(v) : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *n,
                                                                      VkExtensionProperties *p)
{
    ICD *d = first();
    PFN_vkEnumerateInstanceExtensionProperties f = d ? (PFN_vkEnumerateInstanceExtensionProperties)
        d->gipa(NULL, "vkEnumerateInstanceExtensionProperties") : NULL;
    if (layer) return VK_ERROR_LAYER_NOT_PRESENT;
    if (f) return f(NULL, n, p);
    *n = 0;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t *n, VkLayerProperties *p)
{
    (void)p;
    *n = 0;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceLayerProperties(VkPhysicalDevice g, uint32_t *n, VkLayerProperties *p)
{
    (void)g; (void)p;
    *n = 0;
    return VK_SUCCESS;
}

static void fill(ICD *d, VkInstance inst)
{
    const char *s = tab_names;
    int i;
    for (i = 0; *s; i++, s += lstrlenA(s) + 1) tab[i] = d->gipa(inst, s);
    active = d;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a,
                                                VkInstance *out)
{
    VkResult r = VK_ERROR_INCOMPATIBLE_DRIVER;
    int i;

    *out = NULL;
    if (ci->enabledLayerCount) return VK_ERROR_LAYER_NOT_PRESENT;
    first();
    EnterCriticalSection(&lk);
    for (i = 0; i < nicd; i++) {
        ICD *d = active ? active : &icds[i];
        PFN_vkCreateInstance make;
        PFN_vkEnumeratePhysicalDevices en;
        PFN_vkDestroyInstance end;
        VkInstance inst = NULL;
        uint32_t n = 0;
        VkResult q;

        if (!load(d) || (make = (PFN_vkCreateInstance)d->gipa(NULL, "vkCreateInstance")) == NULL) continue;
        q = make(ci, a, &inst);
        if (q == VK_SUCCESS) {
            en = (PFN_vkEnumeratePhysicalDevices)d->gipa(inst, "vkEnumeratePhysicalDevices");
            if (d == active || (en && en(inst, &n, NULL) >= 0 && n)) {
                if (d != active) fill(d, inst);
                *out = inst;
                r = VK_SUCCESS;
                break;
            }
            end = (PFN_vkDestroyInstance)d->gipa(inst, "vkDestroyInstance");
            if (end) end(inst, a);
        } else if (r == VK_ERROR_INCOMPATIBLE_DRIVER)
            r = q;
        if (active) break;
    }
    LeaveCriticalSection(&lk);
    return r;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance inst, const VkAllocationCallbacks *a)
{
    PFN_vkDestroyInstance f = active && inst ? (PFN_vkDestroyInstance)active->gipa(inst, "vkDestroyInstance") : NULL;
    if (f) f(inst, a);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance inst, const char *name)
{
#define OWN(f, always) if (same(name, #f)) return inst || (always) ? (PFN_vkVoidFunction)f : NULL
    if (!name) return NULL;
    OWN(vkGetInstanceProcAddr, 1);
    OWN(vkCreateInstance, 1);
    OWN(vkEnumerateInstanceVersion, 1);
    OWN(vkEnumerateInstanceExtensionProperties, 1);
    OWN(vkEnumerateInstanceLayerProperties, 1);
    OWN(vkEnumerateDeviceLayerProperties, 0);
    OWN(vkDestroyInstance, 0);
    return inst && active ? active->gipa(inst, name) : NULL;
}

BOOL WINAPI GwVkEntry(HINSTANCE h, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        self = h;
        InitializeCriticalSection(&lk);
    }
    return TRUE;                /* drivers stay loaded until the process ends */
}
