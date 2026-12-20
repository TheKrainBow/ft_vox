#version 430
layout(local_size_x = 64) in;

struct DrawCmd { uint count, instanceCount, firstIndex; int baseVertex; uint baseInstance; }; // DrawElementsIndirectCommand

layout(std430, binding=0)  readonly  buffer PosResIn	{ vec4 posRes[]; };
layout(std430, binding=1)  readonly  buffer Templates	{ DrawCmd templ[]; };
layout(std430, binding=2)  writeonly buffer OutCmds		{ DrawCmd outCmds[]; };
layout(std430, binding=5)  coherent  buffer Counter		{ uint drawCount; };
layout(std430, binding=6)  writeonly buffer PosResOut	{ vec4 outPosRes[]; };
layout(std430, binding=7)  readonly  buffer MetaIn      { uint metaIn[]; };
layout(std430, binding=8)  writeonly buffer MetaOut     { uint metaOut[]; };

layout(std140, binding=3) uniform Frustum { vec4 planes[6]; };

// Two-phase occlusion of the main view (ChunkRenderer::renderSolidBlocks):
// phase 1 draws what was visible last frame, the depth pyramid (HiZ.hpp) is
// built from it, then phase 2 tests every draw against it, draws the newly
// visible ones and records visibility for the next frame. Phase 0: frustum
// only (shadow, reflection, wireframe), the visibility record is untouched.
uniform int   phase;
uniform sampler2D hiz;     // farthest depth per texel, level 0 at half the screen size
uniform vec3 renderOrigin;
uniform mat4  viewProj;    // the view the pyramid was built from
uniform vec2  screenSize;  // pixels
uniform int   hizLevels;
uniform float chunkSize;
uniform uint  numDraws;
uniform uint  leafStart; // numDraws for solids and the combined shadow pass
uniform bool  cullFaces; // solid pass with a perspective eye
uniform vec3  faceEye;   // eye relative to renderOrigin

// One bit per draw, set when drawn in the last frame's main view. Keyed by the
// draw's first instance: its slot keeps it across incremental mesh uploads,
// while draw indices shift (InstanceArena.hpp).
layout(std430, binding=11) buffer Visible { uint visible[]; };
bool wasVisible(uint key) { return (visible[key >> 5] & (1u << (key & 31u))) != 0u; }
void setVisible(uint key, bool seen) {
	if (seen) atomicOr(visible[key >> 5], 1u << (key & 31u));
	else atomicAnd(visible[key >> 5], ~(1u << (key & 31u)));
}

bool aabbOutsideFrustum(vec3 mn, vec3 mx) {
	vec3 c = 0.5*(mn+mx);
	vec3 e = 0.5*(mx-mn) + vec3(1.0); // conservative
	const float tol = 1.0;
	for (int k=0;k<6;++k) {
		vec3 n=planes[k].xyz; float d=planes[k].w;
		float r = e.x*abs(n.x)+e.y*abs(n.y)+e.z*abs(n.z);
		float s = dot(n,c)+d;
		if (s + r < -tol) return true;
	}
	return false;
}

