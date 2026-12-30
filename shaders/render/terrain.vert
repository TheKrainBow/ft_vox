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
uniform float edgeScale; // half a pixel in world units at unit view depth
uniform vec3 cameraPos; // world-space camera position

layout(std430, binding = 3) readonly buffer ssbo1 {
	vec4 ssbo[]; // per-draw subchunk origin (xyz) + res (w)
};
layout(std430, binding = 4) readonly buffer instBuf {
	int inst[];  // packed instance ints for all draws
};
layout(std430, binding = 7) readonly buffer drawMetaBuf {
	uint drawMeta[]; // per-draw flags (bit0..2 = direction)
};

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

const float LOG_INSET = 0.10; // shrink logs/leaves a bit so they look rounded
// DEBUG: set to 1 to draw 1x1 markers at each subchunk origin (ignores instances)
#define DEBUG_DRAW_ORIGIN 0

// Solid faces are in Direction order behind a header of 5 ints: where directions
// 1..5 start, counted from the draw's first face (Chunk::snapshotDisplayData).
int solidDirection() {
	int face = (gl_VertexID >> 2) - gl_BaseInstance;
	int h = gl_BaseInstance - 5;
	return int(face >= inst[h]) + int(face >= inst[h + 1]) + int(face >= inst[h + 2])
		+ int(face >= inst[h + 3]) + int(face >= inst[h + 4]);
}

void main() {
	// subchunk origin for this draw
	vec4 ssboValue = ssbo[gl_DrawID];
	float res = ssboValue.w;

	// instance data (baseInstance + instanceID)
	int instanceData = inst[gl_VertexID >> 2];

	int x         = (instanceData >>  0) & 0x1F;
	int y         = (instanceData >>  5) & 0x1F;
	int z         = (instanceData >> 10) & 0x1F;
	int textureID = (instanceData >> 25) & 0x7F; // atlas layer
	int direction = solidDirection();
	int lengthX   = (instanceData >> 15) & 0x1F;
	int lengthY   = (instanceData >> 20) & 0x1F;

	lengthX++; lengthY++; // greedy lengths are stored (len-1)

	vec3 instancePos = vec3(x, y, z);
	vec3 basePos     = vec3(aPos);
	vec2 finalUV     = vec2(aPos.x, aPos.y);

	finalUV.y = 1.0 - finalUV.y;
	finalUV /= res;

	basePos.x *= float(lengthX);
	basePos.y *= float(lengthY);

	vec3 normal = vec3(0.0);

	if (direction == 2 || direction == 3)
	{
		basePos.xyz = basePos.zyx;
	}
	if (direction == 4 || direction == 5)
	{
		basePos.zy = basePos.yz;
	}

	if (direction == 0) normal = vec3(0,0,-1);
	if (direction == 1) { basePos.x = -basePos.x + lengthX; basePos.z += res; normal = vec3(0,0,1); }
	if (direction == 2) { basePos.y = -basePos.y + lengthY; finalUV.y = 1.0 - finalUV.y; normal = vec3(-1,0,0); }
	if (direction == 3) { basePos.x += res; normal = vec3(1,0,0); }
	if (direction == 4) { basePos.z = -basePos.z + lengthY; normal = vec3(0,-1,0); }
	if (direction == 5) { basePos.y += res; normal = vec3(0,1,0); }

	// Shrink logs and cactus to look less boxy (same inset)
	bool inset = textureID == 10 || textureID == 9 || textureID == 12 || textureID == 13;
	if (inset) {
		float sx = max(1 - 2.0 * LOG_INSET, 0.0) / 1;
		float sz = max(1 - 2.0 * LOG_INSET, 0.0) / 1;

		float cx = 0.5 * 1;
		float cz = 0.5 * 1;

		basePos.x = cx + (basePos.x - cx) * sx;
		basePos.z = cz + (basePos.z - cz) * sz;
	}

	// Snow carpets are opaque, with the same footprint and height in both passes.
	if (textureID == 40) basePos.y *= 0.125; // T_SNOW_LAYER

	vec3 worldPosition = ssboValue.xyz + basePos + instancePos;
	#if DEBUG_DRAW_ORIGIN
		// Override: draw a small 1x1 quad at the subchunk origin to validate positions
		worldPosition = ssboValue.xyz + vec3(aPos.x, aPos.y, 0.0);
		finalUV = vec2(0.0);
	#endif
	finalUV *= vec2(float(lengthX), float(lengthY));

	// Camera-relative rendering to avoid precision cracks at large coords
	vec3 relPos = worldPosition - cameraPos;
	// FragPos stays unanimated: lighting and shadows match the final place, no flash when the rise ends.
	vec2 rise = revealRise(drawMeta[gl_DrawID]);
	relPos.y -= rise.x;
	// Overlap T-junctions where a long greedy edge meets shorter edges.
	// Stay in the face plane so depth, lighting and texture density agree.
	// Limit distant overhang to half a block texel and leave cutouts alone.
	if (!inset && textureID != 40 && textureID != 55 &&
		textureID != 11 && textureID != 26 && textureID != 31) {
		float depth = -(view * (model * vec4(relPos, 1.0))).z;
		// An eighth of a pixel covers raster rounding without a visible rim.
		float pad = clamp(depth * edgeScale * 0.25, 0.0, 1.0 / 32.0);
		vec3 offset = sign(basePos - 0.5) * (1.0 - abs(normal)) * pad;
		relPos += offset;
		worldPosition += offset;
		vec2 uvSign = vec2(aPos.xy) * 2.0 - 1.0;
		if (direction != 2) uvSign.y = -uvSign.y;
		finalUV += uvSign * (pad / res);
	}
	gl_Position = rise.y > 0.0 ? vec4(2.0, 2.0, 2.0, 1.0) : projection * (view * (model * vec4(relPos, 1.0)));
	TexCoord = finalUV;
	TextureID = textureID;
	// Matrix by vector only: AMD's compiler does not hoist uniform-only math, so an
	// inverse() or matrix product here ran for every vertex (model is a rotation at most).
	Normal = mat3(model) * normal;
	FragPos = worldPosition;
}
