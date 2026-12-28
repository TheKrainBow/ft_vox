#version 460 core

layout(location = 0) in vec3 aPos;   // base mesh position (unit)
layout(location = 1) in vec2 aUV;    // base mesh UV (0..1)

// Instance attributes
layout(location = 2) in vec4 iPosRot;      // xyz = block/world pos (meters), w = rot radians
layout(location = 3) in vec2 iScaleHeights; // x = scale jitter (0.9..1.1), y = heightScale (1 or 2)
layout(location = 4) in int  iType;        // flower type (texture layer)
layout(location = 5) in uint iReveal;      // column rise start on revealClockMs(), 0 = none

uniform vec3 renderOrigin;
uniform mat4 model;
uniform mat4 view;        // rotation-only view (camera-relative)
uniform mat4 projection;
uniform vec3 cameraPos;   // world-space camera position
uniform float time;       // seconds
uniform bool  foliageSway; // Settings > Shaders
uniform int   timeValue;  // world time (day/night like terrain)
uniform uint  revealNowMs; // revealClockMs(); same rise as terrain.vert (Reveal.hpp)

// x = downward offset (blocks), y = 1 while the column is still hidden.
vec2 revealRise(uint reveal) {
	if (reveal == 0u) return vec2(0.0);
	uint age = (revealNowMs - reveal) & 0x0FFFFFFFu;
	if (age > 0x07FFFFFFu) return vec2(0.0, 1.0); // not started yet
	if (age >= 500u) return vec2(0.0);
	float t = 1.0 - float(age) / 500.0;
	return vec2(12.0 * t * t * t, 0.0);
}

out vec2 vUV;
flat out int vType;
out float vHeightMask;    // for wind sway: 0 at base, 1 at top
out vec3 vWorldPos;

uniform int windowIndex; // one based, zero for the ordinary instanced draw
uniform vec4 entrances[3];
uniform vec2 sizes[3];
uniform int liveViews;

#include "torch.glsl"
#include "plant_effect.glsl"

