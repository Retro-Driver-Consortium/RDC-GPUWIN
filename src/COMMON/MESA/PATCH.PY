#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/MESA/PATCH.PY - GPUWIN's changes to a copy of Mesa's source tree, so
# Mesa's DRM drivers (radeonsi, r600, r300, crocus, iris, i915, nouveau) build for
# Windows on GWLIBDRM (libdrm over GWDRM, docs/GWDRM.MD).
#
# Mesa treats Windows as a system without DRM; with GPUWIN it has DRM files
# that behave as Linux's. The changes:
#   - meson.build: Windows counts as a system with KMS/DRM;
#   - the Windows branches that stand in for missing DRM headers or types
#     (#ifdef _WIN32) are skipped when GPUWIN_DRM is defined.
# GPUWIN_DRM and GWLIBDRM's gwposix.h come in through the meson cross file
# (src/COMMON/MESA/BUILD.PY).
#
# Usage: python3 src/COMMON/MESA/PATCH.PY <mesa-tree>   (idempotent)
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# only for builds whose cross file says gpuwin_drm = true: the software-only
# build (softpipe, llvmpipe, lavapipe) is Mesa's plain Windows build
KMS = ("system_has_kms_drm = ['openbsd'",
       "system_has_kms_drm = meson.get_external_property('gpuwin_drm', false) or ['openbsd'")

# files whose _WIN32 branches replace DRM: they take the Linux branch with GPUWIN_DRM
DRM_WIN32 = [
    "src/amd/common/ac_linux_drm.h",
    "src/amd/common/ac_gpu_info.c",
    "src/amd/common/ac_surface.c",
    "src/amd/common/ac_drm_fourcc.h",
    "src/util/os_drm.h",
    "src/gallium/include/frontend/winsys_handle.h",
    "src/gallium/auxiliary/driver_trace/tr_dump_state.c",
    # radv: the amdgpu winsys and the DRM device paths
    "src/amd/vulkan/radv_physical_device.c",
    "src/amd/vulkan/radv_physical_device.h",
    "src/amd/vulkan/radv_device.c",
    "src/amd/vulkan/tools/radv_rmv.c",
    "src/amd/vulkan/tools/radv_debug_hang.c",
]

