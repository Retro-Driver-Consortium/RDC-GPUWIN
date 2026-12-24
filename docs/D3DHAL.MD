# GPUWIN Direct3D on the in-box DirectX of Windows 9x, NT 4.0, 2000 and XP

Status: design, phase P4. Nothing here changes a Microsoft file.

## 1. Why a HAL

The DirectX runtimes of these systems (DirectX 1 to 9.0c) never load a
user-mode driver. `ddraw.dll`, `d3dim*.dll`, `d3d8.dll` and `d3d9.dll`
turn every API call into DDI requests that go to the display driver:

* Windows 9x: the 32-bit DirectDraw/Direct3D HAL DLL named by the display
  driver (`GPUWIN.DRV` hands its address to DirectDraw), called in the
  application's process.
* NT 4.0, 2000, XP, Server 2003: `NtGdiD3dDrawPrimitives2` and the other
  `NtGdiD3d*`/`NtGdiDd*` system calls, which `win32k.sys` hands to the
  display driver (`GPUWIN.DLL`) in kernel mode.

The command stream is D3D's DrawPrimitives2 (DP2): render states, texture
stage states, transforms, lights, viewport, shaders (DX8/9 tokens),
vertex and index streams, draws, clears, blits between surfaces.
`dxdiag` shows Direct3D acceleration once the HAL reports D3D caps and
passes its DP2 tests.

## 2. Shape

```
 application -> d3d9.dll / d3d8.dll / d3dim700.dll (Microsoft, unchanged)
                     |  DP2 buffers, surface create/lock/destroy
                     v
 GPUWIN.DLL (NT display driver)  |  GPUWIN 9x HAL DLL (in process)
   D3D callbacks: ContextCreate/Destroy, DrawPrimitives2, Clear2,
   ValidateTextureStageState, CreateSurfaceEx, GetDriverState,
   GetDriverInfo2 (D3DCAPS9, formats, DDI version 9)
                     |  the DP2 buffer and its vertex/index data are
                     |  copied into a ring shared with the helper
                     v
 GWD3DSVC.EXE (one per session, user mode, started by GWSETUP's service)
   DP2 decoder -> a Direct3D 9 device on gallium (Mesa 25.0's `nine`
   frontend, kept by GPUWIN after Mesa removed it) -> radeonsi, r600,
   r300, crocus, iris, nouveau (GWDRM, like the OpenGL driver)
                     |
                     v
 the GPU, rendering into the DirectDraw surfaces
```

On Windows 9x the HAL DLL is already in user mode: it links the decoder
and the gallium device directly and needs no helper process.

## 3. Surfaces

* The DirectDraw heap becomes one GWDRM buffer object in video memory,
  made by the kernel driver when the mode is set (today the heap is the
  frame buffer's free lines). Surface create gives out ranges of it, as
  now.
* The helper opens the same buffer object through GWDRM (a handle the
  driver passes in the ring) and makes gallium resources at the surfaces'
  offsets (`resource_from_handle` with an offset and a pitch). Render
  targets, depth buffers and textures in video memory are then the GPU's
  own; the CPU Lock path keeps working through the same mapping.
* System-memory textures and vertex buffers are copied into the ring (or
  into a staging buffer object) per DP2 call, as the runtime expects them
  to be consumed by the time the call returns.
* Flip and Blt stay in the DirectDraw HAL; they wait for the helper's
  fence of the surfaces involved first.

## 4. The ring

* Shared memory: a GWDRM buffer in system memory (GTT), mapped by the
  kernel driver (MDL) and by the helper. Requests: context create and
  destroy, surface bind (offset, pitch, format, size, type), DP2 (copied
  command buffer, vertex and index data), clear, present-done fences.
* The display driver waits for the reply on an event
  (`EngWaitForSingleObject` on 2000/XP, `KeWaitForSingleObject` through
  the miniport on NT 4.0) with a time-out; a missing helper makes
  `GetDriverInfo` report no Direct3D, so the runtime falls back to its
  software devices instead of hanging.
* Batching: DP2 requests that need no answer (no locks, no queries) are
  queued and the call returns at once; the next lock, flip, blit or query
  on a surface waits for that surface's fence.

## 5. Caps per GPU

The helper reports what the gallium screen offers, capped at the
DirectX 9.0c DDI: shader model 3.0 on R500/R600+, Intel Gen4+ and
NV40+ class hardware through their drivers; 2.0/2.0b on R300-R400 (`r300`);
fixed function only where gallium has no driver for the GPU.
`D3DCAPS9`, the format list (`D3DFORMAT_OP_*`) and the DX7 `D3DDEVICEDESC`
come from one table built from the screen's caps.

## 6. Order of work

1. GWD3DSVC skeleton: GWDRM open, gallium screen, a `nine` device on a
   null window, ring protocol, a test that clears a surface in the heap.
2. GPUWIN.DLL: D3D callbacks and GetDriverInfo2 on 2000/XP; DP2 copied to
   the ring; `dxdiag`'s Direct3D 7/8/9 tests.
3. DP2 decoder coverage: DX7 fixed function, DX8/9 shaders, all states.
4. NT 4.0: its DirectX 3 has the older D3DNTHAL interface (execute
   buffers); what it accepts is to be checked on the NT 4.0 SP1 image.
5. Windows 9x HAL DLL with the decoder linked in.
6. Direct3D 10-12 on these systems: Microsoft's later runtimes with
   GWKMT/GWUMD (ARCH.MD section 4), after the DX9 HAL.
