# GWPANEL - GPUWIN Control Panel

`GWPANEL.EXE` is the single graphical tool of GPUWIN. It shows everything
about the GPU and controls every setting the driver exposes, on every
supported Windows version (3.x to 8.1).

The feature set covers what the vendor control panels of the 2000s and 2010s
offered (classic NVIDIA display properties and NVIDIA Control Panel, ATI
display tabs and Catalyst Control Center, Intel GMA / HD Graphics control
panels, S3 display tabs and utilities). The look, artwork and icons are
GPUWIN's own: no vendor logos, trademarks or copied screens are used. Vendors
are identified by name in text, next to GPUWIN's own vendor glyphs.

## 1. Window layout

```
+--------------------------------------------------------------------+
| [GPUWIN glyph] GPUWIN Control Panel        [Basic|Advanced] [?]     |
| Adapter: [vendor glyph] RDC-GPUWIN <family> (<vendor name>)   [v]  |
+------------------+-------------------------------------------------+
| Information      |  [Tab 1] [Tab 2] [Tab 3]                         |
| Display          |                                                  |
|   Resolution     |   page content                                   |
|   Multiple disp. |                                                  |
|   Rotation       |                                                  |
|   Scaling        |                                                  |
|   Monitor        |                                                  |
|   TV output      |                                                  |
| Color            |                                                  |
| 3D               |                                                  |
| Video            |                                                  |
| Performance      |                                                  |
| Diagnostics      |                                                  |
| Options          |   [Restore defaults]        [OK] [Cancel] [Apply]|
+------------------+-------------------------------------------------+
```

* Left: navigation tree. Right: the page, split into tabs where a page has
  more than one group of settings.
* Header band: adapter selector (one entry per GPUWIN adapter), Basic /
  Advanced view switch, help.
* Basic view shows a reduced tree (Information, Resolution, Multiple
  displays, Color, 3D with a single quality slider). Advanced view shows
  everything.
* Pages that do not apply to the selected GPU or OS are hidden, not greyed
  out (for example TV output on cards without a TV encoder, Vulkan on
  families without a Vulkan driver).
* Tray icon (Windows 95 / NT 4.0 and later) with a quick menu: resolution
  and refresh rate, display configuration, 3D quality preset, open panel.
  On Windows 3.x and NT 3.x the panel can stay minimised as an icon with
  the same menu.

## 2. Pages

### Information
* Adapter: name, vendor, family (from `GPUIDS.CSV`), PCI vendor/device/
  subsystem/revision, bus type and link (PCI, AGP rate, PCIe generation and
  width, current and maximum), VRAM size and type, BAR layout, VBIOS
  version, firmware files loaded.
* Driver: version of every GPUWIN component (kernel driver, display driver,
  UMDs, ICDs, tools), build date, Linux and Mesa versions they were built
  from.
* APIs: highest DirectDraw/Direct3D feature level, D3D9 caps, OpenGL version
  and renderer string, Vulkan version.
* Displays: every connector, what is attached, EDID summary.
* "Save report" writes the whole page as a text file.

### Display
* Resolution tab: resolution, colour depth, refresh rate. The refresh list
  shows every rate the mode supports, up to the maximum of the monitor and
  the link (EDID, DisplayID and CEA data, DSC where Linux uses it).
  "Show all rates" adds rates beyond the EDID preferred set that the link
  can still carry. Mode test with 15-second revert.
* Custom timings tab: create modes from CVT, CVT reduced blanking, GTF or
  manual timings; test, save, delete.
* Multiple displays tab: single, clone and extended desktop (as far as the
  OS allows), arrangement by dragging, primary display, per-display
  resolution and refresh.
* Rotation tab: 0, 90, 180, 270 degrees where the hardware or the driver
  supports it.
* Scaling tab: GPU or display scaling, aspect-ratio modes (full, keep
  aspect, centred), overscan and underscan, picture position and size for
  analogue outputs.
* Monitor tab: EDID viewer (raw and decoded), power-saving (DPMS)
  behaviour, digital output options: colour format (RGB, YCbCr 4:4:4/4:2:2/
  4:2:0), output range (full or limited), bit depth, dithering.
* TV output tab (cards with a TV encoder): standard (NTSC, PAL, SECAM
  variants), connector (composite, S-Video, component), overscan,
  position, flicker filter.

### Color
* Desktop tab: brightness, contrast, gamma, per channel (all, red, green,
  blue) with live curve preview; saturation and hue where the display
  engine has a colour matrix.
* Full-screen 3D tab: separate set used while a full-screen 3D program runs.
* Profiles tab: save, load, delete colour profiles; load an ICC profile's
  gamma ramp.

