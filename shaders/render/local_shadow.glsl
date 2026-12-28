// The filtered shadow map can miss a one-block roof at grazing angles.
// Check the actual cells under nearby roofs before accepting light from it.
layout(binding = 14) uniform usampler3D localBlocks; // X,Z,Y, see updateLocalShadows
uniform vec3 localShadowCorner;
uniform bool localShadows;

// Block direct rays separately from scattered daylight. Under a low roof,
// use vertical clearance for a soft fill independent of the sun angle.
// The return value blends back to the distant shadow map.
float checkRoof(vec3 pos, vec3 normal, vec3 lightDir, vec3 eye, inout float visibility, out float bounce)
{
	bounce = 0.0;
	if (!localShadows) return 1.0;
	float fade = smoothstep(10.0, 15.0, distance(pos, eye));
	if (fade >= 1.0) return 1.0;
	vec3 p = pos + 0.001 * normal - localShadowCorner;
	ivec3 cell = ivec3(floor(p));
	ivec3 size = textureSize(localBlocks, 0).xzy;
	if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, size))) return 1.0;
	uint roof = texelFetch(localBlocks, cell.xzy, 0).r;
	if (roof > 12u) return 1.0;
	// A solid ceiling extending through the raised probe stays cave-dark.
	if (cell.y + 12 < size.y) {
		uint clearance = texelFetch(localBlocks, cell.xzy + ivec3(0,0,12), 0).r;
		bounce = 0.13 * smoothstep(0.0, 5.0, float(clearance));
	}
	if (visibility <= 0.0) return fade;

	// Walk to the next grid plane. At a tie visit one side before the
	// diagonal cell so light cannot slip between a touching wall and roof.
	ivec3 stepDir = ivec3(sign(lightDir));
	vec3 delta = 1.0 / max(abs(lightDir), vec3(1e-7));
	vec3 next = mix(fract(p), 1.0 - fract(p), greaterThanEqual(lightDir, vec3(0))) * delta;
	for (int i = 0; i < 16; ++i) {
		int axis = next.x <= next.y ? 0 : 1;
		if (next.z < next[axis]) axis = 2;
		if (next[axis] > 8.0) break;
		cell[axis] += stepDir[axis];
		next[axis] += delta[axis];
		if (cell[axis] < 0 || cell[axis] >= size[axis]) break;
		if (texelFetch(localBlocks, cell.xzy, 0).r == 0u) {
			visibility *= fade;
			break;
		}
	}
	return fade;
}
