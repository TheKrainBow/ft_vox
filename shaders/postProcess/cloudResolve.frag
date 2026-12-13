#version 430 core
// Temporal accumulation of the clouds: each frame's raymarch (clouds.frag, jittered
// per frame) blends into the history, reprojected for the camera's rotation. The
// history is clamped to the new frame's 3x3 neighbourhood, so it cannot ghost. Only
// neighbours at about this texel's depth count: at a block's (or the held item's)
// edge the block's clear air widened the range, so a sky texel kept the "no cloud"
// it had while the edge covered it, the bright sky showing as an outline.
in vec2 texCoords;
out vec4 FragColor;
uniform sampler2D current; // premultiplied colour, coverage
uniform sampler2D history;
uniform bool historyValid;
uniform mat4 inverseProjection;
uniform mat3 invViewRot;
uniform mat4 prevViewProj; // last frame's projection x view rotation (no translation: clouds are far)
uniform sampler2D depthTexture;
uniform sampler2D liquidDepth; // as clouds.frag reads it

float viewDistance(vec2 uv)
{
	float d = min(texture(depthTexture, uv).r, texture(liquidDepth, uv).r);
	if (d >= 0.99999) return 1e9; // the sky
	vec4 v = inverseProjection * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
	return length(v.xyz / v.w);
}

void main()
{
	vec4 c = texture(current, texCoords);
	if (!historyValid) { FragColor = c; return; }
	vec2 texel = 1.0 / vec2(textureSize(current, 0));
	float here = viewDistance(texCoords);
	// At a silhouette (a neighbour at another depth) no history: reprojected for
	// rotation only, it may hold the block's clear air from where the edge was, and the
	// clamp range of the noisy raymarch let it through as specks. There the frame's own
	// texels at this depth in the 5x5 are averaged instead.
	vec4 lo = c, hi = c, sum = vec4(0.0);
	int same = 0;
	bool edge = false;
	for (int y = -2; y <= 2; ++y)
		for (int x = -2; x <= 2; ++x) {
			vec2 uv = texCoords + vec2(x, y) * texel;
			float d = viewDistance(uv);
			bool near = abs(x) <= 1 && abs(y) <= 1;
			if (abs(d - here) / min(d, here) > 0.1) { edge = edge || near; continue; }
			vec4 s = texture(current, uv);
			sum += s, ++same;
			if (near) lo = min(lo, s), hi = max(hi, s);
		}
	if (edge) { FragColor = sum / float(same); return; }
	vec4 v = inverseProjection * vec4(texCoords * 2.0 - 1.0, 1.0, 1.0);
	vec3 dir = invViewRot * (v.xyz / v.w);
	vec4 clip = prevViewProj * vec4(dir, 0.0);
	vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
	if (clip.w <= 0.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) { FragColor = c; return; }
	FragColor = mix(clamp(texture(history, uv), lo, hi), c, 0.1);
}
