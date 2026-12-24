# GPUWIN status

State of 2026-12-23, package P12. "Tested" means: on the user's Windows
disks (or ReactOS) in QEMU, on QEMU's own adapters and on GPUWIN's device
models of the real GPUs (`test/qemu`). **Nothing has run on real hardware
yet.** Phases are defined in `docs/ARCH.MD`, section 8.

## At a glance

| Windows | Display, all refresh rates, hardware pointer | 2D on the GPU | OpenGL, ES, Vulkan, DirectDraw, Direct3D 1 to 12, OpenCL, OpenAL | 3D on the GPU | Several monitors | HDMI sound | Setup |
|---|---|---|---|---|---|---|---|
| 1.0x, 2.x | tested | tested | - | - | missing | - | `DOS\GWINST.EXE` |
| 3.0, 3.1x | tested | tested | missing (needs Win32s) | missing | missing | missing | `DOS\GWINST.EXE` |
| 95, 98 SE, ME | tested | tested | tested | missing | 98 SE tested | missing | GWSETUP |
| 98 (first edition) | untested | untested | untested | missing | untested | missing | GWSETUP |
| NT 3.1, 3.51 | tested | tested | tested | files are there, untested | 3.51 tested | untested | GWSETUP |
| NT 3.5 | untested | untested | untested | untested | untested | untested | GWSETUP |
| NT 4.0 SP1 | tested | tested | tested | files are there, untested | tested | untested | GWSETUP |
| 2000 | tested (standard VGA) | untested | tested | files are there, untested | tested | untested | GWSETUP |
| XP, XP x64 | tested | tested | tested (x64: 64-bit and 32-bit programs) | tested on five QEMU models, see below | XP tested | XP tested | GWSETUP |
| Server 2003 | untested | untested | untested | untested | untested | untested | GWSETUP |
| Vista, 7, 8, 8.1 | WDDM driver written, not run yet, not in this package | - | - | - | missing | missing | - |

The 3D interfaces come from `bin/GL`, the same for every package. The processor
draws unless the graphics chip's own renderer is there: `GWHW3D.DLL` (OpenGL,
Direct3D 9) and `GWRADV.DLL` (Vulkan, and through it Direct3D 10 to 12).

3D on the graphics chip, seen in Windows XP on the QEMU models:

| GPU (model) | OpenGL | Direct3D 9 | Vulkan, Direct3D 10 to 12 |
|---|---|---|---|
| Radeon RX 460 (gw-gcn) | drew | drew | drew |
| Radeon HD 7870, HD 6450 (gw-avivo) | drew | drew | not on this driver |
| Intel G33 (gw-i830) | drew (2.1; its library is not in this package) | - | not possible on it |

These files were put in place by hand for that test; GWSETUP copies them, which
has not been tried yet.

Not in this package or not done:

- Windows Vista to 8.1: the WDDM driver (`docs/WDDM.MD`) is in the source and
  builds. It goes into a package after its first runs.
- Radeon HD 2000 to 4000, R300 to R500, NVIDIA and newer Intel: their 3D
  libraries are built or being built; no picture from the chip yet.
- Several monitors: 95, ME, NT 3.1, XP x64 not tried; no hot plug, no
  Windows' own multi-monitor (each monitor its own desktop) on 98 to XP.
- HDMI sound: Windows 3.x, 95, 98 and ME have no wave driver for it yet;
  Intel's processor graphics share the mainboard's sound chip.
- The D3DKMT functions of GDI32 (Vista and later) are answered inside the DLLs
  only; textures shared between programs, keyed mutexes and shared fences
  are missing.
- Microsoft's own Direct3D runtime finds no Direct3D part in the display
  driver (`docs/D3DHAL.MD`): programs use GPUWIN's DLLs instead.
- D3DX9, D3DX10, D3DX11, D3DRM and D3DCOMPILER_33 to 46 are not included.
- When GPUWIN's display driver is not the active one, Direct3D 1 to 9 and
  OpenGL find no renderer on Windows 2000 and later.
- OpenAL was heard through one sound card only (AC97 on XP, recorded in QEMU).

GPUs with a driver in the packages (what each did on its QEMU model:
`docs/WORK-AMD.MD`, `docs/WORK-NVINT.MD`, `docs/WORK-VIRT.MD`; "bench" is the
test without Windows):

| Vendor | GPUs | Missing |
|---|---|---|
| ATI, AMD | Mach64, 3D Rage (atyfb), Rage 128 (aty128fb), Radeon R100 to R420 (radeonfb), R500 to Northern and Southern Islands with the IGPs and APUs (radeon), Tonga, Fiji, Polaris (amdgpu) | Sea Islands, Vega, Navi (RX 5000 to 9000) |
| Intel | 740 (i740fb), 810 to 815 (i810fb), 830M to 965GM (intelfb), G33 to Alder Lake and DG1 (i915), Arc and Battlemage (xe) | Meteor, Lunar and Panther Lake have run on no model |
| NVIDIA | Riva 128 to TNT2 (rivafb), GeForce 256 to 7 (nvidiafb), GeForce 8 to Ampere (nouveau) | Ada and Blackwell (they need the GSP firmware) |
| Virtual | QEMU/Bochs standard VGA, Cirrus, QXL, virtio-gpu, VMware SVGA (I), II, III, VirtualBox, Hyper-V | |
| Others (package OTHER) | SiS, XGI, VIA, Matrox, S3, Trident, 3dfx, 3Dlabs, NeoMagic, Silicon Motion, ARK, Chips and Technologies, ASPEED | 3D: no open driver exists for most of them (WORK-VIRT.MD) |

Every adapter without a driver of its own runs on Windows 1.x to 3.x and 9x
through its video BIOS (VBE), without acceleration.

Order of GPU work: Intel, AMD/ATI and NVIDIA first (oldest to newest), other
vendors afterwards.

## Done

### Planning and documentation
- Architecture: driver model per Windows family, layer design (GWOS, LKPI,
  ported Linux drivers, GWDRM, OS front-ends, user mode), Direct3D on
  systems older than Vista (D3DKMT thunks + UMD DDIs so unmodified
  Microsoft runtimes load), firmware, emulation and test strategy, licence
  rules, phase plan (`docs/ARCH.MD`).
- GPUWIN Control Panel specification, based on the feature sets of the
  2000s-2010s vendor panels, with GPUWIN's own design and icons
  (`docs/GWPANEL.MD`).
- README, CHANGES, GPL-2.0 licence, CRLF line-ending rules
  (`.gitattributes`), `.gitignore`.

### Device inventory
- `data/FAMILY.CSV`: 285 GPU families, ordered oldest to newest, with
  year, vendor, Linux kernel driver, Mesa OpenGL driver, Vulkan driver,
  emulation status and tier.
- `data/GPUIDS.CSV`: 1552 PCI IDs from the Linux 7.3 tables (fbdev, radeon,
  amdgpu, i915, xe, ast, mgag200, gma500, hibmc, vmwgfx, bochs,
  cirrus-qemu, vboxvideo, qxl, plus virtio-gpu and Hyper-V). NVIDIA and AMD
  IP-discovery parts are matched by PCI class.
- `docs/GPULIST.MD`: generated chronological table.
- `tools/GPUINV.PY`: the generator.

### Upstream sources (pinned, `tools/FETCH.PY`)
- Linux 7.3 (drivers/gpu, drivers/video, DRM headers), Mesa 26.3.2,
  FreeBSD 15.2 LinuxKPI, QEMU 11.2.0, 86Box 6.0 video models, DXVK 3.2.1,
  vkd3d-proton 3.2.

