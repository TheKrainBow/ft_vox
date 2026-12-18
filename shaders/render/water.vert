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
uniform float time;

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
out vec3 Normal;
out vec3 FragPos;

void main()
{
	vec4 ssboValue = ssbo[gl_DrawID];
	float res = ssboValue.w;

	int instanceData = inst[gl_VertexID >> 2];

	int x = (instanceData >>  0) & 0x1F;
	int y = (instanceData >>  5) & 0x1F;
	int z = (instanceData >> 10) & 0x1F;
	int direction = int(drawMeta[gl_DrawID] & 0x7u);
	int lengthX   = (instanceData >> 15) & 0x1F;
	int lengthY   = (instanceData >> 20) & 0x1F;
	int textureID = (instanceData >> 25) & 0x7F;
	float lavaHeight = 13.0 / 15.0;
	if (textureID >= 17 && textureID <= 23) {
		int amount = 8 - (textureID - 16);
		lavaHeight = float((amount * 15 + 4) / 9) / 15.0;
		textureID = 15;
	}

	bool shapedLiquid = (uint(instanceData) & 0x80000000u) != 0u;
	bool fullWater = !shapedLiquid && (textureID == 14 || textureID == 16); // T_WATER_FULL
	if (fullWater) textureID = textureID == 16 ? 15 : 6;
	if (shapedLiquid) {
		textureID = (drawMeta[gl_DrawID] & 8u) != 0u ? 15 : 6;
		lengthX = 0;
		lengthY = 0;
	}
	// Water and lava share the liquid geometry/ripple pass.
	if (textureID != 6 && textureID != 15 && textureID != 39) {
		gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // outside clip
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

	if (direction == 0) normal = vec3(0,0,-1);
	if (direction == 1) { basePos.x = -basePos.x + lengthX; basePos.z += res; normal = vec3(0,0,1); }
	if (direction == 2) { basePos.y = -basePos.y + lengthY; finalUV.y = 1.0 - finalUV.y; normal = vec3(-1,0,0); }
	if (direction == 3) { basePos.x += res; normal = vec3(1,0,0); }
	if (direction == 4) { basePos.z = -basePos.z + lengthY; normal = vec3(0,-1,0); }
	if (direction == 5) { basePos.y += res; normal = vec3(0,1,0); }

	// Four shared corner heights replace the rectangle dimensions for shaped liquids.
	vec4 heights = vec4(textureID == 39 ? 1.0 : fullWater ? 1.0 : textureID == 15 ? lavaHeight : 13.0 / 15.0);
	if (shapedLiquid) {
		uint corners = uint(instanceData) >> 15;
		heights = vec4(float(corners & 15u), float((corners >> 4) & 15u),
		    float((corners >> 8) & 15u), float((corners >> 12) & 15u)) / 15.0;
	}
	vec2 corner = clamp(basePos.xz / res, 0.0, 1.0);
	float height = mix(mix(heights.x, heights.y, corner.x),
	                   mix(heights.z, heights.w, corner.x), corner.y);
	// Only lower upper vertices. Bottoms stay on the block boundary so falls join.
	if (direction == 5 || (direction != 4 && basePos.y > 0.0))
		basePos.y -= res * (1.0 - height);
	if (direction == 5) {
		float dx = mix(heights.y - heights.x, heights.w - heights.z, corner.y);
		float dz = mix(heights.z - heights.x, heights.w - heights.y, corner.x);
		normal = normalize(vec3(-dx, 1.0, -dz));
	}

	vec3 worldPosition = ssboValue.xyz + basePos + instancePos;
	// At exact equality the eye is in air, but a plane through the eye
	// projects to a line. Keep coincident liquid vertices just below it.
	if (textureID != 39 && worldPosition.y == cameraPos.y)
		worldPosition.y -= 0.0001;
	finalUV *= vec2(lengthX, lengthY);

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
