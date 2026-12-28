#version 460 core

layout(location = 0) in vec3 aPos;   // base mesh position (unit)
layout(location = 1) in vec2 aUV;    // base mesh UV (0..1)

// Instance attributes (same as flower.vert)
layout(location = 2) in vec4 iPosRot;       // xyz world pos, w = rot radians
layout(location = 3) in vec2 iScaleHeights; // x = scale jitter, y = heightScale
layout(location = 4) in int  iType;         // texture layer

uniform mat4 lightSpaceMatrix;  // cascade light view-proj

out vec2 vUV;
flat out int vType;

#include "torch.glsl"
#include "plant_effect.glsl"

void main()
{
	// Only fire and portal surfaces have no cutout texture or shadow.
	if (plantEffect(iType)!=0) {
		gl_Position=vec4(2.,2.,2.,1.);
		return;
	}
	float scale = iScaleHeights.x;
	float hscale = iScaleHeights.y;
	if ((iType & 256) != 0) hscale *= 1.35;

	float c = cos(iPosRot.w);
	float s = sin(iPosRot.w);
	mat3 rotY = mat3(c, 0.0, -s,
					 0.0, 1.0, 0.0,
					 s, 0.0,  c);

	vec3 p = aPos;
	p.xz *= scale;
	p.y  *= hscale;

	vec3 worldP = iPosRot.xyz + rotY * p;
	int layer=iType & 255;
	if (layer>=10) {
		// Connected segments share their edges, no per-instance wind/jitter.
		worldP=iPosRot.xyz+aPos;
		if (layer>=15 && layer<19) worldP=iPosRot.xyz+rotY*p;
		if (layer>=29 && layer<39) {
			worldP=iPosRot.xyz;
			if (gl_VertexID<6) {
				worldP.xz+=aUV-.5;
				worldP.y+=.045+.15*aUV.y;
			}
		}
	}
	vec2 torchUV;
	if (layer==49) worldP=iPosRot.xyz+torchVertex(iType,aUV,torchUV);
	int face = (iType >> 9) & 7;
	if (face != 0) {
		// Collapse the second quad. Adjacent segments share their exact edges.
		vec2 n = face == 1 ? vec2(1,0) : face == 2 ? vec2(0,1)
			: face == 3 ? vec2(-1,0) : vec2(0,-1);
		worldP = iPosRot.xyz;
		worldP.xz -= n * 0.475;
		if (gl_VertexID < 6) {
			worldP.xz += vec2(-n.y, n.x) * (aUV.x - 0.5);
			worldP.y += aUV.y;
		}
	}
	gl_Position = lightSpaceMatrix * vec4(worldP, 1.0);
	vUV = layer==49 ? torchUV : vec2(aUV.x, 1.0 - aUV.y);
	vType = iType & 255; // Strip the grass tint flag.
}

