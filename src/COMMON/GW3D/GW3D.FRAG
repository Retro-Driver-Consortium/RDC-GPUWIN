#version 450
// GW3D's Vulkan scene, fragment shader. SPDX-License-Identifier: GPL-2.0-or-later
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec3 n;
layout(location = 1) in vec3 p;
layout(location = 2) in vec2 uv;
layout(location = 3) flat in float ring;
layout(location = 0) out vec4 frag;
void main() {
    vec3 N = normalize(n), L = vec3(0.324443, 0.486664, 0.811107), V = normalize(-p);
    vec3 c = texture(tex, uv).rgb;
    if (ring > 0.5) {
        float s = fract(uv.x + uv.y * 2.0);
        c = mix(vec3(1.0, 0.62, 0.10), vec3(0.86, 0.12, 0.10), smoothstep(0.46, 0.50, s) - smoothstep(0.96, 1.0, s));
    }
    float d = max(dot(N, L), 0.0), s = pow(max(dot(N, normalize(L + V)), 0.0), 48.0);
    frag = vec4(c * (0.16 + 0.84 * d) + vec3(0.6) * s, 1.0);
}
