#version 430 core

out vec4 FragColor;
in vec2 texCoords;

uniform sampler2D screenTexture;
uniform sampler2D depthTexture;
// Nearest liquid, else the opaque depth: liquids keep no depth in the scene, and
// one in front of the sky would take the sky's full fog.
uniform sampler2D liquidDepth;
uniform float loadedDistance;
uniform mat4 inverseProjection;
uniform int isUnderwater;
uniform vec4 waterClimate;
uniform bool isInLava;
uniform float nearPlane;
uniform float farPlane;
uniform vec3 viewPos;
uniform float waterHeight;
uniform sampler2DShadow shadowMap;
uniform bool shadowsEnabled; // Settings > Shaders > Shadows: off = fully lit (caves too)
uniform mat4 lightSpaceMatrix;
uniform vec3 sunDir;
uniform float moonLightStrength;
uniform bool playerLightEnabled;
uniform bool fullBright;
uniform bool distanceFog; // Settings > Shaders > Fog; underwater and lava fog stay

float underwaterLighting() {
	if (fullBright) return 1.0;
	vec4 clip = lightSpaceMatrix * vec4(viewPos,1.0);
	vec3 p = clip.xyz / clip.w * 0.5 + 0.5;
	float visibility = shadowsEnabled ? 0.0 : 1.0;
	if (shadowsEnabled && all(greaterThanEqual(p,vec3(0.0))) && all(lessThanEqual(p,vec3(1.0)))) {
		vec2 texel = 1.0 / vec2(textureSize(shadowMap,0));
		for (int x=-1; x<=1; ++x) for (int y=-1; y<=1; ++y)
			visibility += texture(shadowMap,vec3(p.xy+vec2(x,y)*texel,p.z-0.00001));
		visibility /= 9.0;
	}
	return clamp(0.025 + 0.92 * visibility * (smoothstep(0.0,0.15,sunDir.y) + moonLightStrength*smoothstep(0.0,0.15,-sunDir.y)) +
		(playerLightEnabled ? 0.5 : 0.0),0.0,1.0);
}

// Fog controls
const float UW_MIN_TINT_DEPTH = 1.5;   // meters below surface where tint begins
const float UW_MAX_TINT_DEPTH = 28.0;  // meters where tint is fully applied
const float UW_DENSITY_BASE   = 0.008; // base density at shallow depth
const float UW_DENSITY_DEEP   = 0.035; // density at deep depth
const float UW_DENSITY_EXP    = 1.6;   // >1 slows the density ramp progression
const float UW_DISTANCE_SPEED = 1.5;   // >1 makes distance fog accumulate faster underwater
const float SKY_DEPTH_START = 0.999;   // classify as sky when depth >= this
const float SKY_FOG_CAP     = 0.12;    // max fog amount allowed on sky (0 to disable)
uniform float skyDepthThreshold;
uniform vec3 fogColor;
uniform float weatherFog; // 0..1: rain or snow at the camera thickens the distance fog
uniform bool physicalSky; // fog takes the sky's colour in its own direction
uniform sampler2D skyView;
uniform mat3 invViewRot;

// Copy of skyview.glsl: tests/water_lighting.cpp compiles this file without #include.
vec2 skyViewUV(vec3 dir)
{
	float elevation = asin(clamp(dir.y, 0.0, 1.0));
	return vec2(atan(dir.z, dir.x) / (2.0 * 3.14159265) + 0.5, sqrt(elevation / (0.5 * 3.14159265)));
}

vec3 sampleSkyView(sampler2D skyView, vec3 dir)
{
	return texture(skyView, skyViewUV(normalize(dir))).rgb;
}


// Fog helpers
float linearizeDepth(float depth)
{
	// Convert non-linear depth buffer value to linear eye-space depth
	float z = depth * 2.0 - 1.0; // NDC
	return (2.0 * nearPlane * farPlane) / (farPlane + nearPlane - z * (farPlane - nearPlane));
}

uniform bool ssaoEnabled;

// Reconstruct view-space offsets from the corrected opaque depth. Use the
// nearer neighbour on each axis so silhouettes don't tilt the surface normal.
vec3 viewOffset(ivec2 pixel, ivec2 offset, vec2 ray, vec2 stepXY, float z)
{
	float other = linearizeDepth(texelFetch(depthTexture, pixel + offset, 0).r);
	return vec3(ray * (other - z) + vec2(offset) * stepXY * other, z - other);
}