### P1 progress: ATI Mach64
- QEMU `gw-mach64` device model (`test/qemu/gw_mach64.c`): Mach64 CT, VT and
  3D Rage II (GT) register file, CRTC, PLL, DAC (6/8-bit, palette applied to
  direct-colour modes as on the integrated DAC), hardware cursor, vertical
  blank status and interrupt, and the 2D engine from 86Box 6.0.
- Video BIOS images for the model (`test/qemu/MKVGA.PY`, `SEAVGA.DIF`):
  SeaVGABIOS with the ATI Mach64 ROM, clock and driver information tables.
- LKPI (`src/COMMON/LKPI`): Linux kernel API subset (types, strings, formatting,
  memory, I/O, time, locking, work, timers, lists, PCI core with BAR sizing,
  resources, interrupts, DMA memory, firmware loading) and the fbdev core
  glue (registration, mode setting, panning, blanking, options).
- GWOS interface (`src/COMMON/GWOS/GWOS.H`) and the bare-metal backend used by the
  QEMU tests (`src/COMMON/GWOS/BM`).
- Linux atyfb, modedb, fbmon, fbcvt, fbcmap and cfb helpers compile
  unmodified against LKPI.
- GPUWIN mode list (`src/COMMON/CORE/GWMODE.C`): every resolution from 320x200 to
  7680x4320, 8/15/16/24/32 bpp and refresh rates from 24 to 600 Hz, with
  exact timings from the monitor's EDID, VESA DMT, CVT, CVT reduced
  blanking or GTF; the driver checks each one and a mode is offered only if
  the programmed rate is within 1 % of the nominal one. Monitor limits come
  from EDID; without EDID the defaults are 31-135 kHz and 50-240 Hz, and
  "all rates" lifts them. The Mach64 CT (4 MB) gets 2394 modes.
- Bare-metal test (`test/bm`): atyfb drives the QEMU Mach64 CT model in
  ten modes (640x480-8 at 60 and 120 Hz, 800x600-16 at 75 and 100 Hz,
  1024x768-32 at 85 Hz, 1024x768-8 at 100 Hz, 1280x1024-16, 1024x768-15,
  800x600-24, 1152x864-16), each set at its exact refresh rate; fills,
  copies, colour expansion and the hardware cursor are checked in video
  memory (61 checks) and on QEMU screenshots (10 screens): all pass, in
  about 15 seconds.
- GWCORE (`src/COMMON/CORE/GWCORE.H`): the interface every Windows front-end
  calls - adapters, mode list, mode setting at exact refresh rates,
  palette, panning, DPMS, fills, copies, colour expansion, sync, Windows
  AND/XOR hardware cursor (transparent and inverted pixels), and the switch
  back to the firmware's VGA text state. Tested on the Mach64 model (72
  checks, 13 screens), including VGA text after `gwcore_restore` and a
  mode set afterwards.
- Driver glue (`src/COMMON/CORE/GWGLUE.H`, `src/AMD/DRV/ATY/GWATY.C`): per-driver
  functions GWCORE needs beyond fbdev (cursor format, firmware state),
  compiled with the unmodified upstream source included.
- GWOS NT backend (`src/COMMON/GWOS/NT`): NT 3.1 kernel imports only, PCI
  mechanism #1, TSC clock with a fallback for CPUs without one.
- `GPUWIN.SYS` (`src/COMMON/NT/MINI/GWMINI.C`, `src/COMMON/NT/BUILD.PY`): one miniport for
  NT 3.1, 3.5, 3.51, 4.0, 2000, XP (i386) and XP x64 (amd64; the Linux code
  is built LP64 with `-mabi=ms` and converted to PE-COFF). Standard
  requests (modes with every refresh rate, mode set, frame buffer mapping
  and sharing, palette, hardware pointer, reset to VGA text with INT 10h
  mode 3), GPUWIN requests (`src/COMMON/NT/GWNTIO.H`: info, fills, copies, colour
  expansion, sync, pan, DPMS), Plug and Play, power and monitor (EDID)
  callbacks on 2000/XP. The i386 image imports only functions NT 3.1 has
  (`tools/CHKIMP.PY`).
- NT video port test bench (`test/ntvp`): the bare-metal test kernel loads
  the real `GPUWIN.SYS` i386 image, emulates the video port and kernel of
  NT 3.1, 4.0 and 2000/XP and sends the requests a display driver sends.
  On the Mach64 CT model: 2104 modes offered (640x480 up to 240 Hz),
  1024x768-32 at 84.90 Hz, 800x600-8 at 71.97 Hz, 1280x1024-16 at 74.85 Hz,
  palette, pointer, fills, copies and reset all correct.
- `GPUWIN.DLL` (`src/COMMON/NT/DISP`): the NT display driver, from WINVBE's
  (engine-managed frame buffer; NT 3.x build for CSRSS/WINSRV.DLL, NT 4.0
  and later build for WIN32K.SYS, x64 build; DirectDraw with WINVBE's CPU
  blits, YUV surfaces and emulated overlay; shadow frame buffer for turned
  or scaled desktops and colour tables). New in GPUWIN: solid fills and
  screen-to-screen copies on the GPU (DrvBitBlt and DrvCopyBits hooked,
  clip rectangles in batches, overlap-safe order), the monochrome hardware
  pointer (kept across mode switches, partly off-screen at the left and
  top edge), options from the miniport (`Gpuwin.*` registry values).
  WINVBE's software Direct3D HAL and OpenGL hooks are left out (GPUWIN's
  own come in P3/P4).
- The test bench also emulates the GDI engine (`test/ntvp/NTENG.C`) and
  runs the real `GPUWIN.DLL` on `GPUWIN.SYS` as Windows XP's GDI calls it:
  2104 modes from DrvGetModes, 1024x768-32 at 85 Hz, fills and copies on
  the GPU through complex clipping, a raster operation left to the engine,
  hardware pointer, full-screen console and back (42 checks, 10 screens,
  all pass).
- NT installation files from `tools/MKINF.PY` (OEMSETUP.INF for NT 3.x,
  INF for NT 4.0, 2000/XP and XP x64; device names from pci.ids), the bin
  layout from `tools/MKBIN.PY`.

### P1 progress: Windows 3.x (386 enhanced mode) and 9x
- `GPUWIN.386` (`src/COMMON/W9X`): one VxD for Windows 3.0, 3.1, 3.11 and
  95/98/ME. A NASM shell (DDB, protected-mode API, VMM service wrappers;
  device number 3C47h, Intel 3C48h, NVIDIA 3C49h, virtual 3C4Ah) and a C blob
  with the ported drivers, LKPI, GWCORE and the GWOS VxD backend
  (`src/COMMON/GWOS/VXD`). API: `src/COMMON/W9X/GWVXDAPI.H`.
- The blob is a file of its own (`tools/MKGWBIN.PY`: the image, its
  relocations and the PCI IDs it drives), because Windows' VxD loaders refuse
  (3.x) or leave out (98) a device of several MB. AMD, Intel and NVIDIA have
  one per generation (`tools/GWSRC.PY`, PARTS). The display driver picks the
  one with the computer's adapter in the SYSTEM directory and hands it over
  with GWV_LOAD; GWDOS.COM does the same on MS-DOS.
- The mode list is kept in `<name>.MOD` (SYSTEM directory) until the driver,
  the card or the monitor changes (`gwcore_modes_key`).
- Windows 3.x gives contiguous physical pages only while devices start:
  GPUWIN.386 keeps a 1 MB pool from Device_Init; single pages come from
  plain fixed pages and _CopyPageTable gives their physical address.
- Blocks of 64 KB and more come from _PageAllocate (the Windows 3.0/3.1
  heap refuses blocks of several MB, such as GEM objects).
