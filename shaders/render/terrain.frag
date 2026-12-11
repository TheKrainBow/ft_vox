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
	if (fullBright) { FragColor = vec4(texColor.rgb * lightColor, texColor.a); return; }
	float specularStrength = (TextureID == 6) ? 0.1 : 0.2;
	FragColor = vec4(sceneLight(FragPos, normalize(Normal), specularStrength) * texColor.rgb, texColor.a);
}
