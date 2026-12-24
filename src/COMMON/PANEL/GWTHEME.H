/*
 * GWTHEME.H - the colours of GPUWIN's programs, one set for each maker of
 * GPUs (plain colours and the maker's name on GPUWIN's own chip glyph: no
 * logos). Include it after GWUI.H.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWTHEME_H
#define GPUWIN_GWTHEME_H

#ifndef GW_PANEL_VENDOR
#define GW_PANEL_VENDOR 0               /* the package: 0 GPUWIN, 1 AMD, 2 Intel, 3 NVIDIA, 4 virtual, 7 the other makers */
#endif

/* letters; main, dark, bright, light, pale, stripe; 16-colour screens */
static const UITHEME themes[8] = {
    { "GPU",    RGB(0, 104, 112), RGB(0, 36, 42),  RGB(0, 160, 164),   RGB(214, 240, 242), RGB(242, 251, 251),
                RGB(250, 188, 48),  RGB(0, 128, 128) },
    { "AMD",    RGB(158, 14, 28), RGB(54, 4, 10),  RGB(226, 48, 58),   RGB(252, 226, 226), RGB(254, 246, 246),
                RGB(255, 180, 64),  RGB(128, 0, 0) },
    { "Intel",  RGB(0, 84, 166),  RGB(0, 28, 64),  RGB(0, 146, 226),   RGB(218, 236, 250), RGB(243, 249, 254),
                RGB(110, 220, 255), RGB(0, 0, 255) },
    { "NVIDIA", RGB(70, 118, 0),  RGB(20, 36, 4),  RGB(118, 180, 14),  RGB(232, 245, 212), RGB(248, 252, 240),
                RGB(206, 240, 96),  RGB(0, 128, 0) },
    { "VM",     RGB(66, 76, 106), RGB(22, 26, 42), RGB(116, 132, 176), RGB(228, 232, 243), RGB(246, 247, 251),
                RGB(90, 214, 204),  RGB(0, 128, 128) },
    { "ATI",    RGB(158, 14, 28), RGB(54, 4, 10),  RGB(226, 48, 58),   RGB(252, 226, 226), RGB(254, 246, 246),
                RGB(255, 180, 64),  RGB(128, 0, 0) },
    { "VBE",    RGB(16, 44, 132), RGB(6, 17, 64),  RGB(56, 104, 226),  RGB(222, 230, 250), RGB(243, 246, 254),  /* WINVBE */
                RGB(250, 188, 48),  RGB(0, 0, 128) },
    { "GPU",    RGB(104, 48, 132), RGB(36, 12, 50), RGB(166, 92, 204),  RGB(240, 226, 247), RGB(250, 245, 253), /* the other makers */
                RGB(255, 176, 92),  RGB(128, 0, 128) }
};
static const char *const theme_package[8] = { "GPUWIN", "GPUWIN for AMD and ATI", "GPUWIN for Intel", "GPUWIN for NVIDIA",
                                              "GPUWIN for virtual machines", "GPUWIN for AMD and ATI", "WINVBE 3D graphics", "GPUWIN for classic cards" };

/* the set of an adapter; amd: its driver is amdgpu (cards sold as AMD) */
static int theme_of(unsigned vendor, int amd)
{
    if (GW_PANEL_VENDOR == 7 && vendor == 0x1013) return 7;     /* a real Cirrus Logic */
    switch (vendor) {
    case 0x1002: return amd ? 1 : 5;
    case 0x8086: return 2;
    case 0x10DE: case 0x12D2: return 3;
    case 0x1234: case 0x4321: case 0x1013: case 0x1B36: case 0x15AD: case 0x80EE: case 0x1AF4: case 0x1414: return 4;
    case 0x5333: case 0x102B: case 0x121A: case 0x1023: case 0x102C: case 0x1039: case 0x18CA: case 0x1106: case 0x10C8:
    case 0x3D3D: case 0x104A: case 0x126F: case 0x1A03: case 0xEDD8: return 7;
    }
    return GW_PANEL_VENDOR;
}

#endif