- Tested on Windows 3.0 and 3.1 (QEMU, 386 enhanced mode, all drivers in
  GPUWIN.BIN): ATI Mach64 CT and Intel G45 (i915) at 1024x768x16, desktop,
  text, menus, fills and the hardware pointer correct. The first mode list
  of the i915 takes long under QEMU (every mode is checked by the driver).
- VMM test bench (`test/w9x`): loads the real GPUWIN.386 (LE fixups),
  emulates INT 20h (Map_Flat, _HeapAllocate, _HeapFree, _MapPhysToLinear)
  and calls the API as the display driver does: 2104 modes, 1024x768-32 at
  84.90 Hz, fills, copies, colour expansion, hardware pointer (also off
  the left edge), 8 bpp palette, back to VGA text (19 checks, 4 screens,
  all pass).
- `GPUWIN.DRV` (`src/COMMON/W16`): the display driver for Windows 3.0, 3.1/WfW
  and 9x, from WINVBE.DRV (Open Watcom). With GPUWIN.386 the modes come
  from the GPU driver at every refresh rate, and fills, screen copies, the
  palette and the hardware pointer go to the GPU (`GWDRV.C`); without it
  (standard mode, no supported GPU) the video BIOS as in WINVBE. Built
  for Windows 3.0, 3.1 and 9x (OEM resources per family). Installation
  files: OEMSETUP.INF for Windows 3.1, one .INF per driver file for 9x.
- Tested on the user's disks in QEMU (not on real hardware):

  | Windows | Adapters |
  |---|---|
  | 3.0, 3.1 | standard VGA, Cirrus, virtio, QXL (installed with GWINST) |
  | 95 RTM, ME | standard VGA |
  | 98 SE | those four; gw-mach64, gw-r128, gw-radeon (R100), gw-avivo (X1300), gw-gcn (RX 460), gw-nv (TNT2), gw-nv50 (8600 GT), gw-i810, gw-i830 (965G) |

  Each: setup, desktop, MS-DOS box in a window, full screen and back. ME also
  dxdiag's DirectDraw test.
- Open: one "Winoldap" fault on Windows 95 in about 36 changes to a
  full-screen MS-DOS box and back; DirectDraw and Direct3D without hardware
  acceleration on adapters with a frame buffer in system memory; dxdiag shows
  no driver version; the other models of each family and Windows 98 FE are
  untested. QEMU: start 9x with `-cpu qemu32,-apic`; SeaBIOS leaves the local
  APIC off after a warm restart, and Windows then waits for the timer at its
  logo.

### Windows 1.x and 2.x (real mode)

- GWDOS.COM (`src/COMMON/DOS`): the package's GPU drivers in extended memory,
  called from real mode; GWINST.EXE installs and removes. GPUWIN.DRV for
  Windows 1.0x and 2.x (`src/COMMON/W16`), GWPANEL (`src/COMMON/PANEL16`).
- Tested with the user's Windows 1.01 and 2.03 on MS-DOS 6.22 in QEMU, not on
  real hardware. 2.03: every GPU model of `test/qemu` that has a driver and
  QEMU's standard VGA (up to 2560x1440 at 120 Hz), Cirrus and virtio; 1.01:
  Mach64 and standard VGA (1920x1080). Windowed and full-screen MS-DOS
  programs, Alt+Tab, window moves and a live change of the refresh rate on
  2.03.
- Missing: QXL (needs more than the 64 MB HIMEM 2.x gives), more colours in
  icons, rotation and scaling. Windows 1.01 with a mouse and full-screen
  MS-DOS programs are untested. Windows/386 2.11 does not start on MS-DOS
  6.22, with its own display driver either; it needs MS-DOS 3.3 to 5.0. In its
  virtual 8086 mode GWDOS cannot run: the video BIOS is used there.
- 32-bit GPU drivers inside Windows/386 (WIN386.386 has no loadable drivers):
  not started.

### P2 progress: ATI Rage 128 (aty128fb)
- QEMU `gw-r128` device model (`test/qemu/gw_r128.c`, `gw_r128_accel.inc`):
  Rage 128 GL (RE), Rage 128 Pro (PF) and Pro Ultra (TF); register file,
  CRTC, PPLL (reference, feedback and post dividers, atomic update), DAC
  with the palette on direct colour, 6/8-bit DAC, 64x64 monochrome cursor,
  vertical blank status and interrupt, 2D engine (all ROP3s, solid brush,
  screen copies in every direction, host data in mono and colour, scissors,
  write mask, 8 to 32 bpp). SeaVGABIOS ROMs with the Rage 128 BIOS header
  and PLL block (`vgasrc/r128-tables.S` in `SEAVGA.DIF`).
- Glue `src/AMD/DRV/ATY128/GWAT128.C` around unmodified aty128fb: firmware
  CRTC/PLL/DAC state saved before probe and restored for VGA text; fills,
  copies and monochrome expansion on the 2D engine (24 bpp as bytes, as
  the Linux 2.4 driver did); the hardware cursor in the last 4 KB of video
  memory; the 8-bit DAC on every mode set; the 16 bpp pseudo palette
  corrected (upstream puts twice the index in the green field).
- GWCORE glue hooks `save` (before the driver's probe) and `attach` (once
  per adapter); glue initcalls run before the driver initcalls.
- Results: bare-metal test 72/72 and 13/13 screens on each of RE, PF and
  TF; NT bench 42/42, 10/10 screens; 9x bench 19/19, 4/4 screens. The
  Mach64 results are unchanged. Cross-check on QEMU's own `ati-vga`
  (`model=rage128p`): all 72 video memory checks pass; its screens differ
  where ati-vga itself stops (no palette on direct colour, no cursor in
  screen dumps, no return to VGA text).
- INF files list 82 device IDs (35 Mach64, 47 Rage 128).

### P2 progress: NVIDIA Riva TNT family (rivafb)
- QEMU `gw-nv` device model (`test/qemu/gw_nv.c`, `gw_nv_accel.inc`): Riva
  TNT, TNT2, TNT2 Ultra, Vanta, TNT2 M64 (NV4 architecture). PMC, PFIFO
  with the channel 0 USER area in PIO mode, PTIMER, the VGA mirrors (PVIO,
  PCIO, PDIO), PFB, PEXTDEV straps, PCRTC (start address, vertical blank
  interrupt, raster position), PRAMDAC (VPLL, general control: 565, 8 bits
  per colour, palette for direct colour; cursor position; load detection),
  PRAMIN with RAMHT object lookup, PGRAPH 2D objects (ROP, clip, pattern,
  GDI rectangle and text fills and monochrome expansion, image blit,
  surfaces), the 32x32 A1R5G5B5 cursor. Display geometry from the VGA CRTC
  and the NV extended registers. SeaVGABIOS ROMs with the NVIDIA IDs.
- Glue `src/NVIDIA/DRV/RIVA/GWRIVA.C` around unmodified rivafb: cursor position
  with the hot spot, the Windows AND/XOR pointer (inverted pixels with the
  alpha bit clear), the CalcVClock pixel clock limit for the mode list.
- GWCORE: opens each adapter (rivafb saves the firmware state in fb_open)
  and returns to VGA text through the driver's last fb_release when there
  is no glue restore; monochrome data in the row alignment the driver asks
  for (pixmap.scan_align); a per-glue pixel clock limit.
- LKPI: empty device-tree lookups, fb_pad_aligned_buffer, vgastate.c
  (save_vga/restore_vga) built from Linux.
- Results on `gw-nv`: bare-metal test 72/72 and 13/13 screens on TNT,
  TNT2 and Vanta; NT bench 42/42 on TNT and TNT2; 9x bench 19/19 on TNT
  and TNT2. All 2D drawing of rivafb went through the modelled PGRAPH
  objects (rivafb has no CPU fallback with acceleration on).