// True when the box lies wholly behind the depth already drawn over its screen rectangle.
bool occluded(vec3 mn, vec3 mx) {
	vec2 lo = vec2(1.0), hi = vec2(-1.0);
	float nearest = 1.0;
	for (int k = 0; k < 8; ++k) {
		vec3 c = vec3((k & 1) != 0 ? mx.x : mn.x, (k & 2) != 0 ? mx.y : mn.y, (k & 4) != 0 ? mx.z : mn.z);
		vec4 clip = viewProj * vec4(c, 1.0);
		if (clip.w <= 0.0) return false; // reaches behind the eye
		vec3 ndc = clip.xyz / clip.w;
		if (ndc.z < -1.0) return false;  // crosses the near plane
		lo = min(lo, ndc.xy);
		hi = max(hi, ndc.xy);
		nearest = min(nearest, ndc.z * 0.5 + 0.5);
	}
	// Off-screen parts are not seen this frame: only the on-screen rectangle counts.
	lo = clamp(lo * 0.5 + 0.5, 0.0, 1.0);
	hi = clamp(hi * 0.5 + 0.5, 0.0, 1.0);
	ivec2 p0 = ivec2(lo * screenSize) >> 1;
	ivec2 p1 = ivec2(min(hi * screenSize, screenSize - 1.0)) >> 1;
	// Coarsest level at which the rectangle spans at most 2x2 texels.
	int level = 0;
	while (level < hizLevels - 1 && any(greaterThan((p1 >> level) - (p0 >> level), ivec2(1)))) ++level;
	ivec2 a = p0 >> level;
	// Level sizes as HiZ.cpp allocates them (not textureSize: some drivers get it wrong).
	ivec2 b = min(p1 >> level, max((ivec2(screenSize) + 1 >> 1) >> level, ivec2(1)) - 1);
	if (any(greaterThan(a, b))) return false; // nothing of the box on screen to compare
	float farthest = 0.0;
	for (int y = a.y; y <= b.y; ++y)
	for (int x = a.x; x <= b.x; ++x)
		farthest = max(farthest, texelFetch(hiz, ivec2(x, y), level).r);
	// A few 24-bit depth steps of margin: a box touching the occluder stays drawn.
	return nearest > farthest + 4.0 / 16777216.0;
}

// A draw holds one face direction of one layer (Direction in ft_vox.hpp:
// NORTH -z, SOUTH +z, WEST -x, EAST +x, DOWN -y, UP +y). Each face lies inside the
// layer's box, so with the eye past the box on the opposite side, all of them
// face away and back-face culling would drop every triangle anyway.
// A rising column (reveal bits set) is drawn up to 12 blocks lower (Reveal.hpp).
bool facesAway(uint dir, vec3 mn, vec3 mx, bool rising) {
	if (dir == 0u) return faceEye.z >= mx.z;
	if (dir == 1u) return faceEye.z <= mn.z;
	if (dir == 2u) return faceEye.x >= mx.x;
	if (dir == 3u) return faceEye.x <= mn.x;
	if (dir == 4u) return faceEye.y >= mx.y;
	if (dir == 5u) return faceEye.y <= mn.y - (rising ? 12.0 : 0.0);
	return false;
}

void main() {
	uint i = gl_GlobalInvocationID.x;
	if (i >= numDraws) return;

	DrawCmd t = templ[i];
	if (t.count == 0u) return; // nothing to draw

	// Rebase once per draw. Keep the streamed buffer in absolute coordinates.
	vec3 mn = posRes[i].xyz - renderOrigin;
	vec3 mx = mn + vec3(chunkSize);

	// Leaf commands are sorted by distance. Keep their slots after the compact
	// liquid range, and pass the absolute metadata index to alpha.vert since
	// gl_DrawID restarts at zero for the separate leaf draw.
	if (i >= leafStart) {
		if (aabbOutsideFrustum(mn, mx)) t.count = 0u;
		t.baseInstance = i;
		outCmds[i] = t;
		outPosRes[i] = vec4(mn, posRes[i].w);
		metaOut[i] = metaIn[i];
		return;
	}

	const bool rising = (metaIn[i] >> 4) != 0u;
	const uint key = t.baseInstance;
	if (aabbOutsideFrustum(mn, mx) || (cullFaces && facesAway(metaIn[i] & 0x7u, mn, mx, rising))) {
		if (phase == 2 && wasVisible(key)) setVisible(key, false);
		return;
	}
	if (phase == 1 && !wasVisible(key)) return;
	if (phase == 2) {
		// A rising column is drawn up to 12 blocks lower (Reveal.hpp).
		bool seen = !occluded(mn - vec3(0.0, rising ? 12.0 : 0.0, 0.0), mx);
		bool drawn = wasVisible(key);
		if (seen != drawn) setVisible(key, seen);
		if (!seen || drawn) return;
	}

	// Visible: append to compacted command/metadata buffers
	uint dst = atomicAdd(drawCount, 1u);
	outCmds[dst]   = t;
	outPosRes[dst] = vec4(mn, posRes[i].w);
	metaOut[dst]   = metaIn[i];
}
