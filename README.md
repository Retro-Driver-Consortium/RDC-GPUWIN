# GPUWIN

GPUWIN brings the open-source Linux graphics drivers to every Windows version
from Windows 1.0 to Windows 8.1: the Linux kernel DRM/KMS and fbdev drivers,
Mesa's OpenGL and Vulkan drivers, and GPUWIN's own Direct3D user-mode
drivers, wrapped in the native driver model of each Windows family.

GPUWIN is part of the Retro-Driver-Consortium (RDC).

> Status: in development. The packages in `bin/` give a display driver with
> every resolution and refresh rate and 2D acceleration on Windows 1.0x to
> XP x64, and every 3D interface (OpenGL 4.6, OpenGL ES, Vulkan, DirectX 1 to
> 12, OpenCL, OpenAL) on Windows 95, NT 3.1 and later. All of it is tested in
> QEMU on models of the real GPUs, not on real hardware yet. **The 3D pictures
> are calculated by the processor for now**: the GPU draws 2D only. The Vista
> to 8.1 drivers and many GPUs are still missing. `docs/STATUS.MD` starts with
> a table of what works and what does not.

## Installation

Run `GWSETUP.EXE` of the vendor's folder (`bin/AMD`, `bin/INTEL`,
`bin/NVIDIA`, `bin/VIRTUAL`) on Windows 95 and later or NT 3.1 and later, and
restart. The folder `bin/GL` with the 3D files must stay beside it. On 64-bit
Windows it starts the 64-bit setup by itself. Windows 1.x to 3.1 are set up
from MS-DOS with `DOS\GWINST.EXE`. Switches: `/S` silent, `/R` restart at the
end, `/G` only the 3D files, `/N` only the display driver, `/K` leave
Microsoft's DirectDraw and Direct3D 8/9 in use.

`GPUWIN 3D Test` in the Start menu draws the same scene through every
interface and says what this computer can do; `GW3D /AUTO` writes the result
to GW3D.LOG.

## 3D interfaces

| Interface | Version | Needs |
|---|---|---|
| OpenGL, GLSL | 1.0 to 4.6, GLSL up to 4.60 | SSE2 and 120 MB; else OpenGL 2.1, GLSL 1.20 |
| OpenGL ES, EGL | 1.1, 2.0 to 3.2; EGL 1.5 | as OpenGL |
| Vulkan | 1.4 | SSE2 |
| DirectDraw, Direct3D 1 to 7 | DirectX 7 | any processor |
| Direct3D 8, 9 | shader model 3.0 | any processor; faster with SSE2 |
| Direct3D 10, 10.1, 11 | feature level 11.1 | SSE2, 256 MB |
| Direct3D 12 | feature level 11.1 | SSE2, 256 MB on Windows NT, 384 MB on 95 |
| OpenCL | 3.0 | SSE2, 256 MB |
| OpenAL | 1.1 with EFX | any processor |

**WINSIMD 1.3 or later is required** on Windows NT 3.1 to 4.0, 95 and the
first 98 for everything that needs SSE2: those Windows do not keep the SSE2
registers of each program. GWSETUP installs WINSIMD 1.3; an older one must be
updated, GPUWIN does not use SSE2 with it.

Notes:

* **Microsoft's DirectX files are not changed.** They need a Direct3D part in
  the display driver that GPUWIN does not have yet, so programs are led to
  GPUWIN's own DirectDraw, Direct3D 8 and 9: on Windows 95, 98 and ME by the
  registry's list KnownDLLs, on 2000, XP and Server 2003 by GWINIT.DLL (in
  AppInit_DLLs; `HKLM\SOFTWARE\GPUWIN\Programs`: the default value 1 or 0 for
  all programs, `<program>.exe` = 1 or 0 for one). Only on NT 4.0 GPUWIN's
  files take their place; the old ones are kept as DDRAW.OLD, D3D8.OLD and
  D3D9.OLD. `GWSETUP /K` turns all of this off again.
