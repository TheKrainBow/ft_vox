#version 430 core

// ============================================================================
// TWEAKABLES CONSTANTS
// ============================================================================
// Waves (matches simple sin/cos surface)
const float WAVE_FREQ            = 0.001;
const float WAVE_AMP             = 0.03;
const float WAVE_SPEED           = 0.01;

// Normal-map ripples
const float RIPPLE_UV_SCALE         = 0.05;
const float RIPPLE_SCROLL_X         = 0.0002;
const float RIPPLE_SCROLL_Y         = 0.00015;
const float RIPPLE_STRENGTH         = 0.05;   // 0..1, blend toward up-vector to soften
const float NORMAL_Z_ATTENUATION    = 0.10;   // <1 flattens screen-space Z wobble

// Second ripple layer to reduce tiling/repetition
const float RIPPLE2_UV_SCALE    = 0.020;   // larger ripples
const float RIPPLE2_SCROLL_X    = -0.00012;
const float RIPPLE2_SCROLL_Y    =  0.00009;
const float RIPPLE_LERP         = 0.50;   // 0..1 blend of layer1→layer2

// Reflection + colors
const float REFLECT_DISTANCE    = 5000.0;
uniform vec3 skyColor;
const vec3  BLUE_TINT           = vec3(0.10, 0.20, 0.50);
const vec3  WATER_BASE          = vec3(0.07, 0.14, 0.55);
const vec3  UNDERWATER_COLOR    = vec3(0.00, 0.10, 0.30);

// Distance → color gradient (near = turquoise, far = deep blue)
const vec3  NEAR_TURQUOISE      = vec3(0.07, 0.24, 0.28);
const vec3  FAR_DEEP_BLUE       = vec3(0.02, 0.07, 0.18);
// Debug wireframe color: bright, saturated blue for high visibility
const vec3  DEBUG_WIREFRAME_BLUE = vec3(0.12, 0.55, 1.00);
const float TINT_NEAR_DIST      = 5.0;   // start of fade (meters)
const float TINT_FAR_DIST       = 50.0;  // end of fade (meters)

// Height fade (weakens reflection as camera rises above the surface)
const float HEIGHT_FADE_RANGE   = 25.0;
const float HEIGHT_FADE_MAX     = 0.80;

// Small brightness lift from normal B channel (micro-variation)
const float NORMAL_OFFSET_SCALE = 0.20;

// Fresnel / overall reflection strength
const float FRESNEL_F0              = 0.02; // ~2% for water
const float REFLECTION_STRENGTH_CAP = 0.65; // clamp max reflection contribution
const float REFLECTION_BLUE_MIX     = 0.10; // bias reflection slightly toward blue

// Optional tweaks
const bool  USE_FRAGMENT_Y_WAVE = false; // add per-fragment Y wave (keep false if vertex animates)

// Optional tonemapping for reflection (kept OFF to avoid gray look)
const bool  USE_REFLECTION_TONE = false;
const float REFLECTION_GAMMA    = 1.60;   // used only if USE_REFLECTION_TONE = true
const float REFLECTION_SCALE    = 0.65;   // used only if USE_REFLECTION_TONE = true

// Final alpha
const float ALPHA_NEAR_VALUE    = 0.80;
const float ALPHA_FAR_VALUE     = 0.90;
const float ALPHA_NEAR_DIST     = 5.0;
const float ALPHA_FAR_DIST      = 50.0;

// ============================================================================
// REQUIRED UNIFORMS
// ============================================================================
in vec3 FragPos;
in vec3 Normal; // face normal from geometry (world space)
in vec2 TexCoord;
flat in int TextureID;

uniform sampler2DArray textureArray;
uniform sampler2D normalMap;

uniform vec3  viewPos;
uniform vec3  lightColor;
uniform float time;
uniform bool  waterEffects; // Settings > Shaders: waves, ripples and reflection
uniform mat4  view;         // rotation-only (unchanged)
uniform int   isUnderwater;
uniform bool  peelLiquidLayer;
layout(binding = 6) uniform sampler2D nearestLiquidDepth;
uniform float waterHeight;
uniform bool  showtrianglemesh; // debugging: true -> force deep blue, no reflections

