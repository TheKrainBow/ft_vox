#version 460 core

in vec2 uv;
in vec4 color;

// Glyph coverage atlas (red channel); rectangles are drawn with textured == 0.
uniform sampler2D atlas;
uniform int textured;

out vec4 FragColor;

void main()
{
	float coverage = textured != 0 ? texture(atlas, uv).r : 1.0;
	FragColor = vec4(color.rgb, color.a * coverage);
}
