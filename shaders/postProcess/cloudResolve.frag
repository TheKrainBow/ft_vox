#version 430 core
// Temporal accumulation of the clouds: each frame's raymarch (clouds.frag, jittered
// per frame) blends into the history, reprojected for the camera's rotation. The
// history is clamped to the new frame's 3x3 neighbourhood (5x5 if sparse), so it cannot ghost. Only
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
	// Too few such neighbours (right at a silhouette): the range shrank to this frame's
	// own noisy raymarch and showed as specks; then the 5x5 counts too.
	vec4 lo = c, hi = c;
	int found = 0;
	for (int ring = 1; ring <= 2 && found < 4; ++ring)
		for (int y = -ring; y <= ring; ++y)
			for (int x = -ring; x <= ring; ++x) {
				if (max(abs(x), abs(y)) != ring) continue; // this ring only
				vec2 uv = texCoords + vec2(x, y) * texel;
				float d = viewDistance(uv);
				if (abs(d - here) / min(d, here) > 0.1) continue;
				vec4 s = texture(current, uv);
				lo = min(lo, s), hi = max(hi, s);
				++found;
			}
	vec4 v = inverseProjection * vec4(texCoords * 2.0 - 1.0, 1.0, 1.0);
	vec3 dir = invViewRot * (v.xyz / v.w);
	vec4 clip = prevViewProj * vec4(dir, 0.0);
	vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
	if (clip.w <= 0.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) { FragColor = c; return; }
	FragColor = mix(clamp(texture(history, uv), lo, hi), c, 0.1);
}
