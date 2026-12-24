/*
 * GW3DD11.C - the Direct3D 11 scene of the 3D test (GW3DDX.H).
 * By ages2001, part of GPUWIN and WINVBE. SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include "GW3D.H"
#include "GW3DDXBC.H"

static const GUID IID_IDXGIDevice_ = { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };
static const GUID IID_TEX2D = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };
#define DXV 11
#define I2(n) ID3D11##n
#include "GW3DDX.H"

const SCENE s_d3d11 = { dx_start, dx_frame, dx_stop };
