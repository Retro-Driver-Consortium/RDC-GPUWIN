# GPUWIN architecture

GPUWIN brings the open-source Linux graphics stack (kernel DRM/KMS and fbdev
drivers, Mesa, and the open Direct3D-on-Vulkan layers) to every Windows
version from Windows 3.x to Windows 8.1. Windows 10 and 11 are out of scope.

This document is the design reference. `docs/STATUS.MD` lists what is done
and what is missing; `docs/GPULIST.MD` is the device list in implementation
order (oldest to newest).

## 1. Goals

1. Every GPU that has an x86 display driver in Linux (285 families, about
   1550 PCI IDs plus the class-matched NVIDIA and AMD IP-discovery parts).
   Intel, AMD/ATI and NVIDIA families are done first, from the oldest to the
   newest; the other vendors follow in the same order.
2. Each Windows family runs the GPU through its own native driver model (see
   section 2). No family is served by "VESA only" when Linux has a real driver.
3. Full display support: every mode the GPU and the monitor can drive, with
   every refresh rate up to the maximum the link allows (DSC where Linux uses
   it), read from EDID and DisplayID through the Linux code.
4. Full 3D API coverage on every family: DirectX 1-12 (DirectDraw and
   Direct3D of every version, 1 to 12), OpenGL 1.x, 2.x, 3.x and 4.x with
   every GLSL version, and Vulkan, plus our own tools (diagnostics, caps
   viewers, settings, setup). Each GPU exposes the highest API version and
   feature level its hardware can do (the most its Linux/Mesa driver
   reaches, at the least): an R300-class Radeon stops at Direct3D 9
   (shader model 2.0b) and its OpenGL level, an R600 at Direct3D 10.1,
   and so on; the older versions are always there.
5. Microsoft's own DirectX runtime files are used as they are. They are never
   patched. GPUWIN supplies what they expect from the OS and the driver
   (section 6) so the newest runtimes load on old systems.
6. Test-signed with the RDC keys, "RDC" as INF provider, device names start
   with "RDC-GPUWIN".

## 2. Windows driver models

| Family folder | Windows versions | Driver model GPUWIN implements |
|---|---|---|
| `WIN1X`, `WIN2X` | 1.0x, 2.x | 16-bit display driver linked into `WIN100.BIN`/`WIN200.BIN`; the GPU drivers in extended memory under `GWDOS.COM`, which switches real mode to flat protected mode for each call; no 3D |
| `WIN3X` | 3.0, 3.1, WfW 3.11 | 16-bit display driver (`.DRV`) + 32-bit VxD (`.386`) for 386 enhanced mode; Win32s 32-bit user-mode parts |
| `WIN9X` | 95, 98, ME | 16-bit display driver (`.DRV`), minivdd VxD (`.VXD`), DirectDraw HAL, Direct3D HAL (DP2), VDD/VFLATD style linear framebuffer |
| `NT\NT3X` | NT 3.1, 3.5, 3.51 | Video miniport (`.SYS`) + user-mode GDI display DLL loaded by CSRSS (NT 3.x has GDI in user mode) |
| `NT\NT4` | NT 4.0 | Video miniport (`.SYS`) + kernel-mode display DLL (GDI moved to win32k in NT 4.0), DirectDraw 3 HAL |
| `2KXP` | 2000, XP, Server 2003, XP x64 | XDDM: miniport + display DLL, DirectDraw 7 HAL, D3D DP2 HAL, x86 and x64 |
| `VISTA7` | Vista, 7 (x86, x64) | WDDM 1.0 / 1.1 kernel-mode driver (KMD) + user-mode driver (UMD) |
| `WIN8` | 8, 8.1 (x86, x64) | WDDM 1.2 / 1.3 KMD + UMD |

`VISTA7` and `WIN8` folders are self-contained copies. Finer splits go in
subfolders (for example `NT\NT31`).

## 3. Layers

