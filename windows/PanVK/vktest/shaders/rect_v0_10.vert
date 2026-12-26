#version 450
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
// vktest_panvk_v0_10: axis-aligned rectangle (6 vertices, no vertex buffer) at depth pc.z
layout(push_constant) uniform PC { vec4 color; vec4 rect; float z; } pc;   // rect = x0, y0, x1, y1 (NDC)
const vec2 C[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 0), vec2(1, 1), vec2(0, 1));
void main()
{
   gl_Position = vec4(mix(pc.rect.xy, pc.rect.zw, C[gl_VertexIndex]), pc.z, 1.0);
}
