// Scene lighting shared by terrain, entities, leaves and liquids (pulled in with #include,
// Shader.cpp). StoneEngine::setLightingUniforms sets these uniforms.
uniform vec3 lightColor;
uniform vec3 auroraLight; // the northern lights' green fill from the sky, 0 without them
uniform int  timeValue;
uniform vec3 cameraPos;
uniform sampler2DShadow shadowMap;
uniform bool shadowsEnabled; // Settings > Shaders > Shadows: off = fully lit (caves too)
uniform mat4 lightSpaceMatrix;
uniform vec3 sunDir;
uniform float moonLightStrength;
uniform float shadowTexelWorld;
uniform float shadowNear;
uniform float shadowFar;
uniform float shadowBiasSlope;
uniform float shadowBiasConstant;
// Entities cast into their own small map around the camera, redrawn each frame
// (the terrain map is cached and too coarse for a player).
layout(binding = 6) uniform sampler2DShadow entityShadowMap; // own unit: unit 0 holds the terrain texture array
uniform mat4 entityLightSpaceMatrix;
uniform bool entityShadowsEnabled;

// Needs weather_light.glsl included before it (one include level: the Makefile's expand_glsl).
uniform vec3 playerLightPos;
uniform float playerLightRadius;
uniform bool playerLightEnabled;
uniform bool fullBright;

float calculatePlayerLight(vec3 worldPos) {
	if (!playerLightEnabled || playerLightRadius <= 0.0) return 0.0;
	// Fade gently across the full radius, with a smooth slope at both ends.
	float distanceToPlayer = distance(worldPos, playerLightPos);
	return 0.5 * (1.0 - smoothstep(0.0, playerLightRadius, distanceToPlayer));
}

float calculateAmbientLight(float time) {
	const float pi = 3.14159265359;
	const float dayStart = 42000.0;
	const float dayLen   = 86400.0 - dayStart;
	float dayPhase = clamp((time - dayStart) / dayLen, 0.0, 1.0);
	float solar = sin(dayPhase * pi);
	return mix(0.10, 0.35, solar);
}

float calculateSpecularLight(vec3 fragPos, vec3 norm, vec3 lightDir, float specularStrength) {
	vec3 viewDir = normalize(cameraPos - fragPos);
	vec3 reflectDir = reflect(-lightDir, norm);
	float spec = pow(max(dot(viewDir, reflectDir), 0.1), 0.8);
	return specularStrength * spec;
}

float computeShadow(vec3 fragPos, vec3 normal, vec3 lightDir)
{
	if (!shadowsEnabled) return 0.0;
	// At grazing angles a depth bias along the light barely clears a wall.
	// Move the shadow sample outward by one texel, leaving horizontal faces alone.
	float grazing = 1.0 - abs(dot(normal, lightDir));
	vec3 offset = vec3(normal.x, 0.0, normal.z) * shadowTexelWorld * grazing;
	vec4 fragPosLightSpace = lightSpaceMatrix * vec4(fragPos + offset, 1.0);
	vec3 proj = fragPosLightSpace.xyz / fragPosLightSpace.w;
	proj = proj * 0.5 + 0.5;

	// Past the map (SHADOW_DISTANCE_CHUNKS): lit, faded in over its outer rim.
	float rim = max(abs(proj.x - 0.5), abs(proj.y - 0.5)) * 2.0;
	if (rim >= 1.0) return 0.0;
	if (proj.z < 0.0 || proj.z > 1.0)
		return 1.0;

	vec3 n = normalize(normal);
	vec3 l = normalize(lightDir);
	float ndotl = max(dot(n, l), 0.0);

	float biasWorld = shadowBiasConstant + shadowBiasSlope * (1.0 - ndotl);
	biasWorld = max(biasWorld * shadowTexelWorld, 0.0005);
	float biasDepth = biasWorld / max(shadowFar - shadowNear, 1e-4);

	vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0));
	float samples = 0.0;
	for (int x = -1; x <= 1; ++x)
	for (int y = -1; y <= 1; ++y) {
		vec2 offset = vec2(float(x), float(y)) * texelSize;
		samples += 1.0 - texture(shadowMap, vec3(proj.xy + offset, proj.z - biasDepth));
	}
	return samples / 9.0 * (1.0 - smoothstep(0.85, 1.0, rim));
}

float computeEntityShadow(vec3 fragPos)
{
	if (!shadowsEnabled || !entityShadowsEnabled) return 0.0;
	vec3 proj = (entityLightSpaceMatrix * vec4(fragPos, 1.0)).xyz * 0.5 + 0.5;
	if (any(lessThan(proj, vec3(0.0))) || any(greaterThan(proj, vec3(1.0)))) return 0.0;
	vec2 texelSize = 1.0 / vec2(textureSize(entityShadowMap, 0));
	float samples = 0.0;
	for (int x = -1; x <= 1; ++x)
	for (int y = -1; y <= 1; ++y)
		samples += 1.0 - texture(entityShadowMap, vec3(proj.xy + vec2(x, y) * texelSize, proj.z - 0.0005));
	return samples / 9.0;
}

