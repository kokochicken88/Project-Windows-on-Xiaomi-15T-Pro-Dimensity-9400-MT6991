#version 450
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
layout(push_constant) uniform PC { vec4 color; vec4 rect; float z; } pc;
layout(location = 0) out vec4 o;
void main() { o = pc.color; }
