#version 430
// The clouds' local simulation (docs/plans/weather-sky.md step 8), per client, not
// synced: holes punched by fast flyers, carried by the wind, healing in about 30 s.
// The volume is anchored to the world and wraps (texel = floor(world / cell) mod
// size), so the camera moving needs no copy; clouds_density.glsl reads it.
layout(local_size_x = 8, local_size_y = 4, local_size_z = 8) in;
layout(r16f, binding = 0) uniform readonly image3D previous;
layout(r16f, binding = 1) uniform writeonly image3D next;
uniform ivec3 size;
uniform float cell;          // blocks per texel
uniform vec3 origin;         // world position of the volume's lowest corner (cell-aligned)
uniform float dt;
uniform ivec2 windShift;     // whole texels the wind moved since the last shift (x, z)
uniform int flyerCount;
uniform vec4 flyerFrom[16];  // xyz from, w radius
uniform vec3 flyerTo[16];

ivec3 wrapTexel(ivec3 t) { return ((t % size) + size) % size; }

void main()
{
	ivec3 local = ivec3(gl_GlobalInvocationID);
	if (any(greaterThanEqual(local, size))) return;
	vec3 world = origin + (vec3(local) + 0.5) * cell;
	ivec3 texel = wrapTexel(ivec3(floor(world / cell)));
	// Carried by the wind: take the value from upwind, in whole texels (the CPU keeps the rest).
	ivec3 from = wrapTexel(texel - ivec3(windShift.x, 0, windShift.y));
	float hole = imageLoad(previous, from).r;
	hole = max(0.0, hole - dt / 30.0);
	for (int i = 0; i < flyerCount; ++i) {
		vec3 a = flyerFrom[i].xyz, b = flyerTo[i];
		vec3 ab = b - a;
		float t = clamp(dot(world - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
		float d = length(world - (a + ab * t));
		float r = flyerFrom[i].w;
		hole = max(hole, 1.0 - smoothstep(r * 0.5, r, d));
	}
	imageStore(next, texel, vec4(hole));
}
