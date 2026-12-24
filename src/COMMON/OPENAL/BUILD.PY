#!/usr/bin/env python3
# src/COMMON/OPENAL/BUILD.PY - OPENAL32.DLL, x86 and x64: OpenAL 1.1 with EFX, HRTF
# (sound around the head in head phones) and the loopback device, for every Windows
# from NT 3.1 and 95 on.
#
# It is OpenAL Soft 1.19.1 (LGPL-2.0-or-later), the last one written in C: it runs on a
# 486 and mixes with SSE to SSE4.1 where the processor and Windows have them. Around it:
#   GWOAL.H/.C   names of devices and files on Windows versions without Unicode functions,
#                sampling rates and formats old sound drivers do take, SSE only where the
#                system keeps its registers
#   ../WINED3D/GWCOMPDD.C, ../USER/GWCOMPAT/GWCRT.C  the functions older Windows lack
# Sound goes out by DirectSound (5.0 or later) or the waveOut functions, which every
# Windows has.
#
# Usage: python3 src/COMMON/OPENAL/BUILD.PY <openal-soft> <work-dir> <i386|amd64>
#   GW_MINGW: mingw-w64's source tree of the version that is installed (32 bit)
# By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).

import glob
import importlib.machinery
import importlib.util
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, path)
    m = importlib.util.module_from_spec(importlib.util.spec_from_loader(name, loader))
    loader.exec_module(m)
    return m


# (file, old, new)
EDITS = [
    # tables declared like definitions
    ("Alc/bformatdec.h", "const ALfloat N3D2N3DScale[", "extern const ALfloat N3D2N3DScale["),
    ("Alc/bformatdec.h", "const ALfloat SN3D2N3DScale[", "extern const ALfloat SN3D2N3DScale["),
    ("Alc/bformatdec.h", "const ALfloat FuMa2N3DScale[", "extern const ALfloat FuMa2N3DScale["),
    # MMX and SSE only where Windows keeps the registers (GWSIMD.H)
    ("Alc/helpers.c", "void FillCPUCaps(int capfilter)\n{\n    int caps = 0;\n",
     "void FillCPUCaps(int capfilter)\n{\n    int caps = 0;\n    extern int gw_oal_simd(void);\n\n    if(!gw_oal_simd()) capfilter = 0;\n"),
    # rates and formats an old sound card has
    ("Alc/backends/winmm.c", "waveOutOpen(&self->OutHdl, DeviceID, &self->Format, (DWORD_PTR)&ALCwinmmPlayback_waveOutProc, (DWORD_PTR)self, CALLBACK_FUNCTION)",
     "gw_wave_open(&self->OutHdl, DeviceID, &self->Format, (DWORD_PTR)&ALCwinmmPlayback_waveOutProc, (DWORD_PTR)self)"),
    # the DirectSound of Windows 95 to ME has no Unicode names
    ("Alc/backends/dsound.c", "static HRESULT (WINAPI *pDirectSoundEnumerateW)(LPDSENUMCALLBACKW pDSEnumCallback, void *pContext);",
     "static HRESULT (WINAPI *pDirectSoundEnumerateA)(LPDSENUMCALLBACKA pDSEnumCallback, void *pContext);"),
    ("Alc/backends/dsound.c", "static HRESULT (WINAPI *pDirectSoundCaptureEnumerateW)(LPDSENUMCALLBACKW pDSEnumCallback, void *pContext);",
     "static HRESULT (WINAPI *pDirectSoundCaptureEnumerateA)(LPDSENUMCALLBACKA pDSEnumCallback, void *pContext);"),
    ("Alc/backends/dsound.c", "#define DirectSoundEnumerateW        pDirectSoundEnumerateW", "#define DirectSoundEnumerateA        pDirectSoundEnumerateA"),
    ("Alc/backends/dsound.c", "#define DirectSoundCaptureEnumerateW pDirectSoundCaptureEnumerateW",
     "#define DirectSoundCaptureEnumerateA pDirectSoundCaptureEnumerateA"),
    ("Alc/backends/dsound.c", "        LOAD_FUNC(DirectSoundEnumerateW);", "        LOAD_FUNC(DirectSoundEnumerateA);"),
    ("Alc/backends/dsound.c", "        LOAD_FUNC(DirectSoundCaptureEnumerateW);", "        LOAD_FUNC(DirectSoundCaptureEnumerateA);"),
    ("Alc/backends/dsound.c", "static BOOL CALLBACK DSoundEnumDevices(GUID *guid, const WCHAR *desc, const WCHAR* UNUSED(drvname), void *data)\n{\n",
     "static BOOL CALLBACK DSoundEnumDevices(GUID *guid, const char *desca, const char* UNUSED(drvname), void *data)\n{\n"
     "    WCHAR desc[256] = {0};\n"),
    ("Alc/backends/dsound.c", "    if(!guid)\n        return TRUE;\n", "    if(!guid)\n        return TRUE;\n    MultiByteToWideChar(CP_ACP, 0, desca, -1, desc, 255);\n"),
    ("Alc/backends/dsound.c", "    hr = StringFromCLSID(guid, &guidstr);\n    if(SUCCEEDED(hr))\n    {\n"
     "        TRACE(\"Got device \\\"%s\\\", GUID \\\"%ls\\\"\\n\", alstr_get_cstr(entry.name), guidstr);\n        CoTaskMemFree(guidstr);\n    }\n", "    (void)guidstr; (void)hr;\n"),
]
ALL = [("Alc/backends/dsound.c", r"DirectSound(Capture)?EnumerateW\(", r"DirectSound\1EnumerateA("),
       ("Alc/backends/dsound.c", r"\bCo(Uni|I)nitialize(Ex)?\(([^)]*)\)", r"gw_co\1nit()")]


