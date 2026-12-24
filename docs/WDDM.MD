# The WDDM driver (Windows Vista, 7, 8, 8.1)

State: written and built, first runs under way. docs/STATUS.MD says what is tested.

## Parts

| File | From | What it is |
|---|---|---|
| <NAME>.SYS | src/COMMON/WDDM/GWWDDM.C, CORE, LKPI, the Linux drivers | display miniport for dxgkrnl.sys, WDDM 1.0 interface |
| GWUMD.DLL | src/COMMON/WDDM/GWUMD.C | what Windows loads into a Direct3D program and the desktop window manager; it opens GWHW3D.DLL (the graphics chip) or GWSW3D.DLL (the processor) |
| GWHW3D.DLL, GWSW3D.DLL | src/COMMON/NINE/gw_umd.c, nine, Mesa | Direct3D 9's driver interface (d3dumddi.h) on nine |

WDDM 1.0 is used on every one of these Windows versions: each later one still takes such a driver, and the desktop
window manager draws with Direct3D 9 (Vista) or Direct3D 10 level 9 (7, 8), which both end in the driver's Direct3D 9
part.

## How it works

- Memory: one aperture segment. Windows' memory manager maps pages of system memory into it; the driver keeps that page
  table itself. Every surface is ordinary cached memory for programs and GDI.
- Commands: copies, fills and page table changes are carried out in order by a thread of the driver, which reports each
  fence as an interrupt would. 3D commands do not pass here: the user-mode driver has the GPU's DRM device
  (\\.\GPUWIN<n>), as Mesa has on Linux.
- Display: the primary Windows wants shown is copied to the frame buffer the Linux driver set the mode with, only the
  changed part where Windows says what changed.
- Vertical blanks come from the clock at the mode's exact rate.
- A surface others see (shared, presented, the primary) ends with a page that says what was drawn into it last
  (GWTAIL), so that the window manager takes over only what changed.

## Not there yet

Several monitors as Windows' own (each with its own desktop), hot plug, sleep and hibernation of real cards, colour
pointers in hardware, scan-out straight from the primary, Direct3D 10 and 11 drivers (programs get Direct3D 10 level 9
from Windows; GPUWIN's own D3D11.DLL and D3D12.DLL in bin/GL are separate), video decoding, overlays, the monitor's sound
(WaveRT), WDDM 1.1 to 1.3 features.

## Building

Microsoft's headers are needed and are not part of GPUWIN: from the NuGet packages Microsoft.Windows.WDK.x64 (dispmprt.h,
d3dkmddi.h, d3dumddi.h, d3d10umddi.h) and Microsoft.Windows.SDK.CPP (d3dkmdt.h, d3dukmdt.h, d3dkmthk.h, dxgi*.h,
d3d9types.h, d3d9caps.h), in <upstream>/wdk/inc and <upstream>/wdk/sdkinc, or a folder in GW_WDK. Without them the builds
leave the WDDM parts out. src/COMMON/WDDM/WDKHDR.PY makes a copy that GCC compiles as Microsoft's compiler does.

MKBIN signs the driver and its catalogue with a certificate of the builder's own when GW_SIGN (sign.crt, sign.key) and
GW_GENCAT (LINBIT's generate-cat-file) are set. That is not Microsoft's signature: 64-bit Windows starts the driver in its
test mode only (bcdedit /set testsigning on); GWSETUP asks before it turns that on.
