#version 430 core
// Glare when looking toward the sun (after the clouds): a bright veil over the
// whole frame, strongest around the sun, as much as the sun is seen (terrain and
// clouds in front of it cut it).
in vec2 texCoords;
out vec4 FragColor;

uniform sampler2D screenTexture;
uniform sampler2D depthTexture;
uniform sampler2D cloudTexture; // this frame's clouds: alpha = coverage
uniform bool hasClouds;
uniform vec2 sunScreen;  // the sun on the screen (uv)
uniform float strength;  // 0..1 from the CPU: sun height, how far it is from the view's centre
uniform vec3 tint;

float seen(vec2 uv)
{
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
	float sky = texture(depthTexture, uv).r >= 0.99999 ? 1.0 : 0.0;
	return hasClouds ? sky * (1.0 - texture(cloudTexture, uv).a) : sky;
}

void main()
{
	vec3 color = texture(screenTexture, texCoords).rgb;
	if (strength <= 0.0) { FragColor = vec4(color, 1.0); return; }
	// How much of the sun's disc is visible: 9 taps over it.
	vec2 size = vec2(textureSize(screenTexture, 0));
	vec2 r = vec2(0.012 * size.y / size.x, 0.012);
	float visible = 0.0;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x)
			visible += seen(sunScreen + vec2(x, y) * r);
	visible /= 9.0;
	float glare = strength * visible;
	vec2 d = (texCoords - sunScreen) * vec2(size.x / size.y, 1.0);
	float veil = 0.18 + 0.82 * exp(-dot(d, d) * 7.0);
	color += tint * glare * veil * 0.55;
	// The eye is dazzled: the dark parts lift and colours wash out a little.
	color = mix(color, vec3(dot(color, vec3(0.299, 0.587, 0.114))), glare * 0.25);
	FragColor = vec4(color, 1.0);
}