# single edits: (file, old, new)
EDITS = [
    # the generated code reads this pointer as 64 bits on x86 too: past the end of the heap block
    ("src/gallium/auxiliary/gallivm/lp_bld_jit_types.h", "   bool sampled;\n   bool storage;\n\n   void *matrix;\n};",
     "   bool sampled;\n   bool storage;\n\n   void *matrix;\n   uint32_t gw_matrix_high;\n};"),
    # OpenGL ES 1 to 3.2 contexts (WGL_EXT_create_context_es2_profile, libEGL.dll of
    # ../GLES) without the option, which adds DLLs of its own
    ("src/mesa/main/context.c", "      if (!HAVE_OPENGL_ES_2)", "      if (0)"),
    ("src/mesa/main/context.c", "      if (!HAVE_OPENGL_ES_1)", "      if (0 && 1)"),
    ("src/mesa/main/version.c", "#if HAVE_OPENGL_ES_1", "#if 1 /* ES 1 */"),
    ("src/mesa/main/version.c", "#if HAVE_OPENGL_ES_2", "#if 1 /* ES 2 */"),
    ("src/mesa/main/context.h", "#if HAVE_OPENGL_ES_1", "#if 1 /* ES 1 */"),
    ("src/mesa/main/menums.h", "#if HAVE_OPENGL_ES_2", "#if 1 /* ES 2 */"),
    # LLVM before 18 does not know this feature and says so for every shader
    ("src/gallium/auxiliary/gallivm/lp_bld_misc.cpp", '   /* turn off APX for now */\n   MAttrs.push_back("-ppx");\n',
     '#if LLVM_VERSION_MAJOR >= 18\n   /* turn off APX for now */\n   MAttrs.push_back("-ppx");\n#endif\n'),
    # addrlib takes _tzcnt_u32 (BMI) on every x64 Windows build: MinGW's GCC
    # (which defines _M_X64) keeps __builtin_ctz, which runs on any processor
    ("src/amd/addrlib/src/core/addrcommon.h",
     "#if ((defined(_WIN64) && defined(_M_X64)) || (defined(_WIN32) && defined(_M_IX64))) && !defined(_M_ARM64EC)\n    out = ::_tzcnt_u32(mask);",
     "#if ((defined(_WIN64) && defined(_M_X64)) || (defined(_WIN32) && defined(_M_IX64))) && !defined(_M_ARM64EC) && !defined(__GNUC__)\n    out = ::_tzcnt_u32(mask);"),
    # mmap and munmap come from GWLIBDRM's <sys/mman.h>
    ("src/util/os_mman.h", "#if DETECT_OS_POSIX\n#  include <sys/mman.h>",
     "#if DETECT_OS_POSIX || defined(GPUWIN_DRM)\n#  include <sys/mman.h>"),
    # i915 (915G to G33 and Pineview) calculates vertices on the processor: Mesa
    # asks for LLVM there, for speed; its interpreter does without
    ("meson.build", "  .enable_if(with_gallium_i915, error_message : 'i915 Gallium driver requires LLVM for vertex shaders') \\\n",
     "  .enable_if(false, error_message : 'i915 runs vertex shaders in the interpreter (GPUWIN)') \\\n"),
    ("meson.build", "  if with_gallium_i915 and not draw_with_llvm\n    error('i915 requires LLVM draw support for vertex shaders.')",
     "  if with_gallium_i915 and not draw_with_llvm\n    message('i915 without LLVM: vertex shaders run in the interpreter')"),
    # the user-queue log thread (GWLIBDRM's <pthread.h>)
    ("src/gallium/winsys/amdgpu/drm/amdgpu_winsys.h", '#include "ac_linux_drm.h"\n',
     '#include "ac_linux_drm.h"\n#ifdef GPUWIN_DRM\n#include <pthread.h>\n#endif\n'),
    # with GPUWIN_DRM a winsys handle holds a DRM handle or descriptor, as on
    # Linux; the Win32 interop paths carry their HANDLE in it
    ("src/mesa/state_tracker/st_interop.c", "out->win32_handle = whandle.handle;",
     "out->win32_handle = (HANDLE)(uintptr_t)whandle.handle;"),
    ("src/mesa/main/externalobjects.c", "#ifdef _WIN32\n      .handle = handle,",
     "#if defined(_WIN32) && defined(GPUWIN_DRM)\n      .handle = (unsigned)(uintptr_t)handle,\n"
     "#elif defined(_WIN32)\n      .handle = handle,"),
    # the AMD code's libdrm_amdgpu calls (left out on Windows)
    ("src/amd/common/meson.build", "if not with_platform_windows\n  amd_common_files += files(\n    'ac_linux_drm.c',",
     "if not with_platform_windows or system_has_kms_drm\n  amd_common_files += files(\n    'ac_linux_drm.c',"),
    # os_file.c sends open, close and dup to the C runtime on Windows; with
    # GPUWIN_DRM they go to GWLIBDRM's, which hand DRM descriptors to GWDRMU
    # (os_dupfd_cloexec on a DRM file: the radeon and amdgpu winsyses)
    ("src/util/os_file.c", "#if DETECT_OS_WINDOWS\n#include <direct.h>\n#include <io.h>\n#define open _open\n",
     "#if DETECT_OS_WINDOWS\n#include <direct.h>\n#include <io.h>\n#endif\n"
     "#if DETECT_OS_WINDOWS && !defined(GPUWIN_DRM)\n#define open _open\n"),
    ("src/util/os_file.c", "#define mkdir(dir, mode) _mkdir(dir)\n#else\n#include <unistd.h>",
     "#define mkdir(dir, mode) _mkdir(dir)\n#elif DETECT_OS_WINDOWS\n#define fdopen _fdopen\n#define read _read\n"
     "#else\n#include <unistd.h>"),
    # the Intel buffer managers fstat the DRM file (st_rdev): GWFSTAT.H
    ("src/gallium/drivers/crocus/crocus_bufmgr.c", '#include "crocus_bufmgr.h"\n',
     '#include "crocus_bufmgr.h"\n#include "util/gw_fstat.h"\n'),
    ("src/gallium/drivers/iris/iris_bufmgr.c", '#include "xe/iris_bufmgr.h"\n',
     '#include "xe/iris_bufmgr.h"\n#include "util/gw_fstat.h"\n'),
    # radv stats the DRM nodes (GWFSTAT.H)
    ("src/amd/vulkan/radv_physical_device.c", '#include "git_sha1.h"\n',
     '#include "git_sha1.h"\n#include "util/gw_fstat.h"\n'),
    ("src/amd/vulkan/radv_physical_device.c", "       stat(drm_device->nodes[DRM_NODE_PRIMARY], &primary_stat)",
     "       gw_stat_node(drm_device->nodes[DRM_NODE_PRIMARY], &primary_stat)"),
    ("src/amd/vulkan/radv_physical_device.c", "       stat(drm_device->nodes[DRM_NODE_RENDER], &render_stat)",
     "       gw_stat_node(drm_device->nodes[DRM_NODE_RENDER], &render_stat)"),
    # radv in a window: the surface extension of Windows
    ("src/amd/vulkan/radv_instance.c", "#ifdef VK_USE_PLATFORM_WAYLAND_KHR\n   .KHR_wayland_surface = true,\n",
     "#ifdef VK_USE_PLATFORM_WIN32_KHR\n   .KHR_win32_surface = true,\n#endif\n"
     "#ifdef VK_USE_PLATFORM_WAYLAND_KHR\n   .KHR_wayland_surface = true,\n"),
    # a submission of waits alone: Linux merges sync files, which are descriptors of the
    # process. Here the fences become the points of a timeline of its own, whose last
    # point stands for all of them
    ("src/amd/vulkan/winsys/amdgpu/radv_amdgpu_cs.c",
     "   if (sem_info->wait.syncobj_count || sem_info->wait.timeline_syncobj_count) {\n      int fd;\n",
     "#ifdef GPUWIN_DRM\n"
     "   if (sem_info->wait.syncobj_count || sem_info->wait.timeline_syncobj_count) {\n"
     "      const unsigned waits = sem_info->wait.syncobj_count + sem_info->wait.timeline_syncobj_count;\n"
     "      uint32_t all;\n\n"
     "      if (ac_drm_cs_create_syncobj2(ctx->ws->dev, 0, &all))\n"
     "         return VK_ERROR_OUT_OF_HOST_MEMORY;\n"
     "      ret = ac_drm_cs_syncobj_transfer(ctx->ws->dev, all, 1, queue_syncobj, 0, 0);\n"
     "      for (unsigned i = 0; i < waits && !ret; ++i)\n"
     "         ret = ac_drm_cs_syncobj_transfer(ctx->ws->dev, all, i + 2, sem_info->wait.syncobj[i],\n"
     "                                          i < sem_info->wait.syncobj_count ? 0 :\n"
     "                                          sem_info->wait.points[i - sem_info->wait.syncobj_count], 0);\n"
     "      if (!ret)\n"
     "         ret = ac_drm_cs_syncobj_transfer(ctx->ws->dev, queue_syncobj, 0, all, waits + 1, 0);\n"
     "      ac_drm_cs_destroy_syncobj(ctx->ws->dev, all);\n"
     "      if (ret)\n"
     "         return VK_ERROR_DEVICE_LOST;\n\n"
     "      ctx->queue_syncobj_wait[hw_ip][queue_idx] = true;\n"
     "   }\n"
     "#else\n"
     "   if (sem_info->wait.syncobj_count || sem_info->wait.timeline_syncobj_count) {\n      int fd;\n"),
    ("src/amd/vulkan/winsys/amdgpu/radv_amdgpu_cs.c",
     "      ctx->queue_syncobj_wait[hw_ip][queue_idx] = true;\n   }\n\n   for (unsigned i = 0; i < sem_info->signal.syncobj_count; ++i) {\n",
     "      ctx->queue_syncobj_wait[hw_ip][queue_idx] = true;\n   }\n#endif\n\n   for (unsigned i = 0; i < sem_info->signal.syncobj_count; ++i) {\n"),
    # Win32 WSI: DXGI and DirectComposition (Windows 8) only for drivers that
    # present through a D3D12 queue (Dozen); radv on GPUWIN blits through GDI
    ("src/vulkan/wsi/wsi_common_win32.cpp", "   wsi->wsi = wsi_device;\n\n   if (!wsi_device->sw) {\n      wsi->dxgi.factory",
     "   wsi->wsi = wsi_device;\n\n   if (!wsi_device->sw && wsi_device->win32.get_d3d12_command_queue) {\n      wsi->dxgi.factory"),
    # VK_KHR_present_wait and present_wait2 (radv has them, vkd3d and DXVK use them):
    # no function for the Win32 swapchain, a call of address 0
    ("src/vulkan/wsi/wsi_common_win32.cpp",
     "static VkResult\nwsi_win32_surface_create_swapchain_dxgi(",
     "static VkResult\nwsi_win32_wait_for_present(struct wsi_swapchain *chain, uint64_t present_id, uint64_t timeout)\n{\n"
     "   return wsi_swapchain_wait_for_present_semaphore(chain, present_id, timeout);\n}\n\n"
     "static VkResult\nwsi_win32_surface_create_swapchain_dxgi("),
    ("src/vulkan/wsi/wsi_common_win32.cpp", "   chain->base.queue_present = wsi_win32_queue_present;\n",
     "   chain->base.queue_present = wsi_win32_queue_present;\n"
     "   chain->base.wait_for_present = wsi_win32_wait_for_present;\n"
     "   chain->base.wait_for_present2 = wsi_win32_wait_for_present;\n"),
    # Vulkan WSI: Windows presents through the Win32 WSI; the DRM WSI's
    # functions that wsi_common.c refers to come from GWWSI.C
    ("src/vulkan/wsi/meson.build", "if dep_libdrm.found()\n  files_vulkan_wsi += files('wsi_common_drm.c')",
     "if dep_libdrm.found() and not with_platform_windows\n  files_vulkan_wsi += files('wsi_common_drm.c')"),
    ("src/vulkan/wsi/meson.build", "if system_has_kms_drm and not with_platform_android\n",
     "if system_has_kms_drm and not with_platform_android and not with_platform_windows\n"),
    ("src/vulkan/wsi/meson.build", "  files_vulkan_wsi += files('wsi_common_win32.cpp')\n",
     "  files_vulkan_wsi += files('wsi_common_win32.cpp')\n  if system_has_kms_drm\n    files_vulkan_wsi += files('gwwsi.c')\n  endif\n"),
    # the WGL target's screen and its way to a window serve Direct3D 9 as well (NINE/gw_nine.c)
    ("src/gallium/targets/wgl/wgl.c", "static const struct stw_winsys stw_winsys = {\n",
     "struct pipe_screen *gw_wgl_screen(HDC hDC);\n"
     "void gw_wgl_present(struct pipe_screen *screen, struct pipe_context *ctx, struct pipe_resource *res, HDC hDC);\n\n"
     "struct pipe_screen *\ngw_wgl_screen(HDC hDC)\n{\n   return wgl_screen_create(hDC);\n}\n\n"
     "void\ngw_wgl_present(struct pipe_screen *screen, struct pipe_context *ctx, struct pipe_resource *res, HDC hDC)\n{\n"
     "   wgl_present(screen, ctx, res, hDC);\n}\n\nstatic const struct stw_winsys stw_winsys = {\n"),
    # pictures that GDI shows, in step with the monitor (GWPACE.C): OpenGL's
    # swap interval, Vulkan's FIFO; the other present modes do not wait
    ("src/util/meson.build", "  'os_time.c',\n", "  'os_time.c',\n  'gw_pace.c',\n"),
    # NT 3.x and 95 know only the 40-byte header; the masks follow it either way
    ("src/gallium/winsys/sw/gdi/gdi_sw_winsys.c", "gdt->bmi.bV5Size = sizeof(BITMAPV5HEADER);",
     "gdt->bmi.bV5Size = sizeof(BITMAPINFOHEADER);"),
    ("src/vulkan/wsi/wsi_common_win32.cpp", "info.bmiHeader.biSize = sizeof(BITMAPINFO);",
     "info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);"),
    # NT 3.1 has no DIB sections: the picture stays in memory and SetDIBitsToDevice shows it
    ("src/vulkan/wsi/wsi_common_win32.cpp", "   assert(bmp && image->sw.ppvBits);\n",
     "   if (!bmp) {\n      image->sw.bmp_row_pitch = create_info->imageExtent.width * 4;\n"
     "      image->sw.ppvBits = malloc((size_t)image->sw.bmp_row_pitch * create_info->imageExtent.height);\n"
     "      return image->sw.ppvBits ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;\n   }\n"),
    ("src/vulkan/wsi/wsi_common_win32.cpp", "   if(image->sw.bmp)\n      DeleteObject(image->sw.bmp);\n",
     "   if(image->sw.bmp)\n      DeleteObject(image->sw.bmp);\n   else\n      free(image->sw.ppvBits);\n"),
    # AVX only where the registers of every thread are kept (GWSIMD.H)
    ("src/util/meson.build", "  'gw_pace.c',\n", "  'gw_pace.c',\n  'gw_simd.c',\n"),
    ("src/util/u_cpu_detect.c", "((xgetbv() & 6) == 6);    // XMM & YMM", "((xgetbv() & 6) == 6) &&  // XMM & YMM\n"
     "                                    gw_simd_avx();"),
    ("src/util/u_cpu_detect.c", '#include "u_cpu_detect.h"\n', '#include "u_cpu_detect.h"\nint gw_simd_avx(void);\n'),
    ("src/gallium/frontends/wgl/stw_framebuffer.h", '#include "util/u_debug.h"\n',
     '#include "util/u_debug.h"\n#include "util/gw_pace.h"\n'),
    ("src/gallium/frontends/wgl/stw_framebuffer.h", "   int64_t prev_swap_time;\n",
     "   int64_t prev_swap_time;\n   struct gw_pace pace;\n"),
    ("src/gallium/frontends/wgl/stw_framebuffer.c", "      wait_swap_interval(fb, interval);\n",
     "      gw_pace(&fb->pace, hdc, interval);\n"),
    ("src/gallium/frontends/wgl/stw_framebuffer.c", "static void\nwait_swap_interval(",
     "UNUSED static void\nwait_swap_interval("),
    ("src/vulkan/wsi/wsi_common_win32.cpp", '#include "wsi_common_private.h"\n',
     '#include "wsi_common_private.h"\n#include "util/gw_pace.h"\n'),
    ("src/vulkan/wsi/wsi_common_win32.cpp", "   HDC chain_dc;\n   struct wsi_win32_image     images[0];",
     "   HDC chain_dc;\n   struct gw_pace             pace;\n   struct wsi_win32_image     images[0];"),
    ("src/vulkan/wsi/wsi_common_win32.cpp", "static const VkPresentModeKHR present_modes_gdi[] = {\n   VK_PRESENT_MODE_FIFO_KHR,\n};",
     "static const VkPresentModeKHR present_modes_gdi[] = {\n   VK_PRESENT_MODE_FIFO_KHR,\n   VK_PRESENT_MODE_IMMEDIATE_KHR,\n"
     "   VK_PRESENT_MODE_MAILBOX_KHR,\n};"),
    ("src/vulkan/wsi/wsi_common_win32.cpp", "   if (!StretchBlt(chain->chain_dc, 0, 0,",
     "   if (chain->base.present_mode == VK_PRESENT_MODE_FIFO_KHR)\n      gw_pace(&chain->pace, chain->chain_dc, 1);\n"
     "   if (!image->sw.bmp) {\n      BITMAPINFO info = { 0 };\n      info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);\n"
     "      info.bmiHeader.biWidth = chain->extent.width;\n      info.bmiHeader.biHeight = -(int)chain->extent.height;\n"
     "      info.bmiHeader.biPlanes = 1;\n      info.bmiHeader.biBitCount = 32;\n"
     "      info.bmiHeader.biCompression = BI_RGB;\n"
     "      SetDIBitsToDevice(chain->chain_dc, 0, 0, chain->extent.width, chain->extent.height, 0, 0, 0,\n"
     "                        chain->extent.height, image->sw.ppvBits, &info, DIB_RGB_COLORS);\n"
     "   } else if (!StretchBlt(chain->chain_dc, 0, 0,"),
    # pictures go to the window as B8G8R8A8 whatever the format says: no other one is offered
    ("src/vulkan/wsi/wsi_common_win32.cpp", "   { VK_FORMAT_B8G8R8A8_UNORM },\n   { VK_FORMAT_R8G8B8A8_UNORM },\n",
     "   { VK_FORMAT_B8G8R8A8_UNORM },        /* what a window takes */\n"),
    # radv: the amdgpu winsys on Windows with GPUWIN_DRM
    ("src/amd/vulkan/meson.build", "if not with_platform_windows\n  libradv_files += files(\n    'winsys/amdgpu/radv_amdgpu_bo.c',",
     "if not with_platform_windows or system_has_kms_drm\n  libradv_files += files(\n    'winsys/amdgpu/radv_amdgpu_bo.c',"),
    # virgl's DRM winsys (virtio-gpu) on Windows with GPUWIN_DRM
    ("src/gallium/meson.build", "  if not with_platform_windows\n    subdir('winsys/virgl/drm')\n    subdir('winsys/virgl/vtest')\n  endif\n",
     "  if not with_platform_windows or system_has_kms_drm\n    subdir('winsys/virgl/drm')\n  endif\n"
     "  if not with_platform_windows\n    subdir('winsys/virgl/vtest')\n  endif\n"),
    ("src/gallium/drivers/virgl/meson.build", "if not with_platform_windows\n  virgl_deps += libvirgldrm\n  virgl_deps += libvirglvtest\nendif\n",
     "if not with_platform_windows or system_has_kms_drm\n  virgl_deps += libvirgldrm\nendif\n"
     "if not with_platform_windows\n  virgl_deps += libvirglvtest\nendif\n"),
    # the WGL target: GPUWIN's DRM adapters first (GWWGL.C), the software
    # and D3D12 screens after them
    ("src/gallium/targets/wgl/meson.build", "  ['wgl.c'],\n  vs_module_defs : wgl_def,",
     "  system_has_kms_drm ? ['wgl.c', 'gwwgl.c'] : ['wgl.c'],\n  vs_module_defs : wgl_def,"),
    ("src/gallium/targets/wgl/meson.build", "    driver_d3d12, driver_zink, winsys_d3d12_wgl\n",
     "    driver_d3d12, driver_zink, winsys_d3d12_wgl, driver_radeonsi, driver_r300, driver_r600,\n"
     "    driver_nouveau, driver_iris, driver_crocus, driver_i915, driver_virgl, driver_svga, dep_libdrm\n"),
    ("src/gallium/targets/wgl/wgl.c", "static struct pipe_screen *\nwgl_screen_create(HDC hDC)\n{\n"
     "   struct sw_winsys *winsys;\n   UNUSED bool sw_only = debug_get_bool_option(\"LIBGL_ALWAYS_SOFTWARE\", false);\n",
     "#ifdef GPUWIN_DRM\nstatic bool use_gpuwin = false;\n#endif\n\nstatic struct pipe_screen *\nwgl_screen_create(HDC hDC)\n{\n"
     "   struct sw_winsys *winsys;\n   UNUSED bool sw_only = debug_get_bool_option(\"LIBGL_ALWAYS_SOFTWARE\", false);\n"
     "#ifdef GPUWIN_DRM\n   const char *gw_drv = debug_get_option_gallium_driver();\n\n"
     "   /* GPUWIN: the GPU through its DRM driver */\n"
     "   if (!sw_only && (!gw_drv[0] || !strcmp(gw_drv, \"gpuwin\"))) {\n"
     "      struct pipe_screen *gw = gwwgl_screen_create();\n\n"
     "      if (gw) {\n         use_gpuwin = true;\n         created_driver_name = \"gpuwin\";\n"
     "         return gw;\n      }\n   }\n#endif\n"),
    ("src/gallium/targets/wgl/wgl.c", "#if defined(HAVE_SWRAST)\n   struct sw_winsys *winsys = NULL;",
     "#ifdef GPUWIN_DRM\n   if (use_gpuwin) {\n      gwwgl_present(screen, ctx, res, hDC);\n      return;\n   }\n#endif\n\n"
     "#if defined(HAVE_SWRAST)\n   struct sw_winsys *winsys = NULL;"),
    ("src/gallium/targets/wgl/wgl.c", "#ifdef GALLIUM_SOFTPIPE\n#include \"softpipe/sp_texture.h\"",
     "#ifdef GPUWIN_DRM\n#include \"gwwgl.h\"\n#endif\n\n#ifdef GALLIUM_SOFTPIPE\n#include \"softpipe/sp_texture.h\""),
]

