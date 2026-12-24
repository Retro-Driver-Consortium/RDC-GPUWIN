# AMD: the generations added after Polaris and Cedar

Work notes of branch `amd`, to be merged into STATUS.MD. Three results are
kept apart: *compiled*, *submitted* (the GPU's rings took the commands and
the fence came back) and *drew* (a picture was checked).

## Display and 2D: radeon

`radeonkms` now takes RS600 to Hainan (`GWRADEONKMS.C`); Sea Islands and
later belong to `amdgpu`, Linux 7.3's own choice (`GWAMDGPU.C`).

New models in `test/qemu/gw_avivo.c`, one per display engine and command
processor generation, with AtomBIOS images from `MKATOM.PY`/`MKVGA.PY`:

| Model | Chip | Generation | Bare-metal bench |
|---|---|---|---|
| hd3200 | RS780 9610 | R600 IGP, DCE 3 | 67/67, 11 screens |
| hd4250 | RS880 9715 | R600 IGP, DCE 3.2 | 67/67, 11 screens |
| hd6310 | Palm 9802 | Fusion (Ontario), DCE 4.1 | 67/67, 11 screens |
| hd6550d | Sumo 9640 | Fusion (Llano), DCE 4.1 | 67/67, 11 screens |
| hd6370d | Sumo2 9644 | Fusion (Llano), DCE 4.1 | 67/67, 11 screens |
| hd6450 | Caicos 6779 | Northern Islands, DCE 5 | 67/67, 11 screens |
| hd6570 | Turks 6759 | Northern Islands, DCE 5 | 67/67, 11 screens |
| hd6870 | Barts 6738 | Northern Islands, DCE 5 | 67/67, 11 screens |
| hd6970 | Cayman 6718 | Northern Islands (VLIW4), DCE 5 | 67/67, 11 screens |
| hd7660d | Trinity 9901 | Northern Islands APU, DCE 6.1 | 67/67, 11 screens |
| hd7750 | Cape Verde 683F | Southern Islands, DCE 6 | 67/67, 11 screens |
| hd7870 | Pitcairn 6818 | Southern Islands, DCE 6 | 67/67, 11 screens |
| hd7970 | Tahiti 6798 | Southern Islands, DCE 6 | 67/67, 11 screens |
| r7-240 | Oland 6613 | Southern Islands, DCE 6.4 | 67/67, 11 screens |

The older models (x1300, hd2400, hd3450, hd4350, hd5450) were run again
after the change: 67/67 each. The bench's two skips are the same on all.

Every device id of these families is in the INF files (704 AMD devices
instead of 490); a device both Linux drivers know goes to the one whose
list in `MKINF.PY` has its family.

### Two monitors

`gw-avivo,heads=2` has a second CRT: DAC B, DDC line 2, an EDID of its own
(1024x768) and CRTC 2 on a second QEMU console (`screendump <file> <id> 1`).
The test BIOS lists both connectors always; without `heads=2` nothing is
plugged into the second. The bench's "monitors" part (side by side, below
each other, second alone, the same on both) with the hardware pointer on
each monitor: x1300, hd4350, hd5450 and hd7870, 80/80 checks and 18/18
screens each. The other models have not been run with two monitors.

### Windows XP (QEMU, a copy-on-write layer over the real image)

HD 7870 (Pitcairn, radeon): GWSETUP installs the driver, after the restart
the desktop is up at 800x600, later at 1280x800, with 2D through the
driver. The model had to report the display buffer split as done
(PIPEn_DMIF_BUFFER_CONTROL bit 4): Windows waited seconds at every mode.
Between the installation and the restart the screen stays dark, as the GPU
has left its VGA mode. The other new models have not been run on Windows.

## Hardware 3D

The programs' calls go through Mesa's own drivers for the chip and GPUWIN's
DRM device (`\\.\GPUWIN0`) to the GPU's rings; nothing is drawn by the
processor. New libraries, in `bin/GL` when `tools/MKBIN.PY` gets `GW_HW3D`:

- `GWHW3D.DLL` (32 and 64 bit): OpenGL and Direct3D 9 (nine) for radeonsi,
  r600, r300, iris, crocus and nouveau, `MESA/BUILD.PY` kind `gl-all`.
