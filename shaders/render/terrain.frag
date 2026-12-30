#version 430 core

#include "weather_light.glsl"
#include "local_shadow.glsl"
#include "block_light.glsl"
#include "lighting.glsl"
#include "fresnel.glsl"

uniform mat4 view;
uniform sampler2DArray textureArray;
#include "../postProcess/skyview.glsl"
#include "rain_film.glsl"

in vec2 TexCoord;
flat in int TextureID;
in vec3 Normal;
in vec3 FragPos;

out vec4 FragColor;

uniform vec4 exitClip;
void main() {
	if (dot(exitClip,vec4(FragPos,1.))<0.) discard;
	vec4 texColor = texture(textureArray, vec3(TexCoord, TextureID));
	if (TextureID == 55 && texColor.a < 0.5) discard; // glass
	// Solid leaves (SubChunk_faces.cpp) keep their texture; its holes take the mean
	// leaf green, darker like the canopy depth see-through leaves show there.
	// Transparent texels are stored black, so rgb is already weighted by alpha.
	if (TextureID == 11 || TextureID == 26 || TextureID == 31) {
		vec4 mean = textureLod(textureArray, vec3(TexCoord, TextureID), 16.0);
		vec3 fill = 0.7 * mean.rgb / max(mean.a, 0.01);
		texColor = vec4(texColor.rgb + fill * (1.0 - texColor.a), 1.0);
	}
	float directVisibility;
	vec3 light = blockLight(FragPos, normalize(Normal), TextureID, directVisibility);
	vec3 color = light * texColor.rgb;
	if (rainEnabled && Normal.y > .99)
		color = rainFilm(texColor.rgb, light, FragPos, TextureID, directVisibility);
	FragColor = vec4(color, texColor.a);
	if (TextureID == 65) FragColor.rgb = texColor.rgb; // glowstone
	if (TextureID == 57 && texColor.r > texColor.b * 1.5)
		FragColor.rgb = max(FragColor.rgb, texColor.rgb);
}