```
 Applications (GDI, DirectDraw, D3D1-12, OpenGL, Vulkan)
   |            |                 |               |
   |   Microsoft runtimes   GWGL.DLL (ICD)   vulkan-1.dll + GWVK*.DLL (ICDs)
   |   (unmodified)             |               |
   |        |                   |               |
   |   GWUMD*.DLL  <-- D3D9/10/11/12 UMD DDIs, built on Mesa gallium/Vulkan
   |        |                   |               |
   |   GWKMT.DLL (D3DKMT thunks for pre-Vista)  |
   |        +---------+---------+---------------+
   |                  |  GWDRM: libdrm-compatible ioctl surface
 OS front-end (L4): DRV+VxD / miniport+DLL / XDDM / WDDM KMD
   |                  |
 Ported Linux drivers (L2): DRM core, KMS helpers, TTM, i915, xe, amdgpu,
   radeon, nouveau, ast, mgag200, gma500, fbdev drivers, virtual GPUs
   |
 LKPI (L1): Linux kernel programming interface subset
   |
 GWOS (L0): per-model OS backend (VMM services, NT kernel, WDDM DXGK callbacks)
```

### L0 - GWOS backends

One small C module per driver model with the same interface: PCI config
access, BAR mapping, physically contiguous and scatter-gather memory, DMA
address translation, interrupts (INTx everywhere, MSI where the OS has it),
spinlocks and sleeping locks, events, deferred work, timers, delays,
logging, registry/INI access and file loading (firmware). Backends:
`W3X` (VMM 3.x), `W9X` (VMM 4.x), `NT3` (NT 3.1-3.51), `NT4`, `XP` (2000/XP
x86/x64), `WDM` (Vista-8.1, through DXGK callbacks where WDDM requires them).

### L1 - LKPI

