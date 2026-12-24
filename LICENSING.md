# GPUWIN licensing

GPUWIN, by ages2001 (Retro-Driver-Consortium), joins code under several
licences. Nothing here takes a licence away from any file: each source keeps
the terms its header names, and this page says how they fit together.

## GPUWIN's own code: GPL-2.0-or-later

The code written for GPUWIN carries
`SPDX-License-Identifier: GPL-2.0-or-later`:

* the GPUWIN core, OS layers and front-ends
  (`src/COMMON/CORE`, `src/COMMON/GWOS`, `src/COMMON/NT`, `src/COMMON/W9X`, `src/COMMON/W16`, `src/DRV`)
* the user-mode parts (`src/COMMON/USER`, `src/COMMON/MESA`'s patches and glue, `src/COMMON/SETUP`)
* the tools (`tools/`) and the test programs (`test/win`, `test/w9x`,
  `test/bm`, `test/os`)

It may be used under the GNU General Public License version 2
(`LICENSE`, `LICENSES/GPL-2.0.txt`) or any later version, among them
version 3 (`LICENSES/GPL-3.0.txt`).

## Parts that keep their own terms

| Part | Licence |
|---|---|
| `src/COMMON/LKPI` (the Linux kernel programming interface, after Linux's own headers and behaviour) | GPL-2.0-only |
| `test/qemu`, `test/ntvp` (QEMU device models, some code after 86Box) | GPL-2.0-only, as their headers say |
| `src/COMMON/EXT/MSI4NT`, `src/COMMON/GWOS/NT/GWMSI.C` (rdc-lib-msi4nt) | MPL-2.0 |
| Linux kernel sources built into the drivers (fetched, not in this repository) | each file's SPDX line: GPL-2.0-only, GPL-2.0-or-later, MIT, ... (amdgpu, radeon, nouveau, i915 and most of DRM are MIT; the fbdev drivers are GPL-2.0-only) |
| Mesa (fetched) | MIT, with the licences of its parts |
| GPU firmware (`bin/FIRMWARE`) | the licences in `bin/FIRMWARE/LICENSES` (linux-firmware) |

## The built drivers

A binary takes the terms of everything linked into it:

* `GPUWIN.SYS` (NT), the Windows 9x and 3.x drivers and the bare-metal
  test images contain `src/COMMON/LKPI` and Linux code under GPL-2.0-only, so they
  are distributed under the **GNU GPL version 2**.
* A component that contains no GPL-2.0-only code (for example a Direct3D
  HAL DLL, GWPANEL or another user-mode program built only from GPUWIN's
  own code, MIT code and GPL-3.0 code) may include code under the
  **GNU GPL version 3**; such a component is then distributed under
  GPL-3.0-or-later, and its source files say so.

## Code from other projects

* MIT code (for example from open_nvx_windows) may be used in any part,
  with its copyright notice kept in the files that take it.
* GPL-3.0-or-later code (for example from velocity9x) may be used only in
  the components described above, never in a binary that links
  GPL-2.0-only code.

This page describes the project's licence choices; it is not legal advice.
