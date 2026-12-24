# GWDRM: the kernel path of GPUWIN's user-mode drivers

Mesa's OpenGL, Vulkan and Direct3D drivers reach the GPU the way they do on
Linux: through a DRM file (libdrm). GWDRM gives every Windows family that
file.

## Kernel side (src/COMMON/CORE/GWDRM.C, done)

* `gwcore_drm_open(adapter)`: a file on the adapter's render node, opened
  with the driver's own `file_operations` (`drm_open`, the driver's `open`:
  amdgpu makes the process's VM there). The render node never makes the
  process DRM master, so GWKMS keeps the display.
* `gwcore_drm_ioctl(file, cmd, arg)`: the driver's `unlocked_ioctl`, with
  cmd and argument exactly as libdrm passes them. Pointers inside the
  argument (command-stream chunks, buffer lists, info buffers) are the
  calling process's own; the front-end calls in that process's context.
* `gwcore_drm_map(file, offset, size)`: an mmap of the file. Linux maps
  lazily through the VMA's fault handler; GWDRM runs the driver's `mmap`
  and then the fault handler for every page at once. The driver inserts
  each page's frame (`vmf_insert_pfn` and relatives, which LKPI records),
  and the front-end maps those frames into the process: write-combined
  for frames in a PCI BAR (video memory), cached for system memory. The
  mapping keeps the object referenced until it is unmapped or the file
  is closed.
* `gwcore_drm_close(file)`: the driver's `release`, after every mapping.

Tested in the bare-metal bench (test/bm/BMDRM.C) with amdgpu on the gw-gcn
model, doing what Mesa's amdgpu winsys does: device info, buffers in
system and video memory with their mappings, GPU virtual addresses in the
process's own VM, a context, a command submission (SDMA write through the
VM) and the fence wait; the GPU's write is checked through the mapping.
radeon, i915 and nouveau open their render nodes the same way.

## Front-ends

* NT 3.1 to XP x64 (done, src/COMMON/GWOS/NT/GWDRMNT.C, tested in the NT bench):
  GPUWIN.SYS adds a control device (`\\.\GPUWIN0` per
  adapter) next to the video miniport. Each handle is a DRM file; IRP_MJ
  DEVICE_CONTROL carries ioctls (the caller's context, so its pointers
  are valid); closing the handle, including at process exit, closes the
  file. Mappings go into the process with MDLs (system pages) or a view of
  the physical range (video memory). On NT 3.x, GDI runs in CSRSS, which
  is why the path does not go through the display driver.
* Windows 95, 98, ME: GPUWIN.386 answers DeviceIoControl
  (`\\.\GPUWIN.VXD`), one DRM file a handle; mappings in the shared arena.
* Windows 3.x (Win32s): the VxD's API entry point.
* Vista to 8.1: the WDDM user-mode driver's escapes (later phase).

## User side

`GWDRMU.DLL` (done, src/COMMON/USER/GWDRMU; tested on ReactOS with GWDRMTST.EXE):
open, ioctl, mmap, munmap and close over the control device. Next: libdrm's `drmIoctl`, `drmMap`/`mmap`, `drmOpen*` and the
device enumeration over the front-end's device, so Mesa's winsys code
(amdgpu, radeon, i915/crocus/iris, nouveau) builds for Windows unchanged.
