/*
 * GWPANEL.H - resource identifiers of the GPUWIN Control Panel (Win32 and
 * 16-bit). SPDX-License-Identifier: GPL-2.0-or-later
 */
#define IDI_APP       1
#define IDD_MAIN      100
#define IDD_KEEP      101
#define IDD_SWITCH    102

/* page Display */
#define IDC_MODES     200
#define IDC_DEPTH     201
#define IDC_REFRESH   202
#define IDC_ALLRATES  203
#define IDC_NATIVE    204
#define IDC_DSMALL    205               /* Windows 3.x: font size */
#define IDC_DLARGE    206
#define IDC_CURRENT   207
#define IDC_STATUS    208
/* page Color */
#define IDC_FCHAN     220
#define IDC_FGAMMA    221
#define IDC_FBRIGHT   222
#define IDC_FCONTR    223
#define IDC_FGAMMAV   224
#define IDC_FBRIGHTV  225
#define IDC_FCONTRV   226
#define IDC_FPREVIEW  227
#define IDC_FRAMPS    228
#define IDC_FDEFAULT  229
#define IDC_FNOTE     230
/* page Screen */
#define IDC_SROT      240
#define IDC_SSCALE    241
#define IDC_SSHADOW   242
#define IDC_SPREVIEW  243
#define IDC_SNOTE     244
/* page Driver */
#define IDC_DACCEL    250
#define IDC_DCURSOR   251
#define IDC_DIRQ      252
#define IDC_DPOLL     253
#define IDC_DDEBUG    254
#define IDC_DGPU      255               /* Windows 3.x: the GPU driver, or the video BIOS */
#define IDC_DNOTE     256
/* page Mouse */
#define IDC_MSPEED    260
#define IDC_MDBL      261
#define IDC_MSWAP     262
#define IDC_MNOTE     263
#define IDC_MPANEL    264
#define IDC_MTEST     265
/* page 3D graphics */
#define IDC_GGL       270
#define IDC_GTEXT     271
#define IDC_GQUERY    272
#define IDC_GDXDIAG   273
#define IDC_GTEST     274
/* page Information */
#define IDC_REPORT    280
/* page Tests */
#define IDC_TBARS     290
#define IDC_TGRAD     291
#define IDC_TSHARP    292
#define IDC_TMOVE     293
#define IDC_TMOUSE    294
/* labels: 300 Display, 320 Color, 330 Screen, 340 Driver, 350 Mouse, 360 3D */
#define IDC_NLAYOUT   380
#define IDC_NPICTURE  383
#define IDC_NTEXT     381
#define IDC_NNOTE     382
#define IDL_MONITORS  310
#define IDL_DISPLAY   300
#define IDL_COLOR     320
#define IDL_SCREEN    330
#define IDL_DRIVER    340
#define IDL_MOUSE     350
#define IDL_3D        360
#define IDC_APPLY     390
/* the page list: 400 + page (GWUI.H) */

/* the question after a new mode */
#define IDC_KTEXT     500