// Planar reflection
uniform sampler2D planarTexture;
uniform mat4  planarView;
uniform mat4  planarProjection;

out vec4 FragColor;

uniform vec3 playerLightPos;
uniform float playerLightRadius;
uniform bool playerLightEnabled;
uniform bool fullBright;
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

float celestialVisibility(vec3 worldPos, vec3 normal) {
	if (!shadowsEnabled) return 1.0;
	vec4 clip = lightSpaceMatrix * vec4(worldPos, 1.0);
	vec3 p = clip.xyz / clip.w * 0.5 + 0.5;
	// Past the map (SHADOW_DISTANCE_CHUNKS): lit, faded in over its outer rim.
	float rim = max(abs(p.x - 0.5), abs(p.y - 0.5)) * 2.0;
	if (rim >= 1.0) return 1.0;
	if (p.z < 0.0 || p.z > 1.0) return 0.0;
	float ndotl = max(dot(normalize(normal), normalize(sunDir.y >= 0.0 ? sunDir : -sunDir)), 0.0);
	float bias = max((shadowBiasConstant + shadowBiasSlope * (1.0-ndotl)) * shadowTexelWorld, 0.0005);
	bias /= max(shadowFar-shadowNear, 0.0001);
	vec2 texel = 1.0 / vec2(textureSize(shadowMap, 0));
	float visible = 0.0;
	for (int x=-1; x<=1; ++x) for (int y=-1; y<=1; ++y)
		visible += texture(shadowMap, vec3(p.xy + vec2(x,y)*texel, p.z-bias));
	return mix(visible / 9.0, 1.0, smoothstep(0.85, 1.0, rim));
}

float calculatePlayerLight(vec3 worldPos) {
	if (!playerLightEnabled || playerLightRadius <= 0.0) return 0.0;
	// Fade gently across the full radius, with a smooth slope at both ends.
	float distanceToPlayer = distance(worldPos, playerLightPos);
	return 0.5 * (1.0 - smoothstep(0.0, playerLightRadius, distanceToPlayer));
}

// ============================================================================
// Helpers
// ============================================================================
float fresnelSchlick(float cosTheta, float F0) {
	return F0 + (1.0 - F0) * pow(max(1.0 - cosTheta, 0.0), 5.0);
}

float calcWave(vec3 pos) {
	if (!waterEffects) return 0.0;
	float px = pos.x * WAVE_FREQ + time * WAVE_SPEED;
	float pz = pos.z * WAVE_FREQ + time * WAVE_SPEED * 0.8;
	float w  = sin(px) + cos(pz);
	return 0.5 * WAVE_AMP * w;
}

float computeHeightFade(vec3 cam, vec3 frag) {
	float cameraHeight = cam.y - frag.y;
	float base = 1.0 - (cameraHeight / HEIGHT_FADE_RANGE);
	return clamp(base, 0.0, HEIGHT_FADE_MAX);
}

struct NormalInfo { vec3 normal; float offset; };

NormalInfo computeWaterNormal(vec3 fragPos) {
	if (!waterEffects) return NormalInfo(vec3(0.0, 1.0, 0.0), 0.0);
	vec2 uv1 = fragPos.xz * RIPPLE_UV_SCALE
				+ vec2(time * RIPPLE_SCROLL_X, time * RIPPLE_SCROLL_Y);
	vec2 uv2 = fragPos.xz * RIPPLE2_UV_SCALE
				+ vec2(time * RIPPLE2_SCROLL_X, time * RIPPLE2_SCROLL_Y);

	vec3 s1 = texture(normalMap, uv1).rgb;
	vec3 s2 = texture(normalMap, uv2).rgb;

	vec3 n1 = s1 * 2.0 - 1.0;
	vec3 n2 = s2 * 2.0 - 1.0;

	vec3 n = normalize(mix(n1, n2, RIPPLE_LERP));
	n = normalize(mix(vec3(0.0, 1.0, 0.0), n, RIPPLE_STRENGTH));
	n.z *= NORMAL_Z_ATTENUATION;

	NormalInfo info;
	info.normal = n;
	info.offset = ((mix(s1.b, s2.b, RIPPLE_LERP) - 0.5) * NORMAL_OFFSET_SCALE);
	return info;
}

