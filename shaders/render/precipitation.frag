#version 430 core
in vec2 vCorner;
in float vAlpha;
flat in int vSnow;
out vec4 FragColor;
uniform float lightLevel; // daylight under the weather, 0..1

void main()
{
	if (vSnow == 1) {
		vec2 c = vec2(vCorner.x, vCorner.y * 2.0 - 1.0);
		float round = 1.0 - smoothstep(0.6, 1.0, length(c));
		FragColor = vec4(vec3(0.95) * lightLevel, 0.85 * round * vAlpha);
	} else {
		float across = 1.0 - abs(vCorner.x);
		FragColor = vec4(vec3(0.70, 0.75, 0.85) * lightLevel, 0.35 * across * vAlpha);
	}
}
