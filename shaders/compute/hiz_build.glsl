#version 430
// One level of the occlusion depth pyramid (HiZ.hpp): each texel keeps the
// farthest depth of the 2x2 texels under it; the last texel of a row or
// column also takes the odd one left over (GL mip sizes round down). Level 0
// reads the depth buffer.
layout(local_size_x = 8, local_size_y = 8) in;

uniform bool fromDepth;
uniform sampler2D depthTex;
layout(r32f, binding = 0) uniform readonly image2D src;
layout(r32f, binding = 1) uniform writeonly image2D dst;
uniform ivec2 srcSize;
uniform ivec2 dstSize;

void main() {
	ivec2 p = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(p, dstSize))) return;
	float farthest = 0.0;
	for (int y = 0; y < 3; ++y)
	for (int x = 0; x < 3; ++x) {
		if ((x == 2 && p.x != dstSize.x - 1) || (y == 2 && p.y != dstSize.y - 1)) continue;
		ivec2 q = 2 * p + ivec2(x, y);
		if (any(greaterThanEqual(q, srcSize))) continue;
		float d = fromDepth ? texelFetch(depthTex, q, 0).r : imageLoad(src, q).r;
		farthest = max(farthest, d);
	}
	imageStore(dst, p, vec4(farthest));
}
