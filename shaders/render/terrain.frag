#version 430 core

#include "weather_light.glsl"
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
	// Solid leaves (SubChunk_faces.cpp) keep their texture; its holes take the mean
	// leaf green, darker like the canopy depth see-through leaves show there.
	// Transparent texels are stored black, so rgb is already weighted by alpha.
	if (TextureID == 11 || TextureID == 26 || TextureID == 31) {
		vec4 mean = textureLod(textureArray, vec3(TexCoord, TextureID), 16.0);
		vec3 fill = 0.7 * mean.rgb / max(mean.a, 0.01);
		texColor = vec4(texColor.rgb + fill * (1.0 - texColor.a), 1.0);
	}
	if (fullBright) { FragColor = vec4(texColor.rgb * lightColor, texColor.a); return; }
	float specularStrength = (TextureID == 6) ? 0.1 : 0.2;
	FragColor = vec4(sceneLight(FragPos, normalize(Normal), specularStrength) * texColor.rgb, texColor.a);
}