// Sparse world-space light field rebuilt when lava geometry changes. Entries
// point to exposed face centers; falloff is evaluated at the actual fragment.
layout(std430,binding=13) readonly buffer LavaLightCells { ivec4 lavaCells[]; };
layout(std430,binding=14) readonly buffer LavaLightEmitters { vec4 lavaFaces[]; };
uniform int lavaLightMask;
uint lavaHash(ivec3 p) {
	uint h=uint(p.x)*73856093u ^ uint(p.y)*19349663u ^ uint(p.z)*83492791u;
	h^=h>>16; h*=0x7feb352du; h^=h>>15;
	return h;
}
int lavaEmitterAt(ivec3 p) {
	uint index=lavaHash(p)&uint(lavaLightMask);
	for (int probe=0;probe<16;++probe) {
		ivec4 cell=lavaCells[index];
		if (cell.w==0) return -1;
		if (all(equal(cell.xyz,p))) return cell.w-1;
		index=(index+1u)&uint(lavaLightMask);
	}
	return -1;
}
uniform float netherAmbient;
uniform vec3 renderOrigin;
vec3 lavaRadiance(vec3 worldPos) {
	if (lavaLightMask<=0) return vec3(0.0);
	ivec3 base=ivec3(floor(worldPos-vec3(0.5))) + ivec3(renderOrigin);
	vec3 light=vec3(0.0);
	for (int z=0;z<2;++z) for (int y=0;y<2;++y) for (int x=0;x<2;++x) {
		int emitter=lavaEmitterAt(base+ivec3(x,y,z));
		if (emitter<0) continue;
		float d=distance(worldPos,lavaFaces[emitter].xyz - renderOrigin);
		float level=lavaFaces[emitter].w;
		vec3 color=level==-11.0 ? vec3(.45,.08,.72) :
			level<0.0 ? vec3(1.,.53,.14) : level>0.0 ? vec3(.64,1.0,.38)*(level/15.0) : vec3(1.0,.28,.04);
		light=max(light,color*0.85*(1.0-smoothstep(0.0,4.0,d)));
	}
	return light;
}

// Light reaching a surface at fragPos with normal norm: multiply the albedo by it.
vec3 sceneLight(vec3 fragPos, vec3 norm, float specularStrength, float moonStrength, out float directVisibility) {
	directVisibility = 1.0;
	if (netherAmbient>0.) {
		float face=.84+.16*norm.y+.06*abs(norm.x);
		return vec3(netherAmbient*face+calculatePlayerLight(fragPos)) + lavaRadiance(fragPos);
	}
	vec3 lightDir = normalize(sunDir.y >= 0.0 ? sunDir : -sunDir);

	float ambient  = calculateAmbientLight(timeValue);
	float diffuse  = max(dot(norm, lightDir), 0.0);
	float specular = diffuse > 0.0 ? calculateSpecularLight(fragPos, norm, lightDir, specularStrength) : 0.0;

	const float pi = 3.14159265359;
	const float dayStart = 42000.0;
	const float dayLen   = 86400.0 - dayStart;
	float dayPhase = clamp((timeValue - dayStart) / dayLen, 0.0, 1.0);
	float sunAmt = smoothstep(0.0, 0.15, sin(dayPhase * pi));
	float moonAmt = moonStrength * smoothstep(0.0,0.15,-sunDir.y);
	float diffuseFactor = 0.2 * (sunAmt+moonAmt);

	float playerLight = calculatePlayerLight(fragPos);
	// Only terrain can put a surface indoors. Applying the cave ambient
	// floor to a passing player would brighten their silhouette at night.
	float visibility = 1.0 - computeShadow(fragPos, norm, lightDir);
	float entityVisibility = 1.0 - computeEntityShadow(fragPos);
	float skyFill = (mix(0.008, ambient * 0.6 + 0.1, sunAmt) + 0.15 * moonAmt) * weatherSkyLight();
	float cloudLight = cloudSunLight(fragPos);
	diffuse *= cloudLight;
	specular *= cloudLight;
	// A little scattered daylight softens surface shadows. Probe above low
	// occluders; a cave roof still blocks this fill. Direct sun stays shadowed.
	float mapWeight = shadowsEnabled ? checkRoof(fragPos, norm, lightDir, playerLightPos, visibility) : 1.0;
	float surfaceFill = 0.0;
	if (mapWeight > 0.0 && visibility < 0.999 && sunAmt > 0.0) {
		float openSky = 1.0 - computeShadow(fragPos + vec3(0,12,0),vec3(0,1,0),lightDir);
		surfaceFill = 0.075 * openSky * mapWeight * sunAmt * (1.0-visibility) * weatherSkyLight();
	}
	// The player blocks direct light but some diffuse sky light remains.
	directVisibility = min(visibility, entityVisibility);
	float skyVisibility = mix(visibility, directVisibility, 0.6);
	float totalLight = clamp(ambientFloor(norm, visibility) + surfaceFill + skyVisibility * skyFill +
		directVisibility * (diffuse * 0.9 * diffuseFactor + specular * 0.5 * (sunAmt+moonAmt)),0.0,1.0) + playerLight;

	return totalLight * lightColor + skyVisibility * auroraLight + lavaRadiance(fragPos) + lightningLight(fragPos, norm);
}

vec3 sceneLight(vec3 fragPos, vec3 norm, float specularStrength) {
	float directVisibility;
	return sceneLight(fragPos, norm, specularStrength, moonLightStrength, directVisibility);
}

vec3 blockLight(vec3 fragPos, vec3 norm, int layer, out float directVisibility) {
	directVisibility = 1.0;
	if (fullBright) return lightColor;
	// Snow and ice have very pale albedos. Soften their moonlight without
	// dimming nearby light sources or changing the rest of the landscape.
	bool frozen = layer == 7 || (layer >= 39 && layer <= 42);
	return sceneLight(fragPos, norm, 0.2, moonLightStrength * (frozen ? 0.4 : 1.0), directVisibility);
}

vec3 blockLight(vec3 fragPos, vec3 norm, int layer) {
	float directVisibility;
	return blockLight(fragPos, norm, layer, directVisibility);
}
