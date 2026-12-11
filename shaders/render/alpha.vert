#version 460 core

#extension GL_ARB_shader_draw_parameters : require
// Vertex pulling: each face is part of one draw (ChunkRenderer::gpuCommands), not a
// 4-vertex instance; tiny instances left most of an AMD wave idle.
// Indexed (ChunkRenderer::ensureQuadIndices): gl_VertexID is 4 * face + corner, the
// two corners the triangles share are computed once. No table: a constant array
// indexed by gl_VertexID can land in per-thread scratch memory on AMD.
#define aPos ivec3(gl_VertexID & 1, (gl_VertexID >> 1) & 1, 0)

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;
uniform vec3 cameraPos; // world-space camera position
uniform float time;     // seconds, for subtle wind sway
uniform bool foliageSway; // Settings > Shaders

layout(std430, binding = 3) readonly buffer ssbo1 { vec4 ssbo[]; };
layout(std430, binding = 4) readonly buffer instBuf { int inst[]; };
layout(std430, binding = 7) readonly buffer drawMetaBuf { uint drawMeta[]; };

uniform uint revealNowMs; // revealClockMs(); constants match Reveal.hpp
// Rise of a newly displayed column: x = downward offset (blocks), y = 1 while still hidden.
vec2 revealRise(uint meta) {
	uint reveal = meta >> 4;
	if (reveal == 0u) return vec2(0.0);
	uint age = (revealNowMs - reveal) & 0x0FFFFFFFu;
	if (age > 0x07FFFFFFu) return vec2(0.0, 1.0); // negative on the wrapped clock: not started
	if (age >= 500u) return vec2(0.0);
	float t = 1.0 - float(age) / 500.0;
	return vec2(12.0 * t * t * t, 0.0); // ease-out cubic
}

out vec2 TexCoord;
flat out int TextureID;
flat out float Res;
out vec3 Normal;
out vec3 FragPos;

void main()
{
	vec4 ssboValue = ssbo[gl_DrawID];
	float res = ssboValue.w;
	Res = res;

	int instanceData = inst[gl_VertexID >> 2];

	int x = (instanceData >>  0) & 0x1F;
	int y = (instanceData >>  5) & 0x1F;
	int z = (instanceData >> 10) & 0x1F;
	int direction = int(drawMeta[gl_DrawID] & 0x7u);
	int lengthX   = (instanceData >> 15) & 0x1F;
	int lengthY   = (instanceData >> 20) & 0x1F;
	int textureID = (instanceData >> 25) & 0x7F;

	// Only render LEAF (T_LEAF == 11)
	if (textureID != 11) {
		gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
		TexCoord = vec2(0.0); TextureID = textureID; Normal = vec3(0.0); FragPos = vec3(0.0);
		return;
	}

	vec3 instancePos = vec3(x, y, z);
	vec3 basePos = aPos;
	vec2 finalUV = aPos.xy;

	lengthX++; lengthY++;
	finalUV.y = 1.0 - finalUV.y;
	finalUV /= res;
	basePos.x *= lengthX;
	basePos.y *= lengthY;

	vec3 normal = vec3(0.0);

	if (direction == 2 || direction == 3) basePos.xyz = basePos.zyx;
	if (direction == 4 || direction == 5) basePos.zy  = basePos.yz;

	if (direction == 0) normal = vec3(0,0,1);
	if (direction == 1) { basePos.x = -basePos.x + lengthX; basePos.z += res; normal = vec3(0,-1,0); }
	if (direction == 2) { basePos.y = -basePos.y + lengthY; finalUV.y = 1.0 - finalUV.y; normal = vec3(1,0,0); }
	if (direction == 3) { basePos.x += res; normal = vec3(-1,0,0); }
	if (direction == 4) { basePos.z = -basePos.z + lengthY; normal = vec3(0,0,-1); }
	if (direction == 5) { basePos.y += res; normal = vec3(0,1,0); }

	vec3 worldPosition = ssboValue.xyz + basePos + instancePos;
	// Slightly shrink leaves toward their block center to avoid z-fighting
	const float LEAF_SCALE = 0.98; // 98% of block size
	vec3 blockCenter = ssboValue.xyz + instancePos + vec3(0.5 * res);
	worldPosition = blockCenter + (worldPosition - blockCenter) * LEAF_SCALE;
	finalUV *= vec2(lengthX, lengthY);

	// Subtle wind sway (camera-relative world XZ)
	// Desync with tiny hash per block instance
	float hash = fract(dot(instancePos, vec3(0.1031, 0.11369, 0.13787)));
	float wPhase = time * 1.2 + hash * 6.28318;
	// Low-frequency global wind direction changes slowly with time
	vec2 windDir = normalize(vec2(sin(0.27 * time), cos(0.23 * time)));
	// Keep amplitude tiny and proportional to block size (res)
	float amp = 0.035 * res; // ~1.2% of block size
	// Slightly stronger sway higher in world Y (gives a gentle bend feel)
	float heightMask = clamp((worldPosition.y - (ssboValue.y + instancePos.y)) / max(res, 0.0001), 0.0, 1.0);
	vec3 swayOffset = vec3(windDir.x, 0.0, windDir.y) * (amp * sin(wPhase)) * (0.5 + 0.5 * heightMask);
	if (foliageSway) worldPosition += swayOffset;

	// Camera-relative to avoid precision seams
	vec3 relPos = worldPosition - cameraPos;
	// FragPos stays unanimated: lighting and shadows match the final place, no flash when the rise ends.
	vec2 rise = revealRise(drawMeta[gl_DrawID]);
	relPos.y -= rise.x;
	gl_Position = rise.y > 0.0 ? vec4(2.0, 2.0, 2.0, 1.0) : projection * (view * (model * vec4(relPos, 1.0)));
	TexCoord = finalUV;
	TextureID = textureID;
	// Matrix by vector only: AMD's compiler does not hoist uniform-only math, so an
	// inverse() or matrix product here ran for every vertex (model is a rotation at most).
	Normal = mat3(model) * normal;
	FragPos = worldPosition;
}