- `GWRADV.DLL` (32 and 64 bit): Vulkan for GCN 1 and later, kind `vk-amd`.
  Direct3D 10, 11 (DXVK) and 12 (vkd3d) come through it.
- GWGL32.DLL, D3D9.DLL and VULKAN-1.DLL take them first and fall back to the
  processor's renderer when they find no chip they know. GWSETUP installs
  them on Windows NT (GWRADV.DLL with the AMD package). Installing through
  GWSETUP has not been tried yet; the pictures below came from the same files
  put in place by hand.

### RX 460 (Polaris 11, model gw-gcn) in Windows XP, QEMU

`test/win/GWGLDRW.C` compares 20 known pixels (clear, triangles, colours,
texture, depth, blend, scissor, index buffer, GLSL). GW3D's pages were looked
at: the scene with ring and cube is right on each.

| Interface | Driver | Submitted | Drew |
|---|---|---|---|
| OpenGL 4.6, Windows' own OPENGL32.DLL with GPUWIN's client driver | radeonsi | yes | 20/20 pixels; pages OpenGL 1 and GLSL |
| Direct3D 9, shader model 3 | nine on radeonsi | yes | yes |
| Vulkan 1.4 | radv | yes | yes |
| Direct3D 10, shader model 4 | DXVK on radv | yes | yes |
| Direct3D 11, feature level 12.0 | DXVK on radv | yes | yes |
| Direct3D 12, feature level 12.0 | vkd3d on radv | yes | yes |
| OpenGL 4 page (tessellation, geometry shaders) | radeonsi | yes | no: the model has no tessellation or geometry stages |

1 to 4 pictures a second: the model calculates every shader on one processor.
That says nothing about the speed of a real card.

The model (`gw_gcn_gfx.inc`, `gw_gcn_tex.inc`, `gw_gcn_sh.inc`) has vertex and
pixel waves, the rasterizer, depth, stencil, blending, HTILE and DCC clears,
mip levels by the address library's rules, BC1 to BC5, cube maps, comparison
and gather, all arithmetic of GCN 3 but the exotic. Missing: tessellation,
geometry shaders, stream-out, several samples a pixel, BC6 and BC7.

### Errors of GPUWIN found by it (all fixed)

- A thread that waited for a fence kept every other thread out of the driver
  (one request at a time on a synchronous handle, and the core's lock held
  while waiting): the submission it waited for never came. Direct3D 12 stopped
  after its first picture. Waits now sleep with the lock released.
- radv: a submission of waits alone used Linux's sync files: device lost.
- radv: VK_KHR_present_wait had no function on Windows: a call of address 0.
- radv did not report VK_KHR_win32_surface.
- The error number and the list of mappings of GWDRMU were not safe for
  several threads.

### HD 7870 (Pitcairn, model gw-avivo) in Windows XP

radeonsi on the radeon driver: compiled, submitted, drew.

- OpenGL 4.5: GWGLDRW 20 of 20 known pixels.
- GW3D: GLSL (4.9 pictures a second) and Direct3D 9 (2.6): right pictures.
- Vulkan, Direct3D 10 to 12: not on this driver. radv needs amdgpu, whose
  Southern Islands support is in the binary but not used here.

### R600 family (model gw-avivo, gw_avivo_r600.inc) in Windows XP

The model runs the family's VLIW shaders, fetches and textures itself and
gives its state to the shared rasterizer. r600g on the radeon driver:

| Card | Submitted | Drew |
|---|---|---|
| HD 6450 (Caicos, Northern Islands) | yes | GWGLDRW 20 of 20 pixels (OpenGL 4.6); GW3D GLSL (9.7 pictures a second), Direct3D 9 (8.8) |

Not in the model: geometry and tessellation shaders, stream-out, compute,
image stores, doubles, more than one sample per pixel.

Not covered:
- Hainan (HD 8500M and relatives) has no display engine of its own; the
  driver and the ids are there, no model.
- The models' BIOS has no PowerPlay table for discrete cards, so the driver
  logs "dpm initialization failed" and runs at boot clocks. The APUs have one.
- Southern Islands and Trinity: "failed VCE (-22) init" on the models (no
  VCE clock table in the test BIOS).
- `MKVGA.PY --all` has to be run once after merging (new ROMs).