float ambientVisibility(float z)
{
	if (z >= 64.0) return 1.0;
	ivec2 size = textureSize(depthTexture, 0);
	ivec2 pixel = ivec2(texCoords * vec2(size));
	if (any(lessThan(pixel, ivec2(1))) || any(greaterThanEqual(pixel, size - 1))) return 1.0;

	vec2 scale = vec2(inverseProjection[0][0], inverseProjection[1][1]);
	vec2 ray = (texCoords * 2.0 - 1.0) * scale;
	vec2 stepXY = 2.0 * scale / vec2(size);
	vec3 left = viewOffset(pixel, ivec2(-1, 0), ray, stepXY, z);
	vec3 right = viewOffset(pixel, ivec2(1, 0), ray, stepXY, z);
	vec3 down = viewOffset(pixel, ivec2(0, -1), ray, stepXY, z);
	vec3 up = viewOffset(pixel, ivec2(0, 1), ray, stepXY, z);
	vec3 normal = normalize(cross(abs(left.z) < abs(right.z) ? -left : right,
	                              abs(down.z) < abs(up.z) ? -down : up));

	// A golden-angle spiral, rotated per pixel to break up bands. Limit the
	// search near the eye and reject distant surfaces across depth jumps.
	const int taps = 16;
	const float radius = 1.2;
	float pixels = min(radius / (z * stepXY.y), 128.0);
	float angle = 6.2831853 * fract(52.982 * fract(dot(vec2(pixel), vec2(0.06711056, 0.00583715))));
	vec2 dir = vec2(cos(angle), sin(angle));
	float occlusion = 0.0;
	for (int i = 0; i < taps; ++i) {
		ivec2 offset = ivec2(round(dir * (pixels * (float(i) + 0.5) / float(taps))));
		dir = mat2(-0.73737, 0.67549, -0.67549, -0.73737) * dir;
		ivec2 samplePixel = pixel + offset;
		if (any(lessThan(samplePixel, ivec2(0))) || any(greaterThanEqual(samplePixel, size))) continue;
		vec3 delta = viewOffset(pixel, offset, ray, stepXY, z);
		float d2 = dot(delta, delta);
		float cosine = dot(normal, delta) * inversesqrt(max(d2, 0.0001));
		occlusion += max(cosine - 0.06, 0.0) * max(1.0 - d2 / (radius * radius), 0.0);
	}
	return 1.0 - (0.85 / float(taps)) * occlusion * (1.0 - smoothstep(40.0, 64.0, z));
}

