// Shared by the cutout and shadow passes. At a quad corner each component
// is either zero or the full extent, even on a merged rectangle.
uniform float time;
uniform bool foliageSway;
uniform float leafPhase;

vec3 leafOffset(vec3 corner, vec3 worldCorner, float res, int direction, inout vec2 uv)
{
	vec3 inset = mix(vec3(.01), vec3(-.01), greaterThan(corner, vec3(0)));
	if (!foliageSway) return inset * res;

	// Sample before insetting so adjoining faces share a breeze across chunk seams.
	float phase = leafPhase + dot(worldCorner, vec3(.23, .41, .17));
	vec2 wind = sin(vec2(1.2, .93) * time + vec2(phase, phase + 1.7));
	// Project horizontal motion onto the face's UV axes, including mirrored sides.
	vec2 flow = direction < 2 ? vec2(direction == 1 ? -wind.x : wind.x, 0)
	          : direction < 4 ? vec2(wind.y, 0)
	          : vec2(wind.x, direction == 4 ? wind.y : -wind.y);
	uv -= .028 * flow;
	// Keep at least .004 blocks of clearance from neighbouring geometry.
	return (inset + .006 * vec3(wind.x, 0, wind.y)) * res;
}
