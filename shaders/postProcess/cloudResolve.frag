#version 430 core
// Temporal accumulation of the clouds: each frame's raymarch (clouds.frag, jittered
// per frame) blends into the history, reprojected for the camera's rotation. The
// history is clamped to the new frame's 3x3 neighbourhood, so it cannot ghost.
in vec2 texCoords;
out vec4 FragColor;
uniform sampler2D current; // premultiplied colour, coverage
uniform sampler2D history;
uniform bool historyValid;
uniform mat4 inverseProjection;
uniform mat3 invViewRot;
uniform mat4 prevViewProj; // last frame's projection x view rotation (no translation: clouds are far)

void main()
{
	vec4 c = texture(current, texCoords);
	if (!historyValid) { FragColor = c; return; }
	vec2 texel = 1.0 / vec2(textureSize(current, 0));
	vec4 lo = c, hi = c;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			vec4 s = texture(current, texCoords + vec2(x, y) * texel);
			lo = min(lo, s), hi = max(hi, s);
		}
	vec4 v = inverseProjection * vec4(texCoords * 2.0 - 1.0, 1.0, 1.0);
	vec3 dir = invViewRot * (v.xyz / v.w);
	vec4 clip = prevViewProj * vec4(dir, 0.0);
	vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
	if (clip.w <= 0.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) { FragColor = c; return; }
	FragColor = mix(clamp(texture(history, uv), lo, hi), c, 0.1);
}
