#version 430 core
// The impact frame of a strike right here (StoneEngine::postProcessImpactFrame): the
// frame cut to two tones for a few hundredths of a second. First the bolt and what it
// lights in black on white, then flipped: white on black.
in vec2 texCoords;
out vec4 FragColor;
uniform sampler2D screenTexture;
uniform bool inverted;

void main()
{
	vec3 c = texture(screenTexture, texCoords).rgb;
	float ink = smoothstep(0.5, 0.6, dot(c, vec3(0.2126, 0.7152, 0.0722)));
	FragColor = vec4(vec3(inverted ? 1.0 - ink : ink), 1.0);
}
