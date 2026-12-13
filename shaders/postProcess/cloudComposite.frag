#version 430 core
// The clouds (clouds.frag, maybe at half resolution) over the frame.
// Upsampled with depth: where the four nearest cloud texels saw different depths (a
// block's edge against the sky), plain bilinear filtering mixed sky clouds into the
// block and the block's clear air into the sky, a light outline around blocks. There
// the texel whose depth is nearest this pixel's is taken alone.
// With MSAA an edge pixel is part sky but its resolved depth is one sample: one that
// says "block" left the sky share without cloud (a bright line, an aurora behind).
// The share f is counted in the multisample depth; that share takes the sky's cloud
// (its raw sky colour from a sky pixel beside it), the rest the block's.
in vec2 texCoords;
out vec4 FragColor;
uniform sampler2D screenTexture;
uniform sampler2D cloudTexture; // premultiplied colour, coverage
uniform sampler2D depthTexture;
uniform sampler2D liquidDepth;  // as clouds.frag reads it
uniform mat4 inverseProjection;
uniform sampler2DMS msDepth;
uniform int msaaSamples; // 0: no multisample depth

const float SKY = 1e9;

float viewDistance(vec2 uv)
{
	float d = min(texture(depthTexture, uv).r, texture(liquidDepth, uv).r);
	if (d >= 0.99999) return SKY;
	vec4 v = inverseProjection * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
	return length(v.xyz / v.w);
}

vec4 cloudAt(vec2 uv, float here)
{
	vec2 size = vec2(textureSize(cloudTexture, 0));
	ivec2 base = ivec2(floor(uv * size - 0.5));
	float worst = 0.0, best = 1e30;
	ivec2 nearest = base;
	for (int i = 0; i < 4; ++i) {
		ivec2 t = clamp(base + ivec2(i & 1, i >> 1), ivec2(0), ivec2(size) - 1);
		float d = viewDistance((vec2(t) + 0.5) / size); // the depth that texel's raymarch stopped at
		float diff = abs(d - here) / min(d, here);
		worst = max(worst, diff);
		if (diff < best) best = diff, nearest = t;
	}
	if (worst < 0.1) return texture(cloudTexture, uv);
	// A block pixel whose four texels all saw the sky (its outermost row at half
	// resolution): their clouds are not in front of it.
	if (best >= 0.1 && here < SKY) return vec4(0.0);
	return texelFetch(cloudTexture, nearest, 0);
}

// The cloud of the nearest texel in a 4x4 window that saw the sky: at a silhouette
// the four bilinear ones may all have sampled a pixel whose one depth sample is block.
vec4 skyCloudNear(vec2 uv)
{
	vec2 size = vec2(textureSize(cloudTexture, 0));
	vec2 p = uv * size - 0.5;
	ivec2 base = ivec2(floor(p)) - 1;
	float best = 1e30;
	vec4 cloud = cloudAt(uv, SKY);
	for (int y = 0; y < 4; ++y)
		for (int x = 0; x < 4; ++x) {
			ivec2 t = clamp(base + ivec2(x, y), ivec2(0), ivec2(size) - 1);
			if (viewDistance((vec2(t) + 0.5) / size) != SKY) continue;
			float d = dot(vec2(t) - p, vec2(t) - p);
			if (d < best) best = d, cloud = texelFetch(cloudTexture, t, 0);
		}
	return cloud;
}

void main()
{
	vec3 scene = texture(screenTexture, texCoords).rgb;
	float here = viewDistance(texCoords);
	int sky = 0;
	for (int i = 0; i < msaaSamples; ++i)
		sky += texelFetch(msDepth, ivec2(gl_FragCoord.xy), i).r >= 0.99999 ? 1 : 0;
	if (sky == 0 || sky == msaaSamples) {
		vec4 cloud = cloudAt(texCoords, here);
		FragColor = vec4(scene * (1.0 - cloud.a) + cloud.rgb, 1.0);
		return;
	}
	float f = float(sky) / float(msaaSamples);
	vec3 skyColour = scene;
	vec2 px = 1.0 / vec2(textureSize(screenTexture, 0));
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			vec2 uv = texCoords + vec2(x, y) * px;
			if (skyColour == scene && viewDistance(uv) == SKY) skyColour = texture(screenTexture, uv).rgb;
		}
	vec4 blockCloud = here < SKY ? cloudAt(texCoords, here) : vec4(0.0);
	vec4 skyCloud = skyCloudNear(texCoords);
	FragColor = vec4(max(scene * (1.0 - blockCloud.a) + blockCloud.rgb + f * (skyCloud.rgb - skyCloud.a * skyColour), vec3(0.0)), 1.0);
}