A Linux API subset implemented on GWOS, following the design of FreeBSD's
LinuxKPI (the same approach lets FreeBSD build i915, amdgpu and radeon from
Linux sources). Covers: `pci_*`, `ioremap`/`readl`/`writel`, `dma_*`,
`io_mapping`, `request_irq`, spinlock/mutex/rwsem/RCU (simplified),
wait queues, completions, workqueues, timers/hrtimers, `kref`, `idr`/`xarray`,
lists and rbtrees, `kmalloc`/`vmalloc`/page allocation, scatterlists,
`request_firmware` (reads `FIRMWARE\`), i2c core and i2c-algo-bit (DDC),
backlight, the ACPI calls the drivers use (`_DSM`, VBT/ATIF/ATRM), dma-fence,
dma-resv and the DRM scheduler dependencies.

Linux sources are compiled with as few edits as possible; every edit is a
patch file kept next to the imported tree so new Linux releases can be merged.

### L2 - Ported Linux drivers

* DRM core, KMS atomic helpers, EDID/DisplayID, DP/HDMI helpers (including
  DSC), TTM, GEM, buddy allocator, GPU scheduler.
* `i915` and `xe` (Intel), `radeon` and `amdgpu` (AMD), `nouveau` (NVIDIA; C,
  chosen over the Rust `nova`), `ast`, `mgag200`, `gma500`, `vmwgfx`, `qxl`,
  `bochs`, `cirrus-qemu`, `virtio-gpu`, `vboxvideo`, `udl`, `gud`.
* fbdev drivers for families with no DRM driver (`cirrusfb`, `s3fb`, `atyfb`,
  `matroxfb`, `tdfxfb`, `savagefb`, `sisfb`, `viafb`, ...). They run on a small
  fbdev core shim and get the same front-ends as DRM drivers.

### L3 - GWDRM

The kernel side exposes the Linux DRM ioctl set (KMS, GEM, driver ioctls)
through one private device-control channel per model. A libdrm-compatible
user-mode library (`GWDRM.DLL`) lets Mesa winsys code (`amdgpu`, `radeon`,
`nouveau`, `iris`, `crocus`, `i915`) run with little change.

### L4 - OS front-ends

Front-ends translate the OS driver model into KMS and GEM calls:

* GDI: mode set, mode list, palette, hardware cursor, blits and fills
  accelerated with the GPU blitter where the Linux driver exposes one, or
  with a GPUWIN 2D path on the 3D engine.
* Mode list: built from the Linux connector probe (EDID, DisplayID, CEA,
  CVT/GTF fallbacks), exposing every refresh rate per resolution up to the
  maximum. Win3.x/9x get them through the display INI keys and the 9x
  refresh-rate UI; NT gets `dmDisplayFrequency`; WDDM gets VidPN modes.
* Multi-monitor where the OS supports it (98+, 2000+), single display
  elsewhere with a GPUWIN tool to choose the output.
* DirectDraw HAL (9x, NT4, 2KXP): surfaces, flips, overlays, colour keys.
* Legacy Direct3D HAL (9x, 2KXP): the DP2 stream is handed to a user-mode
  helper that runs the gallium driver, so the in-box DirectX of those systems
  is accelerated too.

### L5 - User mode

* `GWGL.DLL`: OpenGL ICD built from Mesa's `wgl` frontend and the gallium
  drivers (`r300`, `r600`, `radeonsi`, `nouveau`, `i915`, `crocus`, `iris`,
  `zink`). NT 3.1 has no `opengl32.dll`, so GPUWIN ships its own there.
  Families whose Mesa drivers were removed (R100/R200, NV04-NV2x, Gen2,
  DRI1-era cards) use the Mesa Amber 21.3 drivers or the Mesa 7.11 DRI1
  drivers, ported to the same winsys.
* Vulkan ICDs from Mesa: ANV, hasvk, RADV, NVK (`GWVKINT.DLL`, `GWVKAMD.DLL`,
  `GWVKNV.DLL`, ...) for the families those drivers support.
* `GWUMD*.DLL`: user-mode drivers implementing the Direct3D 9, 10/10.1,
  11.x and 12 UMD DDIs. Built on gallium for D3D9-11 (Mesa's former
  `d3d10umd` frontend is the starting point) and on Vulkan for D3D12
  (vkd3d-proton code, LGPL-2.1). DXVK (zlib) code is reused where it fits.
* Tools: `GWPANEL.EXE`, the GPUWIN Control Panel (information, display,
  refresh rates, colour, 3D, video, performance, diagnostics; see
  `docs/GWPANEL.MD`), and `GWSETUP.EXE` (installer and redistributable
  package). Command-line companions for scripting: `GWDIAG.EXE` (DirectX
  and OpenGL report), `GWVKINF.EXE` (Vulkan report).

## 4. Direct3D on systems older than Vista

Microsoft's `d3d9.dll` (Vista+ builds), `d3d10*.dll`, `d3d11.dll`,
`dxgi.dll` and the D3D12 runtime talk to the driver through two interfaces:
the D3DKMT thunks in `gdi32.dll` and the UMD DDI of the DLL named in the
adapter's registry key. GPUWIN provides both on every family:

* `GWKMT.DLL` implements the D3DKMT functions (open adapter, create device,
  allocations, contexts, submit, present, sync objects, query adapter info)
  on top of GWDRM. The GPUWIN compatibility layer exposes them as `gdi32`
  exports on systems that lack them.
* The kernel front-end on each family backs these calls with the same
  objects WDDM would manage: allocations, GPU virtual addresses, contexts
  and fences, implemented on the Linux driver (GEM/TTM and the scheduler).
* Missing Win32 APIs that the runtimes import (kernel32, user32, gdi32,
  advapi32, ntdll, ...) are written in the shared compatibility layer used by
  RetroExtender, without changing any Microsoft file.

On Vista-8.1 the same UMDs are loaded through WDDM directly. On Windows 3.x
the user-mode parts run as Win32s 32-bit DLLs; Direct3D 10-12 there depend on
the thread and virtual-memory services Win32s lacks and are scheduled last.

## 5. Firmware and memory

* GPU firmware comes from linux-firmware and is shipped once in a shared
  `FIRMWARE` folder at the release root, each blob with its licence text.
* 32-bit systems: BARs above 4 GB, large prefetchable BARs and resizable BAR
  are handled by mapping windows, by PAE where the OS has it and by
  PSE36NT-style mappings on NT. Firmware without a legacy video option ROM is
  handled with RetroCSM.
* Systems without MSI use INTx; all supported GPUs can raise INTx.

## 6. Emulation and testing

* QEMU 11.2 is the base. Its exact models (Cirrus GD5446, std VGA/Bochs,
  QXL, VMware SVGA II, virtio-gpu, SM501, the partial ATI Rage 128 Pro and
  Radeon 7000 models) are used as they are.
* GPUWIN adds register-level QEMU device models, written from the Linux
  register headers and drivers and the public documentation: Intel
  Programmer's Reference Manuals, AMD ISA and register references, NVIDIA
  open-gpu-doc and the envytools register database, Mesa's shader compilers
  (ISA encodings). Existing GPL code is reused where licences allow: 86Box
  (S3, ATI Mach64, Matrox, 3dfx, Trident, C&T models), xemu (NV2A, a
  GeForce3-class core inside QEMU). Simulators used as references: MIAOW,
  Multi2Sim, MGPUSim, remu, GPGPU-Sim.
* Families whose internal units are driven by closed firmware (NVIDIA GSP,
  AMD PSP/SMU, Intel GuC/HuC) are also validated with QEMU + VFIO
  passthrough of a real card, because the units that the firmware drives are
  not publicly documented.
* Real-hardware tests on the RDC test machines at the end of each phase.
* Windows images are supplied by the tester; GPUWIN does not distribute them.

## 7. Licences

GPUWIN is GPL-2.0. Imported code keeps its licence: Linux DRM files (mostly
MIT, some GPL-2.0), Mesa (MIT), DXVK (zlib), vkd3d-proton (LGPL-2.1), 86Box
and QEMU (GPL-2.0). These are all GPL-2.0 compatible. Two components are
Apache-2.0 and are not GPL-2.0 compatible, so they stay separate and are not
linked into GPL code: the Khronos Vulkan loader (shipped as its own DLL under
its own licence) and LLVM (not used: RADV and radeonsi build with ACO,
software rendering uses softpipe).

## 8. Phases

Each phase covers every Windows family before the next phase starts. Within
a phase, GPU families are taken in the order of `docs/GPULIST.MD`: Intel,
AMD/ATI and NVIDIA first (oldest to newest), then the other vendors.

| Phase | Content |
|---|---|
| P0 | Inventory, toolchains, QEMU build, documentation |
| P1 | Foundation with the first family, ATI Mach64 (1994), end to end: GWOS backends, LKPI, fbdev shim, all seven front-ends, modes and every refresh rate, GDI acceleration, hardware cursor, DirectDraw, GWPANEL basic pages; QEMU Mach64 model ported from 86Box |
| P2 | Display and 2D for the remaining Intel, AMD/ATI and NVIDIA families in age order (Riva 128, i740, Rage 128, TNT, i810, GeForce, Radeon, GMA, ... up to RDNA4, RTX 50, Xe3); the DRM/KMS core comes in with the first KMS family (nouveau NV04); QEMU models per family |
| P3 | OpenGL: GWDRM + Mesa winsys + `GWGL.DLL` for the same families in age order |
| P4 | Direct3D 1-12 and Vulkan: GWKMT, UMDs, ICDs, legacy HALs, missing Win32 APIs; Microsoft runtimes on every family |
| P5 | Other vendors (Cirrus, S3, Matrox, 3dfx, Trident, SiS, VIA, ...) through P1-P4's pipeline |
| P6 | Full GWPANEL, setup and redistributable, final real-hardware test pass |