vec2 toUV(vec4 clip, out bool outOfBounds) {
	vec3 ndc = clip.xyz / clip.w;
	vec2 uv  = ndc.xy * 0.5 + 0.5;
	outOfBounds = any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)));
	return uv;
}


vec3 toneReflection(vec3 color) {
	if (!USE_REFLECTION_TONE) return color;
	vec3 toned = pow(max(color, vec3(0.0)), vec3(REFLECTION_GAMMA)) * REFLECTION_SCALE;
	return toned;
}

layout(binding=12) uniform sampler2D oceanTint;
uniform vec2 tintOrigin;
uniform bool hasOceanTint;
vec3 distanceTint(vec3 cam, vec3 frag) {
	float d = length(cam - frag);
	float t = smoothstep(TINT_NEAR_DIST, TINT_FAR_DIST, d); // 0 near → 1 far
	vec3 base=mix(NEAR_TURQUOISE, FAR_DEEP_BLUE, t);
	if (!hasOceanTint) return base;
	vec2 uv=((frag.xz-tintOrigin)/16.0+0.5)/vec2(textureSize(oceanTint,0));
	vec4 sampleColor=texture(oceanTint,uv);
	return mix(base,sampleColor.rgb*(1.0-.45*t),sampleColor.a);
}

float distanceAlpha(vec3 cam, vec3 frag) {
	float d = length(cam - frag);
	float t = smoothstep(ALPHA_NEAR_DIST, ALPHA_FAR_DIST, d); // 0 near → 1 far (clamped)
	return mix(ALPHA_NEAR_VALUE, ALPHA_FAR_VALUE, t);
}

vec3 samplePlanar(vec3 refPointWS, out bool outOfBounds) {
	vec4 c = planarProjection * planarView * vec4(refPointWS, 1.0);
	if (c.w <= 0.0) { outOfBounds = true; return skyColor; }
	vec2 uv = toUV(c, outOfBounds);
	return outOfBounds ? skyColor : texture(planarTexture, uv).rgb;
}

