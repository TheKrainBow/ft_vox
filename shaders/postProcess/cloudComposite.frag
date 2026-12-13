#version 430 core
// The clouds (clouds.frag, maybe at half resolution) over the frame.
// Upsampled with depth: where the four nearest cloud texels saw different depths (a
// block's edge against the sky), plain bilinear filtering mixed sky clouds into the
// block and the block's clear air into the sky, a light outline around blocks. There
// the texel whose depth is nearest this pixel's is taken alone.
in vec2 texCoords;
out vec4 FragColor;
uniform sampler2D screenTexture;
uniform sampler2D cloudTexture; // premultiplied colour, coverage
uniform sampler2D depthTexture;
uniform sampler2D liquidDepth;  // as clouds.frag reads it
uniform mat4 inverseProjection;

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

void main()
{
	vec3 scene = texture(screenTexture, texCoords).rgb;
	float here = viewDistance(texCoords);
	vec4 cloud = cloudAt(texCoords, here);
	FragColor = vec4(scene * (1.0 - cloud.a) + cloud.rgb, 1.0);
}
