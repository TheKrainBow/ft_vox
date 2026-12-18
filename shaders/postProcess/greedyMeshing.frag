#version 430 core

out vec4 FragColor;
in vec2 texCoords;

uniform sampler2D screenTexture;
uniform sampler2D depthTexture;
uniform vec2 texelSize;

// Cutout draws mark their pixels with zero alpha. Even partial MSAA coverage
// means this may be a gap in a sprite, not a crack between terrain faces.
float terrainDepth(vec2 uv)
{
	float depth = texture(depthTexture, uv).r;
	if (depth < 1.0 && texture(screenTexture, uv).a < 1.0) return 1.0;
	return depth;
}

void main()
{
	FragColor = vec4(texture(screenTexture, texCoords).rgb, 1.0);
	float depth = texture(depthTexture, texCoords).r;
	if (depth >= 1.0) {
		vec2 dx = vec2(texelSize.x, 0.0), dy = vec2(0.0, texelSize.y);
		float up = terrainDepth(texCoords + dy), down = terrainDepth(texCoords - dy);
		float left = terrainDepth(texCoords - dx), right = terrainDepth(texCoords + dx);
		bool vertical = up < 1.0 && down < 1.0;
		bool horizontal = left < 1.0 && right < 1.0;
		if (vertical && horizontal) depth = (up + down + left + right) * 0.25;
		else if (vertical) depth = (up + down) * 0.5;
		else if (horizontal) depth = (left + right) * 0.5;
	}
	gl_FragDepth = depth;
}