- INF device IDs now come from the built drivers' own PCI tables as well
  (the inventory files TNT and later under nouveau): 123 IDs, 41 of them
  rivafb's (the Aladdin TNT2, which rivafb rejects, is left out).
- Model limits: Riva 128 (NV3), NV10 and later register differences, the
  image-from-CPU, line and triangle objects, DMA channels (nvidiafb) are
  not modelled yet; instance memory is separate from video memory.

### P2 progress: Intel 740 (i740fb)
- QEMU `gw-i740` device model (`test/qemu/gw_i740.c`): i740 AGP (7800) and
  the Real3D PCI board (00D1); VGA core with the XR and MR extension
  registers (I/O ports and MMIO BAR), DISPLAY_CNTL, pixel pipe (8-bit DAC,
  colour mode, gamma), extended CRTC registers, VCLK2, strapped memory
  size, and DDC on XR62/XR63 to a monitor with QEMU's EDID (i2c-ddc).
- Glue `src/INTEL/DRV/I740/GWI740.C` around unmodified i740fb: the firmware state
  (extension registers through MMIO, VGA registers, fonts and palette
  through Linux vgastate.c) saved before probe and restored for VGA text;
  i740fb's per-depth DAC speed and memory limits applied in check_var.
- LKPI: bit-banged I2C (`LKPII2C.C`: i2c_bit_add_bus, i2c_transfer) and
  Linux fb_ddc.c, so drivers read the monitor's EDID over DDC; the mode
  list then follows the monitor's limits.
- GWCORE reports GPU drawing only when the driver accelerates it
  (FBINFO_HWACCEL_*); i740fb draws with the CPU, so the front-ends draw
  themselves and use the software pointer.
- Results on `gw-i740`: bare-metal test 62/62 and 13/13 screens (AGP 8 MB
  and PCI 4 MB); NT bench 36/36; 9x bench 19/19. The NT and 9x benches now
  follow the adapter's capabilities.
- INF device IDs: 125.

### P2 progress: Intel 810/815 (i810fb)
- QEMU `gw-i810` device model (`test/qemu/gw_i810.c`, `gw_i810_blit.inc`):
  i810, i810-DC100, i810E, i815. Graphics memory is system memory through
  the GTT (PGETBL_CTL, PTE window at MMADR + 10000h), for the aperture BAR,
  the display and the engine; VGA core with the extension registers,
  PIXCONF, display base, dot clock (DCLK_2D/DCLK_0DS), 64x64 two-plane
  cursor in physical memory with extended palette colours, the instruction
  ring with COLOR_BLT, SOURCE_COPY_BLIT and MONO_SOURCE_COPY_IMMEDIATE
  (any ROP3, both directions), FRONT_BUFFER; DDC on GPIOA.
- LKPI AGP backend (`src/COMMON/LKPI/LKPIAGP.C`): the steps of Linux intel-gtt's
  i810 path (64 KB table, PGETBL_CTL, PTEs) with contiguous system memory
  from the OS; GPUWIN.386 gets contiguous pages from _PageAllocate.
- Glue `src/INTEL/DRV/I810/GWI810.C` around unmodified i810fb: 2D engine on and
  8 MB of graphics memory (i810fb options), cursor with hot spot and
  negative positions, the Windows pointer, the fixed information before
  the first mode set.
- Results on `gw-i810`: bare-metal test 72/72 and 13/13 screens (i810 and
  i815, EDID read over DDC); NT bench 39/39; 9x bench 19/19.
- INF device IDs: 131.

### P2 progress: ATI Radeon R100-R420 (radeonfb)
- QEMU `gw-radeon` device model (`test/qemu/gw_radeon.c`,
  `gw_radeon_accel.inc`): Radeon 7200 (R100), 7000 (RV100), 7500 (RV200),
  8500 (R200), 9000 (RV250), 9200 (RV280), 9700 (R300), 9600 (RV350), 9800
  (R350), X600 (RV380), X800 (R420). Register file with MM_INDEX/MM_DATA
  (registers and memory), memory controller window (MC_FB_LOCATION,
  DISPLAY_BASE_ADDR), primary CRTC, pixel PLL with PPLL_DIV_SEL and the
  atomic update, DAC with the palette applied in every depth and a second
  palette for CRTC2, DAC load detection, 64x64 monochrome cursor, vertical
  blank, four DDC GPIO ports with a CRT monitor (analog EDID) on the VGA
  port, and the 2D engine (pitch/offset registers in 64-byte and 1 KB
  units, exclusive scissor, every ROP3, write mask, host data).
- SeaVGABIOS ROMs with the Radeon BIOS header, PLL block (27 MHz / 12, the
  PPLL range of each family) and connector table (DVI-I and CRT).
- Glue `src/AMD/DRV/RADEON/GWRADEON.C` around unmodified radeonfb: VGA
  registers, fonts and palette saved before the probe and restored with
  radeonfb's init_state for VGA text; colour expansion on the 2D engine;
  the hardware cursor and the Windows pointer; the pixel clock ceiling of
  the BIOS PLL range.
- LKPI: ktime, sysfs binary attributes (accepted, not shown), radeonfb
  ioctl numbers, `I2C_CLASS_HWMON`, `isprint`.
