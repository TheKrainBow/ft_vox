// The filtered shadow map can miss a one-block roof at grazing angles.
// Check the actual cells under nearby roofs before accepting light from it.
layout(binding = 14) uniform usampler3D localBlocks; // X,Z,Y, see updateLocalShadows
uniform vec3 localShadowCorner;
uniform bool localShadows;

// Outdoor shade cannot receive more ambient light than the open sky.
// Keep the readable cave minimum well below the terrain height map,
// independently of where a tree or a moving shadow falls.
float ambientFloor(vec3 pos, vec3 normal, float visibility, float skyFill, float scatter)
{
	float face = 0.105 + 0.015 * normal.y + 0.008 * abs(normal.x);
	float shade = face + scatter;
	float ceiling = 0.015 + 0.72 * skyFill;
	if (visibility < 1.0 && shade > ceiling)
		shade = mix(face, ceiling, lightningOpen(pos + vec3(0,8,0)));
	return mix(shade, 0.015, visibility);
}

// Return the weight of the distant sky probe. A nearby roof blocks that
// probe even if there is another pocket of air above the ceiling.
float checkRoof(vec3 pos, vec3 normal, vec3 lightDir, vec3 eye, inout float visibility)
{
	if (!localShadows) return 1.0;
	float fade = smoothstep(10.0, 15.0, distance(pos, eye));
	if (fade >= 1.0) return 1.0;
	vec3 p = pos + 0.001 * normal - localShadowCorner;
	ivec3 cell = ivec3(floor(p));
	ivec3 size = textureSize(localBlocks, 0).xzy;
	if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, size))) return 1.0;
	uint roof = texelFetch(localBlocks, cell.xzy, 0).r;
	if (roof > 12u) return 1.0;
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
