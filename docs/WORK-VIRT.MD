# Work notes: virtual GPUs and the other vendors (branch virt)

Every result below is from the bench (test/bm: the Linux driver, GPUWIN's core,
QEMU, pictures compared at up to 14 points a mode) unless it says Windows. No
real hardware. "Compiled", "submitted" (work went to the model's queue) and
"drew a picture" are kept apart. 3D means commands of the card's own 3D unit.

## Virtual GPUs

| Adapter | Driver | Bench | 3D |
|---|---|---|---|
| VMware SVGA (15AD:0710) | our own, src/VIRTUAL/DRV/SVGA1 | picture: host 8, 15, 16, 24, 32 bits, 8-bit emulation, id 0 without a FIFO; text and back | the adapter has none |
| VMware SVGA II (0405) | vmwgfx | picture: QEMU's vmware-svga and gwx-vmsvga model 2 (screen objects, 2 screens); text and back | not started |
| VMware SVGA III (0406) | vmwgfx | picture: gwx-vmsvga model 3 (command buffers, MSI, 2 screens). No way back to text: the adapter has no VGA | not started |
| VirtualBox | vboxvideo | picture, text and back (gwx-vbox) | none in vboxvideo |
| QXL | qxl | picture, every depth, text and back | the adapter has none |
| virtio-gpu | virtio | picture, two monitors, text and back | not started (virgl) |
| Bochs, QEMU standard VGA | bochs | picture, text and back | the adapter has none |
| Cirrus GD5446 of QEMU and Xen | cirrus-qemu | picture, text and back | the adapter has none |

## Other vendors

The models are 86Box's adapters behind QEMU's PCI (test/qemu/gwx_86box.c and
box86/, GPL-2.0-or-later like 86Box; its sources are fetched, not in this
repository; corrections of a model are listed in box86/BUILD.PY and box86/GWXB.C
straps()).

| Cards | Driver | Bench | Chip draws | Pointer |
|---|---|---|---|---|
| S3 Trio32, Trio64, Trio64V+, Trio64V2/DX | s3fb | picture in 8, 15, 16, 32 bits; text and back | fills, copies (glue) | chip's (glue) |
| S3 ViRGE, VX, DX, GX, GX2, Trio3D/2X | s3fb | the same; the VX has 24 instead of 32 bits | fills, copies (S3D's 2D part) | chip's |
| Matrox Millennium, Millennium II, Mystique, Mystique 220, G100 | matroxfb | picture in 8, 15, 16, 24, 32 bits; text and back | fills, copies, text | RAMDAC's (glue) |
| 3dfx Banshee, Voodoo3 | tdfxfb | picture in 8, 16, 24, 32 bits; text and back | fills, copies, text | chip's |
| Trident TGUI 9440, 9660, 9680 | tridentfb | picture in 8 and 16 bits, 32 on the 96xx (driver's RAMDAC limits: no 1024x768-32 at 85 Hz); text and back | fills, copies | chip's (glue) |

Compiled only, no model yet: cirrusfb, asiliantfb, chipsfb, neofb, savagefb,
sisfb, viafb, vt8623fb, arkfb, kyrofb, pm2fb, pm3fb, sm712fb, mgag200, ast.
