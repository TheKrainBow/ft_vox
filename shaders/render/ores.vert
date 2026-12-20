#version 460 core

// F8 ore view: one cube per ore, drawn instanced (36 vertices, no vertex buffer).
layout(location = 0) in ivec4 ore; // x, y, z (world); w: texture layer | cube size << 8

uniform vec3 renderOrigin;
uniform mat4 viewProj;

out vec2 uv;
flat out int layer;
flat out float shade;

// Per face: 4 corners, then the face's brightness (sides darker than the top).
const vec3 CORNERS[24] = vec3[24](
	vec3(1,0,0), vec3(1,1,0), vec3(1,1,1), vec3(1,0,1),  // +X
	vec3(0,0,1), vec3(0,1,1), vec3(0,1,0), vec3(0,0,0),  // -X
	vec3(0,1,0), vec3(0,1,1), vec3(1,1,1), vec3(1,1,0),  // +Y
	vec3(0,0,0), vec3(1,0,0), vec3(1,0,1), vec3(0,0,1),  // -Y
	vec3(1,0,1), vec3(1,1,1), vec3(0,1,1), vec3(0,0,1),  // +Z
	vec3(0,0,0), vec3(0,1,0), vec3(1,1,0), vec3(1,0,0)); // -Z
const float SHADES[6] = float[6](0.8, 0.8, 1.0, 0.5, 0.65, 0.65);
const int QUAD[6] = int[6](0, 1, 2, 0, 2, 3);
const vec2 UVS[4] = vec2[4](vec2(0, 1), vec2(0, 0), vec2(1, 0), vec2(1, 1));

void main()
{
	const int face = gl_VertexID / 6, corner = QUAD[gl_VertexID % 6];
	const float size = float(ore.w >> 8);
	gl_Position = viewProj * vec4((vec3(ore.xyz) - renderOrigin) + CORNERS[face * 4 + corner] * size, 1.0);
	uv = UVS[corner];
	layer = ore.w & 255;
	shade = SHADES[face];
}
