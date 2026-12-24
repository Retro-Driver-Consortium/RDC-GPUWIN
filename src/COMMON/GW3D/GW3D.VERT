#version 450
// GW3D's Vulkan scene, vertex shader. SPDX-License-Identifier: GPL-2.0-or-later
layout(push_constant) uniform P { mat4 pr; vec4 m0, m1, m2, m3; } u;   // m3.w: 1 for the ring
layout(location = 0) in vec3 apos;
layout(location = 1) in vec3 anorm;
layout(location = 2) in vec2 auv;
layout(location = 0) out vec3 n;
layout(location = 1) out vec3 p;
layout(location = 2) out vec2 uv;
layout(location = 3) flat out float ring;
void main() {
    mat4 mv = mat4(u.m0, u.m1, u.m2, vec4(u.m3.xyz, 1.0));
    vec4 e = mv * vec4(apos, 1.0);
    p = e.xyz;
    n = mat3(mv) * anorm;
    uv = auv;
    ring = u.m3.w;
    gl_Position = u.pr * e;
}
