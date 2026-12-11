#version 430 core

#include "lighting.glsl"

uniform mat4 view;
uniform sampler2DArray textureArray;

in vec2 TexCoord;
flat in int TextureID;
in vec3 Normal;
in vec3 FragPos;

out vec4 FragColor;

void main() {
	vec4 texColor = texture(textureArray, vec3(TexCoord, TextureID));
	// Far leaves are solid here (SubChunk_faces.cpp): their mean colour, no holes.
	if (TextureID == 11) {
		vec4 mean = textureLod(textureArray, vec3(TexCoord, TextureID), 16.0);
		texColor = vec4(mean.rgb / max(mean.a, 0.01), 1.0);
	}
	if (fullBright) { FragColor = vec4(texColor.rgb * lightColor, texColor.a); return; }
	float specularStrength = (TextureID == 6) ? 0.1 : 0.2;
	FragColor = vec4(sceneLight(FragPos, normalize(Normal), specularStrength) * texColor.rgb, texColor.a);
}