uniform vec2 netherFog;
uniform int liveViews;
uniform vec4 frames[3];
uniform vec2 spans[3];
void main() {
	vec2 uv=texCoords;
	vec3 sceneSRGB = texture(screenTexture, uv).rgb;
	float opaqueDepth = texture(depthTexture, uv).r;
	float currentDepth = min(opaqueDepth, texture(liquidDepth, uv).r);
	float linearDepth = linearizeDepth(currentDepth);

	if (isInLava) {
		float fog=1.0-0.08*exp(-1.2*min(linearDepth,30.0));
		vec3 lavaTint=vec3(0.62,0.07,0.008);
		FragColor=vec4(mix(sceneSRGB*vec3(0.8,0.18,0.025),lavaTint,fog),1.0);
		return;
	}
	if (liveViews!=0 && isUnderwater==0) {
		vec4 v=inverseProjection*vec4(texCoords*2.-1.,currentDepth*2.-1.,1.);
		vec3 hit=viewPos+invViewRot*(v.xyz/v.w);
		for (int i=0; i<3; ++i) {
			if ((liveViews & (1<<i))==0) continue;
			vec3 p=hit-frames[i].xyz;
			if (frames[i].w>0.) p=p.zyx;
			if (abs(p.z)<.02 && abs(p.x)<=spans[i].x && p.y>=0. && p.y<=spans[i].y) {
				FragColor=vec4(sceneSRGB,1.);
				return;
			}
		}
	}
	// Portal interiors already include SSAO. Leave the sky and liquid surfaces alone.
	if (ssaoEnabled && !fullBright && opaqueDepth < 1.0 && opaqueDepth == currentDepth)
		sceneSRGB *= ambientVisibility(linearDepth);
	vec3 finalColor = sceneSRGB;
	if (netherFog.y>0.) {
		vec4 v=inverseProjection*vec4(texCoords*2.-1.,currentDepth*2.-1.,1.);
		float fog=smoothstep(netherFog.x,netherFog.y,length(v.xyz/v.w));
		FragColor=vec4(mix(sceneSRGB,vec3(51.,8.,8.)/255.,fog),1.);
		return;
	}
	if (isUnderwater == 1) {
		float depthMeters = max(0.0, waterHeight - viewPos.y);
		float depthUnder  = smoothstep(UW_MIN_TINT_DEPTH, UW_MAX_TINT_DEPTH, depthMeters);
		vec3 shallowAqua = vec3(0.07, 0.24, 0.28);
		vec3 deepBlue    = vec3(0.00, 0.12, 0.25);
		vec3 uwTint      = mix(shallowAqua, deepBlue, depthUnder);
		uwTint = mix(uwTint, waterClimate.rgb * mix(.65, .29, depthUnder), waterClimate.a);
		uwTint *= underwaterLighting();

		float linDepthUW = linearDepth;

		float depthRamp = pow(depthUnder, UW_DENSITY_EXP);
		float maxPath = mix(80.0, 320.0, depthRamp);
		float effDepth = min(linDepthUW * UW_DISTANCE_SPEED, maxPath);

		float density = mix(UW_DENSITY_BASE * 2.0, UW_DENSITY_DEEP, depthRamp);
		// A light tint is visible even in shallow pools with nearby cave walls.
		float fog = 1.0 - 0.88 * exp(-density * effDepth);

		const float skyDepthStart = 0.995;
		const float skyDepthEnd   = 0.9999;
		float skyRamp  = smoothstep(skyDepthStart, skyDepthEnd, currentDepth);
		float skyAtten = mix(1.0, 0.9, skyRamp);
		fog *= skyAtten;

		float gray = dot(finalColor, vec3(0.299, 0.587, 0.114));
		finalColor = mix(finalColor, vec3(gray), 0.12);
		finalColor = mix(finalColor, uwTint, fog);
	}
	else if (distanceFog)
	{
		// Both the loading frontier and fragment distance are radial world
		// distances, including height and off-center screen positions.
		vec4 viewPosition = inverseProjection * vec4(texCoords * 2.0 - 1.0, currentDepth * 2.0 - 1.0, 1.0);
		float distance = length(viewPosition.xyz / viewPosition.w);
		float fogFar = max(loadedDistance * mix(1.0, 0.3, weatherFog), 1.0);
		float fogNear = fogFar * 0.25;
		float fogRange = max(fogFar - fogNear, 1e-3);

		// Distance beyond the near threshold
		float d = max(0.0, distance - fogNear);

		// Scale extinction with the current frontier, reaching the existing
		// maximum fog amount at the farthest rendered subchunk.
		float fog = 1.0 - exp(-2.0 * d / fogRange);

		// Ease so it doesn’t become dense at fogNear
		float t = clamp(d / max(fogRange, 1e-3), 0.0, 1.0);
		t = t * t * (3.0 - 2.0 * t);
		fog *= t;

		// Never let it get fully opaque
		fog = min(fog, mix(0.78, 0.95, weatherFog));

		vec3 fogLin = pow(fogColor, vec3(2.2));
		if (physicalSky)
			fogLin = pow(sampleSkyView(skyView, invViewRot * (viewPosition.xyz / viewPosition.w)), vec3(2.2));
		// The sky (depth still cleared) is not fogged: the physical sky already is the fog's
		// colour, and fogging it dimmed the stars, moon and aurora behind it while the
		// half-sky pixels on block edges (which take the block's depth) kept them: a bright
		// outline around every silhouette. The gradient sky keeps a light cap for its horizon.
		if (currentDepth >= 1.0)
			fog = physicalSky ? 0.0 : min(fog, SKY_FOG_CAP);

		// Blend
		vec3 sceneLin = pow(sceneSRGB, vec3(2.2));
		vec3 mixedLin  = mix(sceneLin, fogLin, fog);
		vec3 mixedSRGB = pow(mixedLin, vec3(1.0/2.2));
		finalColor = mixedSRGB;
	}
	FragColor = vec4(finalColor, 1.0);
}
