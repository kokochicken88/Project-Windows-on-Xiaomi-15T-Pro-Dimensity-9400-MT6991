#version 450
// SPDX-License-Identifier: MIT
// Copyright (c) 2027 Ko_KO_CHICKEN
/* vktest G7/G8 (panvk-win v0.16): one draw = one 4x4 pixel cell; where it goes and what colour it gets
 * comes from attributes that advance per instance, picked by the draw's firstInstance - the way Minecraft
 * 26.3+ draws its terrain.  -DUSE_INSTANCE: part of the colour comes from gl_InstanceIndex instead. */
layout(location = 0) in vec3 pos;      /* in cells */
layout(location = 1) in vec4 col;
layout(location = 2) in vec2 uv;
layout(location = 3) in ivec3 cell;    /* x, y, number */
layout(location = 4) in float salt;
layout(location = 0) out vec4 v;
void main()
{
   vec2 px = (vec2(cell.xy) + pos.xy) * 4.0 + uv;
   gl_Position = vec4(px / 128.0 - 1.0, pos.z, 1.0);
#ifdef USE_INSTANCE
   float s = float((gl_InstanceIndex >> 12) * 16 + 8);
#else
   float s = salt;
#endif
   v = vec4(float(cell.z & 255), float(cell.z >> 8), s, 255.0) / 255.0 * col;
}
