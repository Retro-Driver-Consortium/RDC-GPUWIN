# Work notes: newer NVIDIA and Intel GPUs (branch nvint)

To be merged into STATUS.MD later. "Bench" is the bare-metal kernel of
test/bm in QEMU: 67 checks (now 69) and 11 compared screens. "GR" is the same bench
with a test build (GW_NOUVEAU_2D_GR) whose 2D goes through PGRAPH (class
902D), which needs the signed firmware (ACR, SEC2, FECS) on GM20x and later.
The firmware does not run in the model: what it does for the driver is done
by the model instead. No shader runs in the model either.

## NVIDIA (nouveau, model gw-nv50)

| Generation | Models | Bench, copy engine | Bench, GR | Real Windows |
|---|---|---|---|---|
| Fermi (2D new) | gf100, gf119 | - (2D engine 902D) 67/67 | the same run | not run |
| Kepler | gk104, gk110, gk208 | 67/67 | gk104 67/67 | not run |
| Maxwell GM107 | gm107 | 67/67 | 67/67 | not run |
| Maxwell GM20x | gm200, gm204, gm206 | 67/67 | gm200, gm206 67/67 | not run |
| Pascal | gp100, gp102, gp104, gp106, gp107, gp108 | 67/67 | gp100, gp104, gp108 67/67 | XP: gp104, see below |
| Volta | gv100 | 67/67 | 67/67 | not run |
| Turing | tu102, tu104, tu106, tu116, tu117 | 67/67 | 67/67 | not run |
| Ampere | ga102, ga103, ga104, ga106, ga107 | 68/68 | 68/68 | not run |

- After branch gl was merged (one more check, 68): g84, gf119, gm204, gm206,
  gp104 and tu102 were run again, 68/68; the other models of the table were
  not.
- Ampere: the timer's alarm interrupt has no vector in nouveau's tree and is
  not in the model.
- Turing and Ampere run without GSP firmware (gsp-*.bin is not in the package).
- Device ids: GM200 to GA107 are in the INF, 9x and 16-bit lists. GM108 is
  not (no display outputs, no model).
- Firmware: tools/MKFW.PY packs nvidia, i915 and xe files, with
  linux-firmware's WHENCE links as further names of the same data.

## Intel (i915, model gw-i830)

| GPU | Model | Bench | Frame buffer | Commands go through | Real Windows |
|---|---|---|---|---|---|
| Rocket Lake | rkl | 69/69 | system memory, the aperture | execlists | not run |
| Alder Lake S | adls | 69/69 | the same | execlists; GuC (SLPC) and HuC loaded | not run |
| Raptor Lake S | rpls | 69/69 | the same | the same | not run |
| Alder Lake P, Raptor Lake P | adlp, rplp | 69/69 | the same | the GuC (its command buffers) | not run |
| Alder Lake N | adln | 69/69 | the same | the GuC | not run |
| DG1 | dg1 | 69/69 | the card's memory, BAR 2 | the GuC | not run |
| Arc A380, A770 | a380, a770 | 69/69 | the card's memory, BAR 2 | the GuC | not run |
| Jasper Lake | jsl | 69/69 | system memory, the aperture | execlists | not run |

- 11 of 11 screens in each. The 2D (fills and copies) went through the blitter.
- The GuC's and HuC's firmware does not run in the model: the model reads the
  files, checks the header and does what the driver asks of the GuC.
- Arc: the HuC is not loaded (Linux loads it through the GSC, an interface of
  the mei driver, which GPUWIN does not have). No video decoding is lost by
  that alone; HuC only serves some encoder modes.
- Without GPUWIN.FW the GPUs whose commands go through the GuC draw with the
  processor.
- Not checked for Gen2 to Gen11 here: the models of the main branch.

### Real Windows

Windows XP SP0 on an overlay of the test disk, driver set nouveau alone,
GWSETUP /S /U /N:

- RTX 3080 (ga102): installed by GWSETUP; after a cold start the desktop at
  1280x800, 32 bpp, 72 Hz; the panel names the driver (nouveau).
- RTX 2080 Ti (tu102): installed by GWSETUP's log; its desktop was not seen.
- GTX 1080 (gp104): installed by GWSETUP, desktop at 800x600 16 bpp and at
  1280x800, the panel names the card. Interrupt: polled while the model had
  no MSI (XP's video port gives no line for the card); with MSI in the model
  "The GPU's interrupt arrives as MSI".
- After GWSETUP the screen is black until Windows is restarted.
- A warm restart of XP hangs in ISAPNP.SYS. XP takes its delay factor
  (KPCR + 4Ch) from the time stamp counter, which QEMU's processor does not
  reset: 93044h after a cold start, 4E8D7Dh and 864CD0h after warm ones. Not
  tried with another card. Cold starts were used.

## Not done yet

- Ada and Blackwell (they need the GSP firmware).
- Intel: Meteor Lake, Lunar Lake, Battlemage, Panther Lake (xe); Pineview, Bay
  Trail, Cherry Trail, Apollo and Gemini Lake, Comet Lake have no model.
- Real Windows disks for the other generations; the VxD and NT benches.
- INTx on Windows 98 with the 8600 GT, the highest
  refresh rates (HDMI 2.0, DisplayPort).
- The video memory size reported by rivafb, nvidiafb, i810fb and intelfb.
- Mesa's GPU drivers.