* **Windows NT 3.1 sees only 64 MB of memory.** With NTLDR and NTDETECT.COM of
  Windows 2000 in the root folder of the start disk it sees all of it (tested
  with 256 MB); keep the old two files. A paging file of 100 MB or more helps
  as well.
* On a processor alone the first pictures take seconds: machine code is made
  for the shaders then.

## Supported Windows versions

| Family | Versions | Driver model |
|---|---|---|
| WIN1X, WIN2X | Windows 1.0x, 2.x | 16-bit display driver in WIN100.BIN/WIN200.BIN + GWDOS.COM (GPU drivers on MS-DOS, no 3D) |
| WIN3X | Windows 3.0, 3.1, WfW 3.11 | 16-bit display driver + 32-bit VxD |
| WIN9X | Windows 95, 98, ME | Display driver + minivdd + DirectDraw/Direct3D HAL |
| NT\NT3X | Windows NT 3.1, 3.5, 3.51 | Miniport + user-mode GDI display driver |
| NT\NT4 | Windows NT 4.0 | Miniport + kernel-mode display driver |
| 2KXP | Windows 2000, XP, Server 2003, XP x64 | XDDM (x86, x64) |
| VISTA7 | Windows Vista, 7 | WDDM 1.0/1.1 (x86, x64) |
| WIN8 | Windows 8, 8.1 | WDDM 1.2/1.3 (x86, x64) |

Windows 10 and 11 are not targets.

### Windows 1.x and 2.x

Copy the vendor's package to the hard disk, run `DOS\GWINST.EXE` from MS-DOS
and restart. It needs a 386 or later, HIMEM.SYS and real mode (no EMM386).
The GPU's Linux driver runs in extended memory under `GWDOS.COM`; the display
driver starts in the monitor's native mode. `GWPANEL.EXE` in Windows changes
the resolution, colours and refresh rate, `[GPUWIN]` in WIN.INI holds the
settings (Width, Height, Depth, Refresh: 0 automatic, Refresh 1 the highest;
MouseRate: reports a second of a PS/2 mouse, 0 leaves it alone). There is no
3D, DirectX or OpenGL. Without GWDOS the video BIOS (VBE) is used.
On MS-DOS 5 and later Windows 1.x and 2.x themselves need SETVER
(`SETVER WIN100.BIN 3.30`, `SETVER WIN200.BIN 3.30`).

## Supported GPUs

The goal is every GPU family with an x86 display driver in Linux; the ones
with a driver today are listed in `docs/STATUS.MD`. Intel, AMD/ATI and
NVIDIA come first, from the oldest family to the newest; the other vendors
follow: Cirrus Logic, S3, ATI Mach64/Rage, Trident, Matrox,
3dfx, NeoMagic, 3Dlabs, SiS/XGI, VIA, Silicon Motion, Intel (i740, i810, GMA,
HD, Iris, Arc), NVIDIA (Riva 128 to GeForce RTX 50), ATI/AMD Radeon (R100 to
RDNA4), server GPUs (ASPEED, Matrox G200), and virtual GPUs (QEMU, VMware,
VirtualBox, Hyper-V, virtio). The full list with years, Linux and Mesa
drivers is in `docs/GPULIST.MD`; the PCI IDs are in `data/GPUIDS.CSV`.

## Features (the goal; `docs/STATUS.MD` says what is there)

* All resolutions and every refresh rate up to the maximum of the GPU,
  the link and the monitor (EDID/DisplayID, DSC).
* Accelerated GDI, DirectX 1-12 (DirectDraw and Direct3D 1 to 12),
  OpenGL 1.x-4.x with every GLSL version, and Vulkan on every Windows
  family, each GPU up to the highest version its hardware supports.
  Microsoft's own DirectX files stay unmodified.
* Interrupts by the best route the system has: MSI-X, MSI, INTx, then
  polling at 1 ms or less. On Windows NT 3.1 to XP x64, MSI and MSI-X
  come from rdc-lib-msi4nt.
