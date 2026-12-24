// GW3D.HLSL - the scene of the 3D test for Direct3D 10, 11 and 12: one vertex
// and one pixel shader. MKDXBC.C compiles it into GW3DDXBC.H (shader models
// 4.0 for Direct3D 10 and 11, 5.0 for 12).
// By ages2001, part of GPUWIN and WINVBE. SPDX-License-Identifier: GPL-2.0-or-later
cbuffer P : register(b0) { float4x4 mvp; float4x4 mv; float4 ring; };
Texture2D tex : register(t0);
SamplerState smp : register(s0);
struct I { float3 pos : POSITION; float3 norm : NORMAL; float2 uv : TEXCOORD0; };
struct O { float4 pos : SV_Position; float3 n : NORMAL; float3 p : POSITION; float2 uv : TEXCOORD0; };
O vs(I i) {
    O o;
    o.pos = mul(mvp, float4(i.pos, 1.0));
    o.p = mul(mv, float4(i.pos, 1.0)).xyz;
    o.n = mul((float3x3)mv, i.norm);
    o.uv = i.uv;
    return o;
}
float4 ps(O i) : SV_Target {
    float3 N = normalize(i.n), L = float3(0.324443, 0.486664, 0.811107), V = normalize(-i.p);
    float3 c = tex.Sample(smp, i.uv).rgb;
    float s = frac(i.uv.x + i.uv.y * 2.0);
    float a = saturate((s - 0.46) * 25.0), b = saturate((s - 0.96) * 25.0);
    c = lerp(c, lerp(float3(1.0, 0.62, 0.10), float3(0.86, 0.12, 0.10), a - b), ring.x);
    float d = max(dot(N, L), 0.0), h = pow(max(dot(N, normalize(L + V)), 0.0), 48.0);
    return float4(c * (0.16 + 0.84 * d) + 0.6 * h, 1.0);
}
