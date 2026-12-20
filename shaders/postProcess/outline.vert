#version 430 core
layout(location=0) in vec3 aPos;
uniform mat4 projection;
uniform mat4 view;
uniform vec3 cameraPos;
uniform vec3 renderOrigin;
uniform vec3 worldOffset;
uniform vec3 scale;
uniform vec4 topHeights;
uniform float expand;
uniform float depthBias;

void main(){
	// Outward inflate per face (away from center)
	vec3 sgn = sign(aPos - vec3(0.5));
	int corner = int(aPos.x) + 2 * int(aPos.z);
	vec3 local = vec3(aPos.x, aPos.y * topHeights[corner], aPos.z);
	vec3 worldP = (worldOffset - renderOrigin) + local * scale + sgn * expand;

	vec3 camRel = worldP - cameraPos;
	vec4 clip   = projection * view * vec4(camRel, 1.0);
	clip.z -= depthBias * clip.w;   // depth bias to win ties
	gl_Position = clip;
}
