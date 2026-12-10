#version 460 core

in vec2 uv;
flat in int layer;
flat in float shade;

uniform sampler2DArray textureArray;

out vec4 FragColor;

void main()
{
	FragColor = vec4(texture(textureArray, vec3(uv, float(layer))).rgb * shade, 1.0);
}
