#version 460 core

in vec2 uv;
in vec4 color;

// textured == 1: glyph coverage atlas (red channel); 2: an RGBA image; 0: rectangles.
uniform sampler2D atlas;
uniform int textured;

out vec4 FragColor;

void main()
{
	if (textured == 2)
		FragColor = color * texture(atlas, uv);
	else
		FragColor = vec4(color.rgb, color.a * (textured != 0 ? texture(atlas, uv).r : 1.0));
}
