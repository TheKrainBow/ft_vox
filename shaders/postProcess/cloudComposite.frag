#version 430 core
// The clouds (clouds.frag, maybe at half resolution) over the frame.
in vec2 texCoords;
out vec4 FragColor;
uniform sampler2D screenTexture;
uniform sampler2D cloudTexture; // premultiplied colour, coverage

void main()
{
	vec3 scene = texture(screenTexture, texCoords).rgb;
	vec4 cloud = texture(cloudTexture, texCoords);
	FragColor = vec4(scene * (1.0 - cloud.a) + cloud.rgb, 1.0);
}
