#version 450
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
// mode 0: solid pc.color (exact pixel check); mode 1/2: interpolated vertex colours
layout(push_constant) uniform PC { vec4 color; float angle; float aspect; uint mode; uint pad; } pc;
layout(location = 0) in vec3 v_col;
layout(location = 0) out vec4 o;
void main()
{
   o = pc.mode == 0u ? pc.color : vec4(v_col, 1.0);
}