def main():
    tree, work = (os.path.abspath(a) for a in sys.argv[1:3])
    arch = sys.argv[3]
    x86 = arch == "i386"
    w = load("winedbuild", os.path.join(HERE, "..", "WINED3D", "BUILD.PY"))
    t, run = w.TRIPLE[arch], w.run
    cc = t + "-gcc"
    src, obj, gen, out = (os.path.join(work, d) for d in ("src", "obj", "gen", "bin"))
    shutil.rmtree(src, ignore_errors=True)
    shutil.copytree(tree, src, ignore=shutil.ignore_patterns(".git", "examples", "utils"))
    for d in (obj, gen, out):
        os.makedirs(d, exist_ok=True)
    for f, old, new in EDITS:
        p = os.path.join(src, f)
        s = open(p, encoding="utf-8").read()
        if old not in s:
            sys.exit("BUILD.PY: %s changed, no %r" % (f, old))
        open(p, "w", encoding="utf-8").write(s.replace(old, new, 1))
    for f, old, new in ALL:
        p = os.path.join(src, f)
        s = open(p, encoding="utf-8").read()
        open(p, "w", encoding="utf-8").write(re.sub(old, new, s))
    # tables made by two small programs that run here
    for x in ("bin2h", "bsincgen"):
        run(["gcc", "-O2", "-w", "-o", os.path.join(gen, x), os.path.join(src, "native-tools", x + ".c"), "-lm"])
    run([os.path.join(gen, "bsincgen"), os.path.join(gen, "bsinc_inc.h")])
    for r in ("44100", "48000"):
        run([os.path.join(gen, "bin2h"), os.path.join(src, "hrtf", "default-%s.mhr" % r), os.path.join(gen, "default-%s.mhr.h" % r), "hrtf_default_" + r])
    with open(os.path.join(gen, "version.h"), "w") as f:
        f.write('#define ALSOFT_VERSION "1.19.1"\n#define ALSOFT_VERSION_NUM 1,19,1,0\n#define ALSOFT_GIT_COMMIT_HASH "gpuwin"\n#define ALSOFT_GIT_BRANCH "1.19"\n')
    with open(os.path.join(gen, "config.h"), "w") as f:
        f.write("#define AL_API __declspec(dllexport)\n#define ALC_API __declspec(dllexport)\n"
                "#define ALIGN(x) __attribute__((aligned(x)))\n#define ASSUME_ALIGNED(x, y) __builtin_assume_aligned(x, y)\n"
                "#define SIZEOF_LONG 4\n#define SIZEOF_LONG_LONG 8\n")
        for x in ("ALSOFT_EMBED_HRTF_DATA HAVE__ALIGNED_MALLOC HAVE_SSE HAVE_SSE2 HAVE_SSE3 HAVE_SSE4_1 HAVE_DSOUND HAVE_WINMM HAVE_WAVE "
                  "HAVE_LRINTF HAVE_MODFF HAVE_LOG2F HAVE_CBRTF HAVE_COPYSIGNF HAVE_STRTOF HAVE___INT64 HAVE_C99_BOOL HAVE_C11_STATIC_ASSERT "
                  "HAVE_C11_ALIGNAS HAVE_C11_ATOMIC HAVE_GCC_DESTRUCTOR HAVE_GCC_FORMAT HAVE_STDINT_H HAVE_STDBOOL_H HAVE_STDALIGN_H "
                  "HAVE_WINDOWS_H HAVE_MALLOC_H HAVE_CPUID_H HAVE_GUIDDEF_H HAVE_INITGUID_H HAVE_FLOAT_H HAVE_GCC_GET_CPUID "
                  "HAVE__CONTROLFP").split():
            f.write("#define %s\n" % x)
    base = [cc, "-c", "-O2", "-w", "-std=gnu11", "-DAL_BUILD_LIBRARY", "-DAL_ALEXT_PROTOTYPES", "-D_WIN32_WINNT=0x0400", "-DRESTRICT=__restrict",
            "-DHAVE_STRUCT_TIMESPEC", "-include", os.path.join(HERE, "GWOAL.H"), "-I" + gen] + \
           ["-I" + os.path.join(src, *d.split("/")) for d in ("include", "common", "Alc", "OpenAL32/Include")] + \
           ["-I" + os.path.join(HERE, "..", "MESA")] + \
           (["-march=i486", "-mtune=generic", "-mincoming-stack-boundary=2", "-mfpmath=387"] if x86 else [])
    files = [f for d in ("Alc", "OpenAL32", "common", "Alc/effects", "Alc/filters", "Alc/mixer") for f in glob.glob(os.path.join(src, d, "*.c"))]
    files += [os.path.join(src, "Alc", "backends", x + ".c") for x in ("base", "loopback", "null", "winmm", "dsound", "wave")]
    files += [os.path.join(HERE, "GWOAL.C")]
    objs = []
    for f in sorted(files):
        n = os.path.basename(f)[:-2]
        if n in ("mixer_neon", "hrtf_inc"):
            continue
        o = os.path.join(obj, os.path.basename(os.path.dirname(f)) + "_" + n + ".o")
        simd = {"mixer_sse": "-msse", "mixer_sse2": "-msse2", "mixer_sse3": "-msse3", "mixer_sse41": "-msse4.1"}.get(n)
        run(base + (["-march=i686", simd, "-mfpmath=387"] if simd and x86 else [simd] if simd else []) + ["-x", "c", f, "-o", o])
        objs.append(o)
    fl = ["-march=i486", "-mtune=generic"] if x86 else []
    for f, n in [(os.path.join(HERE, "..", "WINED3D", "GWCOMPDD.C"), "gwcompdd")] + \
                ([(os.path.join(HERE, "..", "USER", "GWCOMPAT", "GWCRT.C"), "gwcrt")] if x86 else []):
        run([cc, "-O2", "-w", "-c", "-x", "c"] + fl + [f, "-o", os.path.join(obj, n + ".o")])
        objs.append(os.path.join(obj, n + ".o"))
    if x86:
        objs.append(w.crt486(os.environ.get("GW_MINGW"), obj, MATH))
    o = os.path.join(out, "OPENAL32.DLL")
    m = os.path.join(gen, "openal32.map")
    # programs know the names without decoration, as with every OpenAL32.dll
    run([cc, "-shared", "-static", "-s", "-Wl,-e," + ("_gw_dll_entry@12" if x86 else "gw_dll_entry"), "-Wl,-Map," + m, "-o", o] + objs +
        ["-Wl,--gc-sections", "-Wl,--no-insert-timestamp", "-lwinmm", "-lgdi32", "-luser32", "-ladvapi32", "-luuid", "-ldxguid", "-lntdll"])
    if x86:
        load("mesabuild", os.path.join(HERE, "..", "MESA", "BUILD.PY")).crtdll(o, cc)
        w.check486(o, t, m, ("mixer_sse", "Alc_helpers", "OPENAL_GWOAL"))
    print("built", o, os.path.getsize(o))


# mathematics of mingw-w64 that would be compiled for a Pentium Pro
MATH = ["math/cbrtf.c", "math/roundf.c", "math/frexp.c"]

if __name__ == "__main__":
    main()
