#version 430 core
// Rain streaks and snowflakes (docs/plans/weather-sky.md step 7), without buffers:
// each instance is one drop whose place comes from a hash of its index, anchored
// to the world in a box around the camera and wrapped as it falls. The weather map
// says where it rains or snows and how hard; the roof map hides drops under roofs.
out vec2 vCorner;
out float vAlpha;
flat out int vSnow;

uniform mat4 projection;
uniform mat4 viewRot;      // rotation only: positions are relative to the camera
uniform vec3 cameraPos;
uniform float time;        // seconds
uniform vec3 boxSize;
uniform vec2 boxOffset;
uniform vec2 wind;         // blocks per second at the camera
uniform sampler2D weatherB; // type, precipitation (< 0 snow), base y, inverse thickness
uniform sampler2D weatherA; // cover, density, cloud base, cloud top
uniform vec2 weatherOrigin;
uniform float weatherExtent;
uniform sampler2D roofMap;  // surface height, rain eligibility, absolute column X/Z
uniform int roofSize;
uniform vec3 renderOrigin;

vec4 hash4(uint n)
{
	uvec4 v = uvec4(n) * uvec4(1597334673u, 3812015801u, 2798796415u, 1979697957u);
	v = (v ^ (v >> 15u)) * uvec4(2246822519u, 3266489917u, 668265263u, 374761393u);
	v ^= v >> 13u;
	return vec4(v) / 4294967295.0;
}

const vec2 CORNERS[6] = vec2[](vec2(-1, 0), vec2(1, 0), vec2(1, 1), vec2(-1, 0), vec2(1, 1), vec2(-1, 1));

void main()
{
	vec4 h = hash4(uint(gl_InstanceID));
	vCorner = CORNERS[gl_VertexID];
	gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // hidden unless placed below

	// Where it falls: the drop's column, wrapped into the box around the camera.
	vec2 drift = wind * time;
	vec2 xz = cameraPos.xz + (fract((h.xz * boxSize.xz + drift - boxOffset - cameraPos.xz) / boxSize.xz + 0.5) - 0.5) * boxSize.xz;
	vec2 uv = (xz - weatherOrigin) / weatherExtent;
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return;
	float precipitation = texture(weatherB, uv).y;
	vSnow = precipitation < 0.0 ? 1 : 0;
	if (h.w >= abs(precipitation)) return; // lighter rain: fewer drops
	float speed = vSnow == 1 ? 1.5 : 12.0;
	float y = cameraPos.y + (fract((h.y * boxSize.y - time * speed - cameraPos.y) / boxSize.y + 0.5) - 0.5) * boxSize.y;
	if (vSnow == 1) // flakes sway
		xz += vec2(sin(time * 1.3 + h.x * 40.0), cos(time * 1.1 + h.z * 40.0)) * 0.4;
	vec2 column = floor(xz) + renderOrigin.xz;
	vec4 roof = texelFetch(roofMap, ivec2(mod(column, float(roofSize))), 0);
	if (roof.zw != column || (vSnow == 0 && roof.y == 0.0) || y < roof.x) return; // under a roof, or under the ground
	if (y > texture(weatherA, uv).z) return; // it falls from the cloud base: none above the clouds
	vec3 rel = vec3(xz.x, y, xz.y) - cameraPos;
	float distance = length(rel);
	vAlpha = 1.0 - smoothstep(boxSize.x * 0.3, boxSize.x * 0.5, distance);

	vec3 toCamera = normalize(-rel);
	vec3 corner;
	if (vSnow == 1) {
		vec3 right = normalize(cross(vec3(0.0, 1.0, 0.0), toCamera));
		vec3 up = cross(toCamera, right);
		corner = rel + (right * vCorner.x + up * (vCorner.y * 2.0 - 1.0)) * 0.06;
	} else {
		// A streak along its motion during about 1/25 s, facing the camera.
		vec3 velocity = vec3(wind.x, -speed, wind.y);
		vec3 along = normalize(velocity);
		vec3 side = normalize(cross(along, toCamera));
		corner = rel + side * vCorner.x * 0.025 - velocity * 0.04 * vCorner.y;
	}
	gl_Position = projection * viewRot * vec4(corner, 1.0);
}
