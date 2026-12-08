#version 430
layout(local_size_x = 64) in;

// Face pass (ChunkRenderer::drawCompactFaces), after frustum_cull.glsl: keeps the
// faces of the layers it kept that face the eye and lie in the frustum, and lists
// them for a few big draws. AMD pays per vertex sent: about half of them faced away.
// mode 0: one workgroup per kept layer. mode 1: one workgroup writes the draws.

struct DrawCmd { uint count, instanceCount, firstIndex; int baseVertex; uint baseInstance; }; // DrawElementsIndirectCommand

layout(std430, binding=2)  readonly  buffer Cmds        { DrawCmd cmds[]; };     // kept layers
layout(std430, binding=5)  readonly  buffer DrawCounter { uint drawCount; };
layout(std430, binding=6)  readonly  buffer PosRes      { vec4 posRes[]; };      // layer origin + res
layout(std430, binding=8)  readonly  buffer Meta        { uint meta[]; };
layout(std430, binding=4)  readonly  buffer Inst        { int inst[]; };         // packed solid faces
layout(std430, binding=9)  writeonly buffer FaceDraw    { uint faceDraw[]; };    // layer of each kept face
layout(std430, binding=10) writeonly buffer FaceOut     { int faceOut[]; };      // kept faces
// Read by the draw: total at 0, draw count at 4 (parameter buffer), commands from 8.
layout(std430, binding=12) buffer FaceDraws { uint total; uint chunkCount; DrawCmd chunkCmds[]; };

layout(std140, binding=3) uniform Frustum { vec4 planes[6]; };

uniform int  mode;
uniform vec3 eye;        // world-space eye
uniform uint chunkFaces; // faces per draw (the quad index buffer covers that many)
uniform uint maxChunks;

shared uint groupCount, groupBase;

bool outsideFrustum(vec3 mn, vec3 mx) {
	vec3 c = 0.5 * (mn + mx);
	vec3 e = 0.5 * (mx - mn) + vec3(1.0); // conservative, as frustum_cull.glsl
	for (int k = 0; k < 6; ++k) {
		vec3 n = planes[k].xyz;
		if (dot(n, c) + planes[k].w + dot(e, abs(n)) < -1.0) return true;
	}
	return false;
}

// Places as terrain.vert draws them. A face is kept up to MARGIN blocks behind its
// plane: logs and cactus are drawn 0.1 inset. A rising column (Reveal.hpp) is up
// to `drop` blocks lower.
bool faceVisible(int data, vec3 origin, float res, float drop) {
	const float MARGIN = 0.5;
	vec3 p = origin + vec3(data & 31, (data >> 5) & 31, (data >> 10) & 31);
	float lx = float(((data >> 15) & 31) + 1), ly = float(((data >> 20) & 31) + 1);
	uint dir = uint(data >> 29) & 7u;
	vec3 ext;
	bool facing;
	if (dir == 0u)      { facing = eye.z < p.z + MARGIN; ext = vec3(lx, ly, 0.0); }
	else if (dir == 1u) { p.z += res; facing = eye.z > p.z - MARGIN; ext = vec3(lx, ly, 0.0); }
	else if (dir == 2u) { facing = eye.x < p.x + MARGIN; ext = vec3(0.0, ly, lx); }
	else if (dir == 3u) { p.x += res; facing = eye.x > p.x - MARGIN; ext = vec3(0.0, ly, lx); }
	else if (dir == 4u) { facing = eye.y < p.y + MARGIN; ext = vec3(lx, 0.0, ly); }
	else if (dir == 5u) { p.y += res; facing = eye.y > p.y - drop - MARGIN; ext = vec3(lx, 0.0, ly); }
	else return true;
	return facing && !outsideFrustum(p - vec3(0.0, drop, 0.0), p + ext);
}

void writeDraws() {
	uint n = min((total + chunkFaces - 1u) / chunkFaces, maxChunks);
	for (uint k = gl_LocalInvocationID.x; k < n; k += 64u)
		chunkCmds[k] = DrawCmd(min(chunkFaces, total - k * chunkFaces) * 6u, 1u, 0u, int(k * chunkFaces * 4u), 0u);
	if (gl_LocalInvocationID.x == 0u) chunkCount = n;
}

void main() {
	if (mode == 1) { writeDraws(); return; }
	const uint lane = gl_LocalInvocationID.x;
	// Uniform per workgroup: every lane runs the same loops, so barriers are safe.
	for (uint d = gl_WorkGroupID.x; d < drawCount; d += gl_NumWorkGroups.x) {
		DrawCmd c = cmds[d];
		uint faces = c.count / 6u;
		vec4 pr = posRes[d];
		float drop = (meta[d] >> 4) != 0u ? 12.0 : 0.0;
		for (uint b = 0u; b < faces; b += 64u) {
			if (lane == 0u) groupCount = 0u;
			memoryBarrierShared(); barrier();
			uint f = b + lane;
			int data = 0;
			bool keep = false;
			if (f < faces) {
				data = inst[c.baseInstance + f];
				keep = faceVisible(data, pr.xyz, pr.w, drop);
			}
			uint slot = keep ? atomicAdd(groupCount, 1u) : 0u;
			memoryBarrierShared(); barrier();
			if (lane == 0u) groupBase = atomicAdd(total, groupCount);
			memoryBarrierShared(); barrier();
			if (keep) {
				faceOut[groupBase + slot] = data;
				faceDraw[groupBase + slot] = d;
			}
			barrier(); // groupCount and groupBase are reused
		}
	}
}