// tiny hash for dithering the seam (breaks the straight line)
float hash12(vec2 p) {
	return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

// Planar sample that also returns UV to allow blurring only near seam
vec3 samplePlanarUV(vec3 refPointWS, out vec2 uv, out bool outOfBounds) {
	vec4 c = planarProjection * planarView * vec4(refPointWS, 1.0);
	if (c.w <= 0.0) { outOfBounds = true; uv = vec2(0.5); return skyColor; }
	uv = toUV(c, outOfBounds);
	return outOfBounds ? skyColor : texture(planarTexture, uv).rgb;
}

vec3 samplePlanarBlur(vec2 uv) {               // very small 5-tap blur
	vec2 texel = 1.0 / vec2(textureSize(planarTexture, 0));
	vec3 c  = texture(planarTexture, uv).rgb;
			c += texture(planarTexture, uv + vec2( texel.x, 0.0)).rgb;
			c += texture(planarTexture, uv + vec2(-texel.x, 0.0)).rgb;
			c += texture(planarTexture, uv + vec2(0.0,  texel.y)).rgb;
			c += texture(planarTexture, uv + vec2(0.0, -texel.y)).rgb;
	return c * 0.2;
}

// ============================================================================
// Main
// ============================================================================
// Sun helper reused for simple leaf lighting (time used as day time)
vec3 computeSunPosition(float t, vec3 camPos) {
	const float pi = 3.14159265359;
	const float radius = 6000.0;
	const float dayStart = 42000.0;
	const float dayLen   = 86400.0 - dayStart;
	const float nightLen = dayStart;
	float angle;
	if (t < dayStart) { float phase = clamp(t / nightLen, 0.0, 1.0); angle = pi + phase * pi; }
	else { float phase = clamp((t - dayStart) / dayLen, 0.0, 1.0); angle = phase * pi; }
	return camPos + vec3(radius * cos(angle), radius * sin(angle), 0.0);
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
vec3 lavaRadiance(vec3 worldPos) {
	if (lavaLightMask<=0) return vec3(0.0);
	ivec3 base=ivec3(floor(worldPos-vec3(0.5)));
	vec3 light=vec3(0.0);
	for (int z=0;z<2;++z) for (int y=0;y<2;++y) for (int x=0;x<2;++x) {
		int emitter=lavaEmitterAt(base+ivec3(x,y,z));
		if (emitter<0) continue;
		float d=distance(worldPos,lavaFaces[emitter].xyz);
		float level=lavaFaces[emitter].w;
		vec3 color=level>0.0 ? vec3(.64,1.0,.38)*(level/15.0) : vec3(1.0,.28,.04);
		light=max(light,color*0.85*(1.0-smoothstep(0.0,4.0,d)));
	}
	return light;
}

void main() {
	// Non-water transparent surfaces (e.g., leaves) rendered with terrain atlas
	if (TextureID != 6 && TextureID != 15 && TextureID != 39) {
		vec4 tex = texture(textureArray, vec3(TexCoord, TextureID));
		// Masked alpha: discard fully/mostly transparent texels so depth works
		if (tex.a < 0.5) discard;
		vec3 sunPos = computeSunPosition(time, viewPos);
		vec3 L = normalize(sunPos - FragPos);
		vec3 N = normalize(Normal);
		// Terrain-like lighting mix
		float diffuse = max(dot(N, L), 0.0);
		// Day progression for diffuse scale (match terrain.frag conceptually)
		const float pi = 3.14159265359;
		const float dayStart = 42000.0;
		const float dayLen   = 86400.0 - dayStart;
		float dayPhase = clamp((time - dayStart) / dayLen, 0.0, 1.0);
		float sun = sin(dayPhase * pi);
		sun = smoothstep(0.0, 0.15, sun);
		float ambient = mix(0.10, 0.35, sun); // darker nights, brighter days
		float finalDiffuse = diffuse * 0.9 * (0.2 * sun);
		float totalLight = clamp(ambient * 0.6 + finalDiffuse + 0.1, 0.0, 1.0) + calculatePlayerLight(FragPos);
		vec3 color = tex.rgb * lightColor * totalLight;
		FragColor = vec4(color, 1.0);
		return;
	}
	// Debug/wireframe mode: bright, saturated blue for clear visibility
	if (showtrianglemesh) {
		FragColor = vec4(TextureID == 15 ? vec3(1.0,0.25,0.02) : DEBUG_WIREFRAME_BLUE, 1.0);
		return;
	}
	if (peelLiquidLayer) {
		ivec2 pixel = ivec2(gl_FragCoord.xy);
		float nearest = texelFetch(nearestLiquidDepth, pixel, 0).r;
		// Allow for rounding when the first pass stores depth as D24.
		if (gl_FragCoord.z - nearest <= 0.5 / 16777215.0)
			discard;
	}
	if (TextureID == 15) {
		// Same ripple texture and distance fade as water, with emissive lava tint.
		float tint = smoothstep(TINT_NEAR_DIST,TINT_FAR_DIST,distance(viewPos,FragPos));
		vec3 color = mix(vec3(1.0,0.30,0.015),vec3(0.52,0.035,0.006),tint);
		NormalInfo ripple=computeWaterNormal(FragPos);
		float faceShade=0.80+0.20*max(normalize(Normal).y,0.0);
		color=clamp((color+ripple.offset*0.35)*faceShade,0.0,1.0);
		FragColor=vec4(color,1.0); // opaque: nothing shows through lava
		return;
	}
	vec3 waveFragPos = FragPos;
	if (USE_FRAGMENT_Y_WAVE) {
		waveFragPos.y += calcWave(FragPos);
	}
	float sunAmount = smoothstep(0.0, 0.15, sunDir.y);
	float moonAmount = moonLightStrength * smoothstep(0.0,0.15,-sunDir.y);
	float exposure = fullBright ? 1.0 : (sunAmount+moonAmount) * celestialVisibility(FragPos, Normal);
	float diffuse = max(dot(normalize(Normal), normalize(sunDir.y >= 0.0 ? sunDir : -sunDir)), 0.0);
	float waterLight = fullBright ? 1.0 : 0.025 + exposure * (0.55 + 0.37 * diffuse) + calculatePlayerLight(FragPos);

	vec3 viewDir = normalize(waveFragPos - viewPos);
	if (TextureID == 39) {
		vec3 tex = texture(textureArray, vec3(TexCoord, TextureID)).rgb;
		FragColor = vec4(tex * (lightColor * waterLight + lavaRadiance(FragPos)), .68);
		return;
	}
	NormalInfo nfo = computeWaterNormal(waveFragPos);
	// Orient ripples and reflections to the actual sloped surface.
	vec3 surfaceNormal = normalize(Normal);
	vec3 tangent = normalize(abs(surfaceNormal.x) < 0.9 ?
	    cross(vec3(1,0,0), surfaceNormal) : cross(vec3(0,0,1), surfaceNormal));
	vec3 bitangent = cross(surfaceNormal, tangent);
	nfo.normal = normalize(tangent * nfo.normal.x + surfaceNormal * nfo.normal.y +
	                       bitangent * nfo.normal.z);
	float heightFade = computeHeightFade(viewPos, waveFragPos);

	// Reflection ray/project
	vec3 reflectedDir   = reflect(viewDir, nfo.normal);
	vec3 reflectedPoint = waveFragPos + reflectedDir * REFLECT_DISTANCE;

	// Determine base reflection color
	vec3 reflectedBase;
	bool oobPlanar = false; vec2 uvPlanar; vec3 planarCol = samplePlanarUV(reflectedPoint, uvPlanar, oobPlanar);
	reflectedBase = oobPlanar ? skyColor : planarCol;
	

	vec3 reflection = mix(reflectedBase, BLUE_TINT, REFLECTION_BLUE_MIX);
	reflection = toneReflection(reflection);

	float cosTheta = max(dot(-viewDir, nfo.normal), 0.0);
	float fres     = fresnelSchlick(cosTheta, FRESNEL_F0);

	float baseStrength = clamp(fres * heightFade, 0.0, 1.0);
	float reflMix      = baseStrength * REFLECTION_STRENGTH_CAP;
	// The ocean reflection and sky fallback must not glow inside a shaded cave.
	reflMix *= exposure;

	// Disable reflections on downward and side faces.
	// Keep reflections only for upward-facing surfaces (Ny sufficiently positive).
	float ny = normalize(Normal).y;
	if (ny < 0.5 || !waterEffects) {
		reflMix = 0.0;
	}

	vec3 finalColor;
	if (isUnderwater == 1)
	{
		vec3 baseTintUW = distanceTint(viewPos, waveFragPos);
		finalColor = baseTintUW;
		finalColor += nfo.offset;
		finalColor = clamp(finalColor, 0.0, 1.0);
	}
	else
	{
		finalColor  = mix(WATER_BASE, reflection, reflMix);
		finalColor += nfo.offset;
		finalColor  = clamp(finalColor, 0.0, 1.0);
	}

	float alpha = distanceAlpha(viewPos, waveFragPos);
	if (isUnderwater == 1) {
		float depthUnder = clamp((waterHeight - viewPos.y) / 30.0, 0.0, 1.0);
		float cosThetaUW = max(dot(-viewDir, nfo.normal), 0.0);
		float viewFactor = 1.0 - cosThetaUW;
		float alphaUW = mix(0.25, 0.60, depthUnder);
		alphaUW *= mix(0.60, 1.00, viewFactor);
		alphaUW = clamp(alphaUW, 0.15, 0.70);
		finalColor *= lightColor * waterLight;
		finalColor += distanceTint(viewPos,waveFragPos)*lavaRadiance(waveFragPos);
		FragColor = vec4(finalColor, alphaUW);
		return;
	}

	vec3 baseTint = distanceTint(viewPos, waveFragPos);
	finalColor    = mix(baseTint, reflection, reflMix);
	finalColor *= lightColor * waterLight;
	finalColor += baseTint*lavaRadiance(waveFragPos);
	FragColor     = vec4(finalColor, alpha);
}