SUBS = [
    (re.compile(r"^#\s*ifdef\s+_WIN32\b", re.M), "#if defined(_WIN32) && !defined(GPUWIN_DRM)"),
    (re.compile(r"^#\s*ifndef\s+_WIN32\b", re.M), "#if !defined(_WIN32) || defined(GPUWIN_DRM)"),
    (re.compile(r"^#\s*if\s+!defined\(_WIN32\)\s*$", re.M), "#if !defined(_WIN32) || defined(GPUWIN_DRM)"),
]


# a tree an older version of this script changed: what is written otherwise now
UPGRADES = [
    ("src/gallium/targets/wgl/meson.build", "driver_iris, driver_crocus, dep_libdrm\n",
     "driver_iris, driver_crocus, driver_i915, dep_libdrm\n"),
]


def patch(tree):
    shutil.copy(os.path.join(HERE, "GWFSTAT.H"), os.path.join(tree, "src", "util", "gw_fstat.h"))
    for ext in ("c", "h"):
        shutil.copy(os.path.join(HERE, "GWPACE." + ext.upper()), os.path.join(tree, "src", "util", "gw_pace." + ext))
        shutil.copy(os.path.join(HERE, "GWSIMD." + ext.upper()), os.path.join(tree, "src", "util", "gw_simd." + ext))
    shutil.copy(os.path.join(HERE, "GWWSI.C"), os.path.join(tree, "src", "vulkan", "wsi", "gwwsi.c"))
    for src, dst in (("GWWGL.C", "gwwgl.c"), ("GWWGL.H", "gwwgl.h"), ("GWWGL.H", "GWWGL.H")):
        shutil.copy(os.path.join(HERE, src), os.path.join(tree, "src", "gallium", "targets", "wgl", dst))
    p = os.path.join(tree, "meson.build")
    s = open(p).read()
    if KMS[1] not in s:
        if KMS[0] not in s:
            sys.exit("meson.build: system_has_kms_drm not found")
        s = s.replace(KMS[0], KMS[1], 1)
        open(p, "w").write(s)
    for f in DRM_WIN32:
        p = os.path.join(tree, f)
        s = open(p).read()
        n = s
        for rx, new in SUBS:
            n = rx.sub(new, n)
        if n != s:
            open(p, "w").write(n)
        print("patched", f)
    for f, old, new in UPGRADES:
        p = os.path.join(tree, f)
        s = open(p).read()
        if old in s:
            open(p, "w").write(s.replace(old, new, 1))
    for f, old, new in EDITS:
        p = os.path.join(tree, f)
        s = open(p).read()
        if new in s:
            continue
        if old not in s:
            sys.exit("%s: text to change not found" % f)
        open(p, "w").write(s.replace(old, new, 1))
        print("patched", f)


if __name__ == "__main__":
    patch(sys.argv[1])