void main() {
	if (windowIndex>0) {
		int i=windowIndex-1;
		vec3 p=entrances[i].xyz;
		vType=int(entrances[i].w);
		p.y+=aUV.y*sizes[i].y;
		p[vType==EFFECT_PORTAL_X ? 0 : 2]+=(2.*aUV.x-1.)*sizes[i].x;
		vWorldPos=p;
		vUV=aUV;
		vHeightMask=0.;
		gl_Position=projection*(view*vec4(p-cameraPos,1.));
		return;
	}
	float scale = iScaleHeights.x;
	float hscale = iScaleHeights.y;
	if ((iType & 256) != 0) hscale *= 1.35;

	// Rotate around Y (jitter) + build X-shaped cross from base mesh
	float c = cos(iPosRot.w);
	float s = sin(iPosRot.w);
	mat3 rotY = mat3(c, 0.0, -s,
					 0.0, 1.0, 0.0,
					 s, 0.0,  c);

	// Apply scale and height scaling; keep base anchored at ground
	vec3 p = aPos;
	// aPos is built so y in [0,1] is plant height; apply height scaling only on Y
	p.xz *= scale;
	p.y  *= hscale;

	// Simple wind sway: small lateral offset proportional to height
	// Use a tiny hash of instance pos to desync phases
	float hash = fract(dot(iPosRot.xyz, vec3(0.1031, 0.11369, 0.13787)));
	float wPhase = time * 1.7 + hash * 6.28318;
	float sway = 0.03 * sin(wPhase);
	vec3 swayOffset = foliageSway ? vec3(sway, 0.0, 0.0) * clamp(p.y, 0.0, 1.0) : vec3(0.0);

	vec3 base = iPosRot.xyz - renderOrigin;
	vec3 worldP = base + rotY * (p + swayOffset);
	int layer=iType & 255;
	int effect=plantEffect(iType);
	if (layer>=10 || effect!=0) {
		// Connected segments share their edges, no per-instance wind/jitter.
		worldP=base+aPos;
		if (foliageSway && layer >= 10 && layer <= 14) {
			// Tall seagrass and kelp share the same current and joint displacement.
			float phase = time * 1.15 + dot(iPosRot.xz, vec2(.37, .23)) - worldP.y * .55;
			float amplitude = .04; // kelp stem
			if (layer == 10) amplitude = .11 * aPos.y; // short seagrass
			if (layer == 11) amplitude = .04 * aPos.y; // tall seagrass base
			if (layer == 12 || layer == 14) amplitude += .07 * aPos.y; // tips
			worldP.xz += amplitude * vec2(sin(phase), .5 * cos(phase));
		}
		if (layer>=15 && layer<19) worldP=base+rotY*p;
		if (layer>=29 && layer<39) {
			worldP=base;
			if (gl_VertexID<6) {
				worldP.xz+=aUV-.5;
				worldP.y+=.045+.15*aUV.y;
			}
		}
	}
	vec2 torchUV;
	if (layer==49) worldP=base+torchVertex(iType,aUV,torchUV);
	int face = (iType >> 9) & 7;
	if (face != 0) {
		// Collapse the second quad. Adjacent segments share their exact edges.
		vec2 n = face == 1 ? vec2(1,0) : face == 2 ? vec2(0,1)
			: face == 3 ? vec2(-1,0) : vec2(0,-1);
		worldP = base;
		worldP.xz -= n * 0.475;
		if (gl_VertexID < 6) {
			worldP.xz += vec2(-n.y, n.x) * (aUV.x - 0.5);
			worldP.y += aUV.y;
			// Only hanging vine edges have sway bits. Sample the breeze at
			// the joint so the two segments sharing it move together.
			int swayBit = aUV.y < .5 ? 12 : 13;
			if (foliageSway && (iType & (1 << swayBit)) != 0) {
				float phase = time * 1.35 + dot(iPosRot.xz, vec2(.37, .23)) + worldP.y * .48;
				worldP.xz += vec2(-n.y, n.x) * (.085 * sin(phase))
					+ n * (.018 * cos(phase * 1.6));
			}
		}
	}

	if (effect==EFFECT_PORTAL_X || effect==EFFECT_PORTAL_Z) {
		// Live gates are drawn once, independently of per-column plant
		// visibility, chunk seams and the near plane.
		for (int i=0; i<3; ++i) {
			if ((liveViews & (1<<i))==0 || effect!=int(entrances[i].w)) continue;
			vec3 d=base-entrances[i].xyz;
			if (effect==EFFECT_PORTAL_Z) d=d.zyx;
			if (abs(d.z)<.01 && abs(d.x)<sizes[i].x && d.y>=0. && d.y<sizes[i].y) {
				gl_Position=vec4(2.,2.,2.,1.);
				return;
			}
		}
		worldP=base;
		if (gl_VertexID<6) {
			worldP.y+=aUV.y;
			worldP.xz+=(effect==EFFECT_PORTAL_X ? vec2(1,0) : vec2(0,1))*(aUV.x-.5);
		}
	}
	// Camera-relative to match terrain path
	vec3 relP = worldP - cameraPos;
	vec2 rise = revealRise(iReveal);
	relP.y -= rise.x;
	gl_Position = rise.y > 0.0 ? vec4(2.0, 2.0, 2.0, 1.0) : projection * (view * (model * vec4(relP, 1.0)));
	// Keep the opening visible through the last fraction of a step.
	// Ordinary cutouts retain the terrain near plane.
	if (effect==EFFECT_PORTAL_X || effect==EFFECT_PORTAL_Z) gl_Position.z=max(gl_Position.z,-gl_Position.w);
	// Flip V to match texture orientation (image origin at top-left)
	vUV = layer==49 ? torchUV : vec2(aUV.x, 1.0 - aUV.y);
	vType = iType;
	vHeightMask = clamp(p.y / max(0.0001, hscale), 0.0, 1.0);
	vWorldPos = worldP;
}
