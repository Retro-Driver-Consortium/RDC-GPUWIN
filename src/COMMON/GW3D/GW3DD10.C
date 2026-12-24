/*
 * GW3DD10.C - the Direct3D 10 scene of the 3D test (GW3DDX.H).
 * By ages2001, part of GPUWIN and WINVBE. SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d10.h>
#include "GW3D.H"
#include "GW3DDXBC.H"

static const GUID IID_IDXGIDevice_ = { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };
static const GUID IID_TEX2D = { 0x9b7e4c04, 0x342c, 0x4106, { 0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0 } };
#define DXV 10
#define I2(n) ID3D10##n
#include "GW3DDX.H"

const SCENE s_d3d10 = { dx_start, dx_frame, dx_stop };
