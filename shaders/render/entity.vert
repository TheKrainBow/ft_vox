#version 430 core

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;

uniform mat4 model;      // part pose and placement, relative to cameraPos
uniform mat4 view;       // rotation only (camera-relative rendering, like terrain.vert)
uniform mat4 projection;
uniform vec3 cameraPos;

out vec2 TexCoord;
out vec3 Normal;
out vec3 FragPos;

void main() {
	vec4 rel = model * vec4(aPos, 1.0);
	gl_Position = projection * view * rel;
	TexCoord = aUV;
	Normal = mat3(model) * aNormal; // rigid parts: no scaling
	FragPos = rel.xyz + cameraPos;
}
