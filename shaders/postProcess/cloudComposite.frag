#version 430 core
// The clouds (clouds.frag, maybe at half resolution) over the frame.
// Upsampled with depth: where the four nearest cloud texels saw different depths (a
// block's edge against the sky), plain bilinear filtering mixed sky clouds into the
// block and the block's clear air into the sky, a light outline around blocks. There
// the texel whose depth is nearest this pixel's is taken alone.
// MSAA edge pixels are part sky in colour but keep one depth sample: one that says
// "block" got no cloud, its share of sky undimmed (an outline again, bright when a
// cloud hides an aurora). Such a pixel next to the sky: its sky share f, from where
// its colour lies between the sky beside it and the block on the other side, gets
// that sky's cloud: the sky part S*f is dimmed by the coverage, the cloud's light added.
// MSAA only, and only when the colour does lie between the two: without it no pixel
// is part sky, and the block's texture noise read as a sky share left light dots.
in vec2 texCoords;
out vec4 FragColor;
uniform sampler2D screenTexture;
uniform sampler2D cloudTexture; // premultiplied colour, coverage
uniform sampler2D depthTexture;
uniform sampler2D liquidDepth;  // as clouds.frag reads it
uniform mat4 inverseProjection;
uniform bool msaa;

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
	vec3 result = scene * (1.0 - cloud.a) + cloud.rgb;
	if (msaa && here < SKY) {
		vec2 px = 1.0 / vec2(textureSize(screenTexture, 0));
		// Diagonals too: on a slanted edge some pixels touch the sky only at a corner.
		const vec2 OFFSETS[8] = vec2[](vec2(1, 0), vec2(-1, 0), vec2(0, 1), vec2(0, -1),
			vec2(1, 1), vec2(-1, -1), vec2(1, -1), vec2(-1, 1));
		for (int i = 0; i < 8; ++i) {
			vec2 uv = texCoords + OFFSETS[i] * px;
			if (viewDistance(uv) != SKY) continue;
			vec3 sky = texture(screenTexture, uv).rgb; // before the clouds
			float f = 0.5; // a sliver with sky on both sides: no block colour to compare with
			if (viewDistance(texCoords - OFFSETS[i] * px) < SKY) {
				vec3 block = texture(screenTexture, texCoords - OFFSETS[i] * px).rgb;
				vec3 span = sky - block;
				f = 0.0;
				if (dot(span, span) > 1e-4) {
					f = clamp(dot(scene - block, span) / dot(span, span), 0.0, 1.0);
					if (length(scene - (block + f * span)) > 0.25 * length(span)) f = 0.0; // off the line: noise, not a blend
				}
			}
			if (f < 0.1) break;
			vec4 skyCloud = cloudAt(uv, SKY);
			result = max(result - f * skyCloud.a * sky + f * skyCloud.rgb, vec3(0.0));
			break;
		}
	}
	FragColor = vec4(result, 1.0);
}