- Results on `gw-radeon`: bare-metal test 66/66 and 12/12 screens on all
  eleven models (radeonfb has no 24 bpp; the benches skip depths that are
  not in GWCORE's mode list); NT bench 44/44; 9x bench 19/19. QEMU's own
  `ati-vga` (rv100) as a cross-check: radeonfb probes, reads the BIOS PLL
  block and EDID; its screens differ where ati-vga has no palette in
  direct colour and reports a flat panel.
- INF device IDs: 229.

### P2 progress: NVIDIA Riva 128 (rivafb, NV3)
- `gw-nv` model `riva128` (SGS-Thomson 12D2:0018, 4 or 8 MB SGRAM): PRAMIN
  also at BAR1 + 0xC00000, PFB_BOOT_0 straps, vertical blank in
  PGRAPH_INTR_0 bit 8, start address in CR0D/CR0C/CR19/CR2D, cursor in
  instance memory (CR31 bits 3-7), and the NV3 PGRAPH objects: RAMHT with
  the class in the context, one-word instances (colour format, mono bit
  order, source buffer, destination mask), buffers BOFFSET0-3/BPITCH0-3 with
  the formats in 0x6A8; NV3 classes run as their NV4 counterparts.
- Glue: rivafb declares direct colour on NV3, but its RAMDAC setup keeps the
  palette out of direct colour and its 2D engine takes true-colour values,
  so the glue declares true colour and keeps both colour tables equal.
- GWCORE's mode list now holds only modes whose depth and colour layout the
  driver keeps (rivafb turned 24 into 32 bpp, and 5-6-5 into 5-5-5 on NV3);
  the benches skip depths that are not offered and use 5-5-5 where 5-6-5
  is missing.
- Results on `gw-nv,model=riva128`: bare-metal test 42/42 and 8/8 screens
  (no 5-6-5 or 24 bpp on the chip); NT bench 44/44; 9x bench 19/19. All
  other families rerun: unchanged (the TNT now skips 24 bpp).

### P2 progress: NVIDIA GeForce 256 to GeForce 7 (nvidiafb)
- `gw-nv` models `geforce256`, `geforce2mx`, `geforce2gts`, `geforce4mx`,
  `geforce3`, `geforce4ti`, `fx5600`, `fx5200`, `fx5900`, `geforce6800`,
  `geforce6600`, `geforce6200`, `geforce7800`, `geforce7600`,
  `geforce7300` (NV10 to G73): memory size in PFB 0x20C, the NV40 core and
  memory PLLs in PMC space, the two-stage pixel PLL, the DMA channel (push
  buffer through the DMA object of PFIFO_CACHE1_DMA_INSTANCE, PUT/GET in
  the USER area, jumps), NV40 RAMHT entries, classes 0x62, 0x9F and 0x4A
  (its own method layout), DDC on CR3E/CR3F with a CRT monitor.
- Glue `src/NVIDIA/DRV/NVIDIAFB/GWNVIDIA.C` around unmodified nvidiafb: cursor with
  hot spot, the Windows pointer, the frame buffer without the push buffer
  and cursor memory. GWCORE glues may now turn a driver away from a device
  (`accept`): the Riva 128 and the TNT family go to rivafb, GeForce and
  later to nvidiafb.
- INF device IDs for nvidiafb come from pci.ids by the chip families
  nvidiafb knows (it binds NVIDIA display devices by class).
- Results: bare-metal test 66/66 and 12/12 screens on all fifteen GeForce
  models (EDID read over DDC on each); NT bench 44/44 and 9x bench 19/19 on
  GeForce2 MX, FX 5200, 6800 and 7600; the TNT2 stays with rivafb; all other
  families rerun unchanged.
- INF device IDs: 626.

### P2 progress: Intel 830M to 965GM (intelfb)
- intelfb left Linux in 6.8; `tools/FETCH.PY` takes it from Linux 6.7
  (sparse checkout) and puts it back into the upstream tree.
- QEMU model `gw-i830` (`test/qemu/gw_i830.c`), models `i830m`, `i845g`,
  `i855gm`, `i865g` (gen 2), `i915g`, `i915gm`, `i945g`, `i945gm` (gen 3),
  `i965g`, `i965gm` (gen 4): stolen memory set in the host bridge's GMCH
  control word, the graphics translation table (in MMIO on gen 2 and gen
  4, BAR 3 on gen 3) with pages from system memory, pipe A with the
  display plane formats, the 48 MHz (8xx) and 96 MHz (9xx) DPLL formulas,
  the analogue DAC, the two-plane cursor (graphics address on the desktop
  845G/865G, physical address on the mobile and 9xx chips), the primary
  ring with the colour, copy and mono-expansion blits, and a CRT monitor
  on GPIOA DDC.
- LKPI: read-only devices for drivers that look up another PCI function
  (intelfb reads the host bridge), the gen 2/3/4 GTT layouts in the agpgart
  layer, `screen_info`.
- Glue `src/INTEL/DRV/INTELFB/GWINTELF.C` around unmodified intelfb: the
  hardware cursor on (intelfb's `hwcursor` option), the pitch set before
  the mode (intelfb works out the mode with the old pitch), the AND/XOR
  cursor format on the 845G/865G (intelfb picks the 3-colour one), the
  Windows pointer, save and return to VGA text.
- Results: bare-metal test 60/60 and 11/11 screens on all ten models (no
  15 or 24 bpp: intelfb has 5-6-5 and 8888 only; one mode refused by
  intelfb's own PLL search, as on the real chips); NT bench 39/39 and 9x
  bench 19/19 on i830m, i845g, i855gm, i865g, i915g, i915gm, i945g,
  i965g, i965gm; all other families rerun unchanged.
- INF device IDs: 638.

### P2 progress: the DRM core on LKPI
- The DRM core of Linux 7.3 builds unchanged on LKPI: drm, drm_kms_helper,
  the GEM shmem helpers and the in-kernel clients (58 files), with lib/rbtree,
  interval tree, seq_buf, video/hdmi, the dma-buf fences (dma-fence, -resv,
  -chain, -unwrap, -array), the panel orientation quirks and the fbdev
  system-memory helpers. 96 units compile with implicit declarations, implicit
  int and pointer/integer mixing as errors.
- New LKPI parts: `LKPIKRN.H/.C` (limits, 64-bit atomics, kref, seqcounts,
  RCU and lockdep for one CPU, wound/wait mutexes, scoped guards, IDR/IDA and
  an XArray subset, polled high-resolution timers, the current task, lists,
  bitmaps, no-op tracepoints), `LKPIMM.H/.C` (pages and folios, shmem files
  for GEM objects, files and inodes, vmap, DMA mapping, work queues, kthread
  workers, sysfs and the device model, seq_file, sort), `LKPIDRM.C` (scatter
  tables, dma-buf and sync_file refused). kmalloc keeps the block size
  (krealloc, ksize); LKPI's waits run armed high-resolution timers.
- The first DRM driver, bochs (QEMU/Bochs std VGA), runs on the bare-metal
  bench: EDID read, modes probed, atomic mode set, DRM fbdev emulation
  registers fb0 and GWCORE finds it.
- GWKMS (`src/COMMON/CORE/GWKMS.C`), GPUWIN's in-kernel DRM client, takes the place
  of clients/drm_client_setup.c: every DRM driver that calls
  drm_client_setup() gets an fb_info in front of it, so GWCORE and the
  front-ends drive DRM drivers as fbdev drivers. fb_check_var turns the
  requested timing into a DRM mode and asks the driver with an atomic test
  commit (every resolution, depth and refresh rate the driver accepts);
  fb_set_par commits it. Every mode's framebuffer lies in one dumb buffer;
  drawn rectangles are flushed to the driver (shadow-buffer drivers copy
  them then); 8 bpp palettes go to the CRTC's LUT; blanking is DPMS.
  `gwkms_off` turns the outputs off before a glue returns to VGA text.
- Glue `src/VIRTUAL/DRV/BOCHS/GWBOCHS.C`: VGA state saved before probe; back to VGA
  text with the VBE extensions off.
- Results on QEMU `-device VGA`: bare-metal test 17/17 and 4/4 screens
  (756 modes, 32 bpp only as bochs offers; 1024x768 at 85 Hz set by
  bochs-drm, return to text, a mode again, drawing straight into the frame
  buffer with a flush): 19/19.
- GWCORE gives front-ends the frame buffer's kernel address (`fb_virt`) and
  `GW_CAP_FLUSH` with `gwcore_flush` for DRM drivers that show drawing only
  after a flush; DRM buffers in a PCI aperture keep a physical address
  (LKPI lists its ioremaps). The NT, 9x and 3.x front-ends use both when a
  DRM driver joins their builds.

### P2 progress: Intel G33 and later (i915)
- Driver set `i915`: the 311 files kbuild builds for CONFIG_DRM_I915 without
  debugfs, PMU, hwmon, PXP, GVT and selftests (list from i915's Makefile),
  the DRM display helpers, TTM, the buddy allocators (drm_buddy, gpu buddy),
  drm_panel, drm_mipi_dsi and intel-gtt; 432 units compile and link into the
  bare-metal bench (3.6 MB).
- LKPI additions for it: `LKPIEXT.H/.C` (wait queue entries, tasklets,
  radix tree, slab caches, list LRUs, shrinkers, io_mapping, kobject
  attributes, notifier chains, runtime PM and PM QoS, PWM, backlight, GPIO,
  CEC and auxiliary bus left empty, PCI by bus and class, bitmaps, number
  parsing), lock-less lists, I2C algorithms with bus locking (bit-banging is
  `i2c_bit_algo`), overlay headers in `src/COMMON/LKPI/INC` (asm/intel-family.h,
  linux/dma-mapping.h, linux/pagemap.h).
- Glue `src/INTEL/DRV/I915/GWI915.C`: the graphics stolen memory found as Linux's
  x86 early quirks find it (same chip table and registers); the 830M to
  965GM stay with intelfb (`-DGW_I915_ALL` gives them to i915 in test builds).
- LKPI tasks (`src/COMMON/LKPI/LKPISCH.C`): work queue workers (four, with the
  per-queue limit of ordered queues), delayed work, timers and kernel
  threads run as cooperative tasks on stacks of their own (64 KB; context
  switch for i386 cdecl and the Microsoft x64 convention). A task gives the
  processor away where Linux code may sleep (wait queues, completions,
  msleep, schedule_timeout, a contended mutex or ww_mutex, flush and
  cancel); there the timers due, the high-resolution timers, the polled
  interrupt handlers (`gwos_irq_polled`: bare metal and VxD), irq_work and
  tasklets run. ww_mutex does wound/wait by acquire stamp. GWCORE drains
  the queues at each entry point.
- LKPI: `vmap_pfn` (frames in a row through ioremap), write-combined CPU
  maps allowed (`pat_enabled`).
- QEMU gw-i830 now emulates what i915 needs on the 965 and G4x: stolen
  memory as physical memory at BSM, GTT larger than the aperture, both
  pipes and planes with vertical blank timing, frame counters, interrupts,
  rings with MI commands and batch buffers, the hardware status page,
  GMBUS, CRT hot plug, GDRST; new models G33, G45, GM45 (video BIOS images
  too). intelfb still passes on all ten older models (61/61).
- Results (bare-metal bench, Linux 7.3 i915 unmodified): G33, G45 and GM45
  pass 39/39 with 8/8 screens (every mode and refresh rate GPUWIN offers in
  16 and 32 bpp, GPU-side direct writes, return to VGA text, mode after
  text); the 965G passes too in test builds (`-DGW_I915_ALL`).
- Glue: the frame buffer through the GTT aperture (one physical range for
  the Windows front-ends, written write-combined); back to VGA text from the
  display state the video BIOS left (G33, G4x); `leave_text` hook in
  GWCORE so that the driver finds the hardware as it left it.
- GWKMS: hardware cursor for DRM drivers through the CRTC's cursor plane
  (64x64 ARGB from the Windows AND/XOR planes; AND and XOR both set, which
  ARGB cannot invert, comes out black).
- LKPI: interrupt handlers are polled on every system (bare metal, VxD, NT):
  the device's INTx is turned off (PCI 2.3), so nothing is asserted that no
  one claims; LKPI has no interrupt levels to protect its lists from a real
  ISR.
- i915 is in the NT and 9x builds; the INF files list the G33, Pineview,
  G45 and GM45 IDs (more families as they are verified).
- Ironlake (gen 5, `gw-i830,model=ilk`, on `-M q35`): the model has the
  display engine, GT and south interrupts, the PCH DPLLs, analog port
  (hotplug), transcoders, FDI (locked at once), GMBUS and GPIO at 0xc5000,
  and the BIOS's VGA path through the PCH. i915 runs it on the bare-metal
  bench with every check passing (modes, refresh rates, return to VGA
  text through the glue's PCH restore).
- Sandy Bridge (gen 6, `model=snb`, `-M q35`): video and blit rings,
  MI_FLUSH_DW, gen 6 PIPE_CONTROL, forcewake, GT FIFO, pcode, GGC in the
  graphics device, Cougar Point DPLL select; all bench checks pass.
- Ivy Bridge (gen 7, `model=ivb`): gen 7 interrupt bits, status pages,
  cursors, fuses, memory latencies; all bench checks pass. LKPI's page
  arena lets vmap map i915's multi-block internal objects.
- Haswell (gen 7.5, `model=hsw`): power wells, LCPLL, DDI E with FDI
  auto training, Lynx Point sideband and iCLKIP, VEBOX ring; the glue's
  text-mode path covers the DDI/LPT CRT route; all bench checks pass.
- Broadwell (gen 8, `model=bdw`): execlists (ELSP, CSB), PPGTT walks,
  64-bit GTT, gen 8 interrupt banks; all bench checks pass. The model's
  blitter still parses the pre-gen 8 command layouts (i915 does not use
  the blitter itself; needed for GPUWIN's own 2D path on gen 8+).
- Skylake (gen 9, `model=skl`): HDMI on DDI B (no analog port on gen 9),
  DPLLs, DBUF, universal planes, gen 9 forcewake, pcode handshakes; all
  bench checks pass, through the VxD too.
- i915 GPU 2D (GWKMS kms_fill/kms_copy): G33, G45, Ironlake (render
  engine), Sandy Bridge to Tiger Lake (blitter engine; Broadwell and
  later through the kernel context's PPGTT) draw fills and copies with
  XY_COLOR_BLT/XY_SRC_COPY_BLT; the GT now starts on every one of them
  (it was wedged from Ironlake on: GPU reset, status page, MI_FLUSH_DW
  and, from Broadwell, the GGTT size in the model). Colour expansion
  (text) is still drawn by the CPU.
- Kaby Lake and Coffee Lake (`kbl`, `cfl`), Ice Lake (gen 11, `icl`):
  all bench checks pass. The glue's text-mode path covers combo PHY DDIs
  only (Type-C DDIs C-F on Ice Lake and later not yet).
- Tiger Lake (gen 12, Iris Xe, `tgl`): gen 12 CSB format, display state
  buffers, TGL DDI select and DPLLs; all bench checks pass.
- radeon KMS (`radeonkms`, in the NT and 9x packages for R500, the
  discrete R600 family (DCE 2 and 3), R700 and Evergreen; VxD bench 19/19
  on gw-avivo with 8 to 32 bpp): R100 to R420 pass on gw-radeon; R500 (X1300) passes on
  gw-avivo with GPUWIN's own AtomBIOS (MKATOM.PY: data tables, mailbox
  command tables). RV610 (HD 2400, model=hd2400), RV620 (HD 3450, DCE
  3, model=hd3450), RV710 (HD 4350, R700, model=hd4350) and Cedar (HD
  5450, Evergreen, DCE 4, model=hd5450: the DCE 4 display registers of
  CRTCs 0 and 1 map onto the model's AVIVO ones) pass with acceleration
  on: the model runs the CP ring and indirect buffers
  (registers, fences, CP DMA buffer moves, semaphores), the async DMA
  engine (R700), the GART, the interrupt handler ring and UVD's ring
  (1.0 and 2.2); radeon's ring and IB tests pass on the GFX, DMA and UVD
  rings (bare metal 63/63, VxD bench 19/19). 2D: on R700 and Evergreen
  GPUWIN's fills and copies run on the async DMA engine (GWKMS kms_fill/
  kms_copy/kms_sync; bench screens right with the GPU drawing, 10 000+
  DMA fill rows a run); colour expansion (text) and ROPs other than copy
  stay on the CPU, and so do R500 and R600 (no DMA fill there; the CP's
  3D engine would draw them). The 3D engine is not drawn by the model; the SMC (R700, Evergreen) is not modelled (radeon's DPM
  gives up and the clocks stay as the BIOS set them; why the SMC upload
  already fails is still open). On DCE 4 the AtomBIOS's SetPixelClock
  (version 1.1) is not the version radeon programs the display engine
  PLL with (a logged error, no effect on the model). R500's CP is not modelled
  (radeon runs it without acceleration). Not in the packages yet: the
  IGPs (RS780, RS880, Palm, Sumo). Next: Northern Islands (DCE 5),
  Southern and Sea Islands (DCE 6 and 8), then amdgpu.
- nouveau (`nouveau`, in the NT and 9x packages for G84 to GT218, Fermi
  GF100 to GF119, Kepler GK104 to GK208 and Maxwell GM107): every
  nouveau source builds (757 units, NV04 to Blackwell). QEMU `gw-nv50`
  (G84, G86, G92, G94, G96, G98, GT200, GT215, GT216, GT218, GF100, GF104,
  GF106, GF108, GF110, GF114, GF116, GF119, GK104, GK106, GK107, GK110,
  GK208, GM107; all pass the bench): BAR1/BAR3 through the page tables
  (NV50 and Fermi formats), the 507D and the 907D displays, the EVO display (core, base,
  cursor channels, supervisors, notifiers), DDC; synthetic video BIOS
  tables (MKNVBIOS.PY). Bare-metal bench 63/63 with every screen right,
  VxD bench 19/19. PFIFO and PGRAPH are register files only: nouveau
  creates its acceleration channels. PFIFO (G84 to GT218): the model
  runs the GPFIFO channels (push buffers, RAMHT objects, semaphores, the
  non-stall interrupt), the 2D engine and M2MF; GPUWIN's fills and copies
  go to the 502D engine on nouveau's kernel channel (bench screens right,
  45 rectangles and 17 blits a run, NT bench 44/44). Next: Fermi and
  later channels (USERD in memory, the GF100 2D class 902D), Fermi's PGRAPH falcons
  (FECS/GPCCS), block-linear scanout, then GM20x and Pascal (the GM200
  display; GR firmware), Volta and later (the window display).
- amdgpu (`amdgpu`, Volcanic Islands and later; Southern and Sea Islands
  stay with radeon): all 1105 units of the set build (amdgpu, powerplay
  and SW SMU, DC with DML, RAS, the XCP partition driver; the file list
  comes from amdgpu's own Makefiles through tools/KMAKE.PY) and the
  bare-metal bench links with no missing symbol. It leaves radeon's chips
  alone. On the new gw-gcn QEMU model (Polaris 11, Radeon RX 460) amdgpu
  initializes completely: SMC firmware and DPM table (PowerPlay), GART and
  VMs, the interrupt ring, the GFX ring, KIQ and 8 compute queues, SDMA 0/1,
  UVD 6 with its encode rings, VCE 3, all ring and IB tests; DC drives the
  DCE 11.2 display (EDID over DDC1, HPD, timing through the AtomBIOS,
  surfaces, cursor, LUT, vblank, V_UPDATE and page-flip interrupts). Bench
  46/46 with every screenshot right but one cursor point in the first
  mode; text mode comes back. 2D: fills and copies on SDMA (amdgpu's buffer
  functions). Not in the packages yet (the NT and 9x benches next). Then
  Vega and Navi (IP discovery, PSP).
- GPU firmware: `GPUWIN.FW` (MKFW.PY) read on NT (System32), Windows 9x
  (IFSMgr ring-0 file I/O) and Windows 3.1 (MS-DOS through Exec_VxD_Int)
  from the system directory, and on the benches (both VxD routes run on
  the 9x bench). Windows 3.0 has neither route. Missing: copying it from
  the INF files (it is copied by hand, README.md).
- NT video port bench (test/ntvp): runs again with the kernel, HAL and
  engine imports GPUWIN.SYS and GPUWIN.DLL gained (one processor, no
  threads, polled interrupts); Mach64, R500, G84, GF108, GK104 and
  GeForce 6800 pass.
- Next on Intel: Rocket/Alder Lake (display 12/13), DG1/DG2 (Arc), the
  Type-C PHY path in the glue, i915 on the NT and 9x benches and on ReactOS, 8
  bpp modes (C8) through GWKMS.

### Interrupt routes (MSI-X, MSI, INTx, polling)

- LKPI's `request_irq` takes the first route that works: MSI-X, MSI (through
  rdc-lib-msi4nt on NT 3.1 to XP x64), INTx (PCI 2.3 functions only: the line
  is masked with Interrupt Disable until the handler has run), polling.
  Handlers always run in task context in the GPUWIN service thread
  (`src/COMMON/GWOS/NT/GWNTSVC.C`), with the core locked.
- msi4nt 1.1.0 is built with GCC from `src/COMMON/EXT/MSI4NT/MSI4NT.H`
  (`tools/MSI4NTGCC.PY`): the classic image in `bin\NT`, the WDM image (with
  GPUWIN's own routine lookup, no MSI4HLPR.SYS) in `bin\2KXP`.
- Poll period: 2000 and later ExSetTimerResolution; NT 3.5 to 4.0
  HalSetTimeIncrement (977 us on NT 3.51); NT 3.1 has neither and its HAL
  keeps IRQ 8, so polling there runs at the 15 ms clock tick.
- Read in QEMU (gw-i830 G45, `pentium,+apic`):
  - NT 3.1: MSI delivered (msi4nt, Standard PC HAL); INTx (`msi=off`)
    delivered; polling (`msi=off,pci23=off`) at 15 ms.
  - NT 3.51: MSI delivered; polling at 977 us. Desktop on i915 in both.
- NT 4.0 SP1: MSI delivered through msi4nt on the G45.
- Not yet: Windows 3.x/9x (GPUWIN.386 still polls whenever LKPI waits), XP
  and 2000 runs of the WDM image, Vista and later (native MSI).

### Real NT 3.x systems (the user's images)

- NT 3.1 (IDE): GPUWIN starts on the Mach64 CT (800x600 16-bit) and the
  Intel G45 (i915). NT 3.1's video port fails a miniport with an interrupt
  routine and no interrupt; GPUWIN then starts again without one.
- NT 3.51 (IDE, built from the NT 3.1 disk and the NT351 tree): installed
  through the Display applet; Mach64 CT test bitmap at 640x480 16-bit
  240 Hz; i915 desktop.
- NT 4.0 SP1, Windows 3.0 and 3.1: see their own sections (Mach64 CT and
  Intel G45 work on all three). 2000 (AHCI) waits for its image.

### Real NT test system: ReactOS
- `test/os/ROSINST.PY` installs ReactOS 0.4.16 (official release ISO,
  checksums checked) into a QEMU disk without user input (remastered boot
  menu and answer file); `test/os/ROSRUN.PY` boots it on a GPUWIN QEMU GPU
  model with the 2000/XP driver files in C:\ReactOS\inf and records the
  kernel debug output and screenshots.
- On `gw-i830,model=i865g`, ReactOS installs GPUWIN through Plug and Play,
  GPUWIN.SYS binds intelfb to the 865G and win32k loads GPUWIN.DLL.
- Fixed for it: ReactOS's videoprt resolves only some names through
  VideoPortGetProcAddress (not VideoPortGetAccessRanges); GPUWIN.SYS then
  takes the next display function on the bus.

### Toolchains (verified)
- Open Watcom v2: 16-bit Windows NE driver DLL (`.DRV`) and LE VxD link.
- MinGW-w64 GCC 13: NT kernel-mode driver (`.SYS`) for x86 and x64.
- QEMU 11.2.0 built for i386 and x86_64 as the test emulator.

## Missing

Everything below is still to be written. Order follows the phases.

### P1 - Foundation with ATI Mach64
- QEMU model: VT/GT overlay and scaler (block 1 registers), 3D engine of
  the 3D Rage family, LCD panel registers of Rage LT/Mobility, DDC.
- GWOS backend: WDM (Vista to 8.1).
- `GPUWIN.DRV`: run on real Windows 3.x/9x; the 32-bit DirectDraw HAL
  (`GWDD32.DLL`, from WINVBE's WVBDD32.DLL) and the DirectDraw flips
  through GWV_PAN; transparent text on GPUs other than the Mach64, Riva
  and GeForce (glue `mono_trans`); interrupts (VPICD) in
  GPUWIN.386; GWINST (the DOS installer) tested on Windows 3.0 and 3.1.
- `GPUWIN.DLL`: text with complex clipping (opaque text, and transparent
  text on GPUs with `mono_trans`, are done), DirectDraw blits
  and flips on the GPU, vertical blank from the GPU instead of port 3DAh,
  the NT 3.x build in the test bench, scaled modes (`GW_SCALED_FLAG`) from
  the miniport, GPUWIN's own OpenGL ICD escapes (P3) and Direct3D (P4).
- NT installation files (OEMSETUP.INF for NT 3.x, INF for NT 4.0 and
  2000/XP/XP x64).
- `GPUWIN.SYS` on real NT installations; check the NT 3.1 SP0 kernel
  exports `MmGetPhysicalAddress`, `MmAllocateContiguousMemory`,
  `MmFreeContiguousMemory` and `DbgPrint` (listed in `tools/CHKIMP.PY`).
- Interrupts on NT 3.x/4.0 are off by default (registry `GpuwinIrq`).
- LKPI: Linux kernel API subset (PCI, MMIO, DMA, IRQ, locking, work
  queues, timers, memory, firmware loader, i2c/DDC, ACPI subset,
  dma-fence/dma-resv).
- fbdev core shim and DRM core build on LKPI.
- OS front-end skeletons for all seven driver models.
- INF/OEMSETUP files for every family, RDC test-signing.
- Own driver-interface headers where the toolchains lack them (WDDM
  `d3dkmddi`/`d3dukmdt`/`d3dumddi`, DirectDraw/D3D HAL details).
- QEMU test harness (scripts that boot the tester's own Windows images).
  ReactOS 0.4.16 (official release, checksums checked) is the free test
  system for the 2000/XP display driver path; the install scripts are
  next.
- Mach64 through all front-ends: modes, every refresh rate, GDI
  acceleration, hardware cursor, DirectDraw; GWPANEL basic pages.

### P2 - Display and 2D, Intel / AMD-ATI / NVIDIA in age order
- NVIDIA: the second head, flat panel and TV out, overlay; image from
  CPU, line and triangle objects; nForce IGP memory (host bridge); DDC for
  rivafb (riva-i2c); GeForce 8 and later through nouveau (DRM): G84 to
  GF116 done (display), GF119/Kepler and later to follow.
- Intel 810: 3D (render instructions), overlay, the 4 MB display cache of
  the i810-DC100, interrupts.
- Intel 830M to 965GM: pipe B, the LVDS panel and TV out of the mobile
  chips (model and glue), overlay, 3D, the ARGB cursor of the 9xx chips;
  G33 and later through i915 (DRM).
- Intel 740: the 2D engine and hardware cursor (i740fb uses neither; the
  glue could add them), overlay.
- Rage 128: Rage Mobility M3/M4 LVDS panel and backlight in the model,
  8x8 pattern brushes in the 2D engine, the overlay scaler, DDC.
- Radeon: flat panel (TMDS/LVDS, the RMX scaler) and TV out in the model,
  CRTC2, the ARGB cursor, 8x8 pattern brushes, overlay, 3D and the CP;
  24 bpp (radeonfb has none; the hardware has no 24 bpp scan-out either).
- TNT and later
  (nouveau), i810 (i810fb), Radeon R100 and later through DRM (radeon,
  amdgpu), G33 and
  later (i915, xe), GMA 500 (gma500).
- GWCORE's KMS path for DRM drivers (modes at every refresh rate, a scanout
  buffer the front-ends draw in, flushes for shadow-buffer drivers), then
  i915 (G33 and later), radeon (R500 and later), amdgpu and nouveau.
- QEMU register-level models per family (see `docs/ARCH.MD`, section 6).

### P3 - OpenGL
- Done: GWDRM (kernel path, NT control device, GWDRMU.DLL), GWLIBDRM
  (upstream libdrm and libdrm_amdgpu on Windows), GWCOMPAT, Mesa 26.3.2's
  WGL target with radeonsi, r300, r600, crocus, iris and nouveau
  (src/COMMON/MESA). On ReactOS radeonsi gives an OpenGL 4.6 context on the RX 460
  model.
- Next: drawing in the QEMU models (the GPUs' shader engines), presenting
  through the GPU instead of reading back, the ICD form (`GWGL.DLL` behind
  the system's opengl32.dll through the display driver's OpenGL escape) so
  applications need no local opengl32.dll, the 9x and Win3.x paths (VxD),
  amd64 builds, the NT 3.x and 2000/XP C runtime (msvcrt.dll of NT 3.x),
  Mesa Amber and Mesa 7.11 DRI1 drivers for families without current
  Mesa drivers, `opengl32.dll` for NT 3.1.

### P4 - Direct3D and Vulkan
- `GWKMT.DLL` (D3DKMT), UMDs for D3D9, D3D10/10.1, D3D11.x, D3D12; legacy
  DirectDraw/D3D HAL; Vulkan ICDs (ANV, hasvk, RADV, NVK); missing Win32
  APIs in the shared compatibility layer.

### P5 - Other vendors
- Cirrus, S3, Trident, Matrox, ARK, 3dfx, NeoMagic, IGS, 3Dlabs, Savage,
  C&T/Asiliant, Silicon Motion, SiS/XGI, Geode, Kyro, VIA, ASPEED, Matrox
  G200 server, USB displays.
- Virtual GPUs: done - QEMU/Bochs standard VGA (bochs-drm), QEMU's Cirrus
  GD5446 (cirrus-qemu) and QXL (qxl) in GWVIRT, with the system-memory frame
  buffer path of the NT front-end. QXL shows smaller modes in the corner of
  its 1024x768 primary surface (the surface follows GWKMS's one buffer).
  Next: virtio-gpu (virtio core), VMware SVGA II (vmwgfx), VirtualBox
  (vboxvideo), Hyper-V (hyperv_drm, needs VMBus).

### P6 - Tools and release
- `GWPANEL.EXE`: done - Information, Display, Color, 3D and APIs,
  Diagnostics, About, in the vendor's colours. Still to do: custom timings,
  multiple displays, rotation/scaling controls, TV out, per-program 3D
  settings, video, performance graphs, hotkeys, tray icon, the Windows 3.x
  build and the 9x escapes.
- `GWDIAG.EXE`,
  `GWVKINF.EXE`, `GWSETUP.EXE`, redistributable package, final
  real-hardware tests.

## Open questions for the maintainer
- Windows installation images for testing must be provided by the tester
  (NT 3.1 without service pack, 3.x, 95, 98, ME, NT 3.5/3.51/4.0, 2000, XP,
  XP x64, Vista, 7, 8, 8.1).
- `WIN8` is a new release folder next to `VISTA7` for Windows 8/8.1.

### Windows NT 4.0 SP1 (QEMU, real image)
- NT 4.0 has a display DLL of its own (`-DNT4`, `<name>4.dll` in the build):
  the one for Windows 2000 and later imports EngAlphaBlend, EngTransparentBlt
  and EngGradientFill, which NT 4.0's win32k does not export, and NT 4.0 then
  uses VGA (package P9). `tools/CHKIMP.PY` checks the imports in every build.
- GPUWIN.DLL carries RCDATA 1 (nine words: 17, 17, 2, 2, 1, 1, 0, 1, 1,
  as in NT 4.0's VGA.DLL and FRAMEBUF.DLL). NT 4.0's USER reads it from the
  display driver; without it the desktop was drawn but no window or dialog.
  Found by running FRAMEBUF.DLL's own code behind a GPUWIN-built driver
  (same failure) and comparing the images.
- Mach64 CT at 800x600x32 and the RX 460 (amdgpu): logon dialog; on the
  Mach64 also logon and the desktop.

### Windows XP and XP x64 (QEMU, real images)
- XP: standard VGA (bochs), i810 with its 2D engine, RX 460 (amdgpu).
- XP x64: RX 460. OpenGL 4.6 through radeonsi 6/6 checks, Vulkan 1.4 through
  radv 10/10; the programs end and Windows shuts down (up to P9 Windows
  stopped there: LKPI's four workers all waited for the GPU while the work
  that hands it its last jobs was queued).
- After a warm restart XP can stop in its own isapnp.sys in QEMU (ACPI off);
  a cold start works.
