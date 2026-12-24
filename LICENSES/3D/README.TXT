The 3D files come from these projects, changed so that they run on Windows 95 and
NT 3.1 and later. The changes and the scripts that build them are in the sources of
this project (src/COMMON in GPUWIN, SRC/3D in WINVBE).

  File                                     From                          License
  ---------------------------------------  ----------------------------  -----------------
  GWSW3D.DLL (WVBGLM.DLL)                  Mesa 26.3.2, LLVM 15          MESA.TXT, LLVM.TXT
  GWGL21.DLL, GWGL21S.DLL                  Mesa 7.8.2                    MESA.TXT
  GLU32.DLL                                SGI's GLU in Mesa 7.8.2       SGI.TXT
  DDRAW.DLL, D3D8.DLL, GWINED3D.DLL,       Wine 10.0                     LGPL21.TXT
  GWD3D9W.DLL, D3D10.DLL, D3D10_1.DLL,
  D3DCMP47.DLL
  DXGI.DLL, D3D10COR.DLL, D3D11.DLL        DXVK 3.2.1                    DXVK.TXT
  D3D12.DLL, D3D12COR.DLL                  vkd3d-proton 3                LGPL21.TXT
  OPENAL32.DLL                             OpenAL Soft 1.19.1            LGPL2.TXT
  OPENCL.DLL                               PoCL 7.1, LLVM/Clang/LLD 18   POCL.TXT, LLVM.TXT
  WINSIMD.*, WINSINFO.EXE                  WINSIMD 1.3 by ages2001       GPL-2.0
  GWGL32.DLL, OPENGL32.DLL, VULKAN-1.DLL,  this project                  GPL-2.0-or-later
  D3D9.DLL, GWINIT.DLL, GL31SYS.EXE,
  LIBEGL.DLL, LIBGLES1.DLL, LIBGLES2.DLL,
  GW3D.EXE (WVB3D.EXE)

The DLLs under the LGPL are separate files: they can be replaced with your own builds.