### 3D
* Standard tab: one slider from "Performance" to "Quality" with a live 3D
  preview, plus "Let the application decide".
* Global settings tab and Program settings tab, each a two-column list of
  settings with drop-down values. The program tab has a program list (add
  by browsing, remove, restore defaults). Settings, shown only where the
  GPU family and API support them:
  * Antialiasing: mode (application-controlled, override, enhance), sample
    count, transparency antialiasing (multisample or supersample),
    gamma-correct antialiasing, OpenGL line antialiasing gamma.
  * Post-process antialiasing (done in the GPUWIN UMD/ICD).
  * Anisotropic filtering: application-controlled, off, 2x, 4x, 8x, 16x.
  * Texture filtering quality, trilinear optimisation, mipmap detail level
    (LOD bias), negative LOD bias clamp.
  * Vertical sync: application-controlled, always on, always off, adaptive.
  * Triple buffering (OpenGL and Direct3D), buffer flipping mode.
  * Maximum pre-rendered frames, frame rate limiter, background
    application frame rate limit (20-200).
  * Shader cache size, threaded driver optimisation.
  * Tessellation override (families with hardware tessellation).
  * Preferred GPU on systems with two GPUs.
  * Power mode: adaptive or maximum performance.
* API-specific tab: Direct3D compatibility options (alternate pixel centre,
  texture format support, legacy fog and depth behaviour) and OpenGL
  options (extension string limit for old games, texture compression,
  sync to vblank default).
* Settings are stored per program (by executable name) and read by
  `GWUMD*.DLL` and `GWGL.DLL` when the program starts.

### Video
* Overlay and video colour: brightness, contrast, saturation, hue, gamma.
* Quality: deinterlacing mode, noise reduction, edge enhancement and
  sharpness, colour range for video, full-screen video on a chosen display.

### Performance
* Live graphs: GPU load, memory use, clocks, temperatures, fan speed and
  power, where the Linux driver exposes the sensor.
* Clock and fan control where the Linux driver supports it, with "Test" and
  automatic revert on failure.

### Diagnostics
* DirectDraw and Direct3D tests (all supported versions), OpenGL test with
  version, renderer and extension list, Vulkan device information.
* Test patterns: colour bars, gradients, gamma and black-level patterns,
  refresh-rate test (moving bar with measured frame rate), pixel-response
  pattern.
* Video memory test.

### Options
* Hotkeys: change resolution, refresh rate, rotation, display configuration
  and colour profile with key combinations (editable list).
* Schemes: save the whole display, colour and 3D state under a name and
  apply it later, or apply it automatically when a program starts.
* Tray icon on/off, start with Windows, language (English).
* About: GPUWIN version, licence (GPL-2.0), third-party licences.

## 3. Visual design

* GPUWIN's own theme: a dark header band with the GPUWIN glyph, light page
  area, accent colour taken from the selected adapter's vendor (a generic
  colour, not a logo). All icons are drawn for GPUWIN.
* Vendor glyphs: one original chip-shaped glyph per vendor with a short text
  label (for example "Intel", "AMD", "ATI", "NVIDIA", "S3", "Matrox",
  "3dfx", "Cirrus", "Trident", "SiS", "VIA", "Virtual"). The text is the
  vendor's plain name, used only to identify the hardware.
* Icons are provided as 16-colour (Windows 3.x, NT 3.x), 256-colour and
  32-bit (Windows XP and later) variants in 16x16, 32x32 and 48x48.
* Classic Windows controls on every system: the tree and tab controls are
  implemented inside GWPANEL so Windows 3.x and NT 3.1/3.5 (which have no
  comctl32 tree or tab control) look and behave the same as later systems.

## 4. Builds

| Build | Toolchain | Runs on |
|---|---|---|
| `WIN3X\GWPANEL.EXE` | Open Watcom, 16-bit | Windows 3.0, 3.1, WfW 3.11 |
| `GWPANEL.EXE` (x86) | MinGW-w64 GCC, Win32, no imports beyond NT 3.1 / Windows 95; newer APIs loaded at run time | Windows 95/98/ME, NT 3.1-4.0, 2000, XP, Vista-8.1 x86 |
| `GWPANEL.EXE` (x64) | MinGW-w64 GCC | XP x64, Vista-8.1 x64 |

The panel talks to the driver through the GPUWIN escape interface
(`ExtEscape` on 32-bit systems, `Control`/`Escape` on Windows 3.x).
Settings live in the registry on 9x and NT, and in `GPUWIN.INI` on 3.x.
