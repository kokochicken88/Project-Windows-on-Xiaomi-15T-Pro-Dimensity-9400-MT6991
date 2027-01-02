#version 450
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
// samples the 8x8 checker texture across the 256x256 target (32x32 pixels per texel, NEAREST)
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) out vec4 o;
void main() { o = texture(tex, gl_FragCoord.xy / 256.0); }