* GWPANEL, the GPUWIN Control Panel: information, display, multiple
  displays, rotation, scaling, colour, 3D settings with per-program
  profiles, video, performance monitoring, diagnostics, hotkeys and schemes.

## Repository layout

| Path | Content |
|---|---|
| `docs/` | Architecture (`ARCH.MD`), status (`STATUS.MD`), device list (`GPULIST.MD`), control panel specification (`GWPANEL.MD`) |
| `data/` | `FAMILY.CSV` (curated family table), `GPUIDS.CSV` (generated PCI ID list) |
| `tools/` | Build and generator scripts (`GPUINV.PY`, `FETCH.PY`) |
| `src/` | Source code: `src/COMMON/<layer or OS>` (CORE, LKPI, GWOS, MESA, USER, SETUP, NT, W9X, W16, DOS, PANEL, PANEL16) and `src/<VENDOR>/DRV/<driver>` for AMD, INTEL, NVIDIA and VIRTUAL |
| `test/` | QEMU test harness and device models |
| `bin/GL` | The 3D files for every package, `I386` and `AMD64`, with the licences of the projects they come from (`LICENSES/README.TXT`) |
| `bin/` | Release packages, one per vendor: `bin/AMD` (GWAMD), `bin/INTEL` (GWINTEL), `bin/NVIDIA` (GWNV), `bin/VIRTUAL` (GWVIRT); inside each, `NT/NT3X`, `NT/NT4`, `2KXP/I386`, `2KXP/AMD64`, `WIN3X/WIN30`, `WIN3X/WIN31`, `WIN1X`, `WIN2X`, `DOS` (GWINST.EXE, GWDOS.COM), `WIN9X`, `GWSETUP.EXE` and, for AMD, `FIRMWARE/GWAMD.FW`. `<name>1.BIN`, `<name>2.BIN`, ... are the GPU drivers for Windows 3.x/9x and MS-DOS by generation; keep them together, only the one with your card is loaded |

## Building

Toolchains: Open Watcom v2 (16-bit drivers, VxDs, Windows 3.x tools) and
MinGW-w64 GCC 13 (NT kernel and user mode, x86 and x64). `tools/FETCH.PY`
downloads the pinned upstream sources (Linux 7.3, Mesa 26.3.2, QEMU 11.2.0,
86Box 6.0, DXVK 3.2.1, vkd3d-proton 3.2, FreeBSD LinuxKPI 15.2).

## GPU firmware

Some GPUs (ATI/AMD Radeon R500 and later) need their microcode from
linux-firmware. `tools/MKFW.PY` packs it into one file, `GWAMD.FW`
(`bin/AMD/FIRMWARE`, with the licence texts in `bin/AMD/FIRMWARE/LICENSES`).
GWSETUP copies it; by hand, copy `GWAMD.FW` to the Windows system directory: `%SystemRoot%\System32`
on Windows NT, 2000 and XP, `WINDOWS\SYSTEM` on Windows 3.1, 95, 98 and
ME (Windows 3.0 cannot read it). Without it R500 runs without
acceleration and R600 and later do not start.

## Licence

GPUWIN's own code is licensed under the GNU General Public License, version 2
or (at your option) any later version (`LICENSE`, `LICENSES/`). The
Linux kernel programming interface (`src/COMMON/LKPI`) and the Linux code built
into the drivers keep GPL-2.0-only, so the driver binaries are distributed
under GPL version 2; components without such code may also take GPL-3.0 code.
Imported code keeps its own licence. The details: `LICENSING.md` and
`docs/ARCH.MD`, section 7.

The NT drivers include msi4nt from
[rdc-lib-msi4nt](https://github.com/Retro-Driver-Consortium/rdc-lib-msi4nt)
(Mozilla Public License 2.0, original author Yeo Kheng Meng). Its source,
with GPUWIN's GCC port (`tools/MSI4NTGCC.PY`), is in `src/COMMON/EXT/MSI4NT`. GPU firmware files are redistributed under their vendors'
licences, which are shipped next to them.
