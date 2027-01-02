#version 450
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
// vktest_panvk_v0_7 triangle: no vertex buffer, positions from gl_VertexIndex
layout(push_constant) uniform PC { vec4 color; float angle; float aspect; uint mode; uint pad; } pc;
layout(location = 0) out vec3 v_col;
const vec2 P[3] = vec2[3](vec2(0.0, -0.8), vec2(0.8, 0.8), vec2(-0.8, 0.8));   // offscreen check
const vec3 C[3] = vec3[3](vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0));
void main()
{
   vec2 p = P[gl_VertexIndex];
   if (pc.mode == 2u) {
      // window: equilateral triangle around the centre, rotated by angle, aspect-corrected
      float a = pc.angle + 2.0943951 * float(gl_VertexIndex) - 1.5707963;
      p = 0.8 * vec2(cos(a) / pc.aspect, sin(a));
   }
   gl_Position = vec4(p, 0.0, 1.0);
   v_col = C[gl_VertexIndex];
}
