#version 430 core
layout(binding=2) uniform sampler2D liquidDepth;
layout(binding=3) uniform sampler2D liquidColor;
uniform float netherAmbient;
flat in vec3 light;
flat in float span, filterRadius;
uniform vec2 viewportSize;
layout(binding=0) uniform sampler2DArray blocks;
layout(binding=1) uniform sampler2DArray plants;
uniform int grassLayer;
uniform vec2 fogRange;
uniform float waterDensity;
flat in vec4 sprite, appearance;
flat in vec3 center;
in vec2 uv;
out vec4 color;

// Eight rows, bottom to top. Each mask is an 8x8 sprite, with the low bit at left.
bool ink(ivec2 p, int rows[8]) {
	return all(greaterThanEqual(p,ivec2(0))) && all(lessThan(p,ivec2(8))) && (rows[p.y] & (1 << p.x)) != 0;
}
vec4 pixel(int kind, float age, ivec2 p) {
	// Finish sprite changes before the tail fades out.
	int frame = min(3,int(age*6.));
	if (kind <= 1) {
		int layer = int(sprite.y), tile = int(sprite.z);
		vec2 sub = (vec2(tile%4,tile/4) + uv)*.25;
		if (layer >= 0) {
			vec4 tex = textureLod(blocks,vec3(sub,layer),0.);
			if (layer == 55) tex.a *= .78;
			return tex;
		}
		int id = -layer-1;
		vec4 tex = textureLod(plants,vec3(sub,id&255),0.);
		if ((id&255)==grassLayer)
			tex.rgb = tex.r * ((id&256)!=0 ? vec3(.84,.73,.34) : vec3(.38,.76,.36));
		return tex;
	}
	if (kind==2 || kind==9) {
		if (!ink(p,int[8](60,66,129,129,129,133,66,60))) return vec4(0.);
		if (kind==9) return vec4(1.,.38+.5*age,.065,1.);
		return p.y>4 && p.x<4 ? vec4(.89,1.,1.,.95) : vec4(.35,.76,1.,.7);
	}
	if (kind==3) {
		if ((int(sprite.z)&1)!=0) p.x=7-p.x;
		// A hooked crest separates into smaller droplets as it falls.
		if (frame<2) {
			if (!ink(p,int[8](0,24,60,60,28,12,64,0))) return vec4(0.);
		} else if (!ink(p,int[8](0,6,6,0,48,48,0,4))) return vec4(0.);
		return p.y>=4 ? vec4(.76,.94,1.,.96) : vec4(.24,.62,1.,.84);
	}
	if (kind==4 || kind==8) {
		if (!ink(p,int[8](24,60,126,126,60,60,24,24))) return vec4(0.);
		bool shine = p.x==2 && p.y>=3 || p.x==3 && p.y==4;
		if (kind==8) return shine ? vec4(1.,.96,.4,1.) : vec4(1.,.31,.025,1.);
		return shine ? vec4(.84,.96,1.,1.) : vec4(.26,.64,.98,.79);
	}
	if (kind==5) {
		if ((frame & 1)!=0) p.x=7-p.x;
		if (frame==2 || frame==3) {
			if (!ink(p,int[8](60,126,254,126,58,24,16,32))) return vec4(0.);
		} else if (!ink(p,int[8](60,126,127,254,92,28,8,4))) return vec4(0.);
		if (ink(p,int[8](24,60,60,24,16,0,0,0))) return vec4(1.,.94,.55,1.);
		return vec4(1.,(p.y>4 ? .33 : .62)-.23*age,.04,.94);
	}
	if (kind==6 || kind==10) {
		if ((int(sprite.z)&1)!=0) p.x=7-p.x;
		// Crossfade two silhouettes as the puff opens. Keep the texture
		// fixed during the fade so no new opaque pixels pop into view.
		float young = ink(p,int[8](28,62,127,255,254,124,60,24)) ? 1. : 0.;
		ivec2 q = p+ivec2(p.y>4 ? 1 : 0,0);
		float mature = ink(q,int[8](6,31,63,254,254,126,60,0)) ? 1. : 0.;
		float shade = ink(p,int[8](0,24,62,126,124,60,8,0)) ? .94 : .65;
		float coverage = mix(young,mature,smoothstep(.15,.43,age));
		return vec4((kind==6 ? vec3(.36,.34,.33) : vec3(.9,.94,.98))*shade,.5*coverage);
	}
	if (kind==7) {
		if (!ink(p,int[8](8,24,60,126,60,24,16,0))) return vec4(0.);
		return vec4(1.,(p.y==3 ? .94 : .61)-.48*age,.08,1.);
	}
	// Give each mote a constant core. Its arms open once, gradually.
	float arms = smoothstep(.08,.47,age);
	if (ink(p,int[8](0,0,60,60,60,60,0,0))) arms = 1.;
	else if (!ink(p,int[8](24,24,60,255,255,60,24,24))) return vec4(0.);
	return vec4(.65+.25*age,.2+.15*age,1.,.9*arms);
}

// Average colour, opacity and filled width when individual texels are
// smaller than the screen pixel. Integrate the footprint over that pixel.
vec4 smallSprite(int kind, float age) {
	vec4 tint;
	float fill;
	if (kind==6 || kind==10) {
		tint = vec4(kind==6 ? vec3(.30,.28,.27) : vec3(.75,.79,.82),.5);
		fill = .75;
	} else if (kind==11) {
		tint = vec4(.65+.25*age,.2+.15*age,1.,.9);
		fill = mix(.5,.71,smoothstep(.08,.47,age));
	} else if (kind==2 || kind==3 || kind==4) {
		tint = vec4(.42,.78,1.,.8);
		fill = kind==3 ? .44 : .57;
	} else {
		tint = vec4(1.,.65-.36*age,.12,.95);
		fill = kind==5 ? .75 : .56;
	}
	vec2 d = abs(uv-.5)*span;
	float halfSize = .5*span*fill;
	vec2 coverage = clamp(halfSize+.5-d,0.,min(1.,2.*halfSize));
	tint.a *= coverage.x*coverage.y;
	return tint;
}

vec4 spriteColor(int kind, float age) {
	if (kind==13) {
		float radius = length(uv-.5);
		float edge = max(.005, .5*fwidth(radius));
		float width = mix(.085,.018,age);
		float ring = 1.-smoothstep(width-edge,width+edge,abs(radius-.39));
		return vec4(.77,.91,1.,.38*ring*min(1.,width/edge)*(1.-age));
	}
	if (kind==12) {
		// A short, tapered line with a slight bow and soft edges.
		float t = uv.x*(1.-uv.x)*4.;
		float d = abs(uv.y-.42-.14*t);
		float width = max(.035,.5*fwidth(d));
		float coverage = 1.-smoothstep(.17*t-width,.17*t+width,d);
		return vec4(.79,.92,1.,.32*t*coverage);
	}
	vec2 cell = uv*8.;
	if (kind<=1) return pixel(kind,age,ivec2(cell));
	// Resolve edges within one screen pixel while retaining crisp pixel art.
	// Blend premultiplied samples so empty texels cannot darken the edges.
	vec2 radius = vec2(filterRadius);
	ivec2 lo = ivec2(floor(cell-radius)), hi = ivec2(floor(cell+radius));
	if (all(equal(lo,hi))) return pixel(kind,age,lo);
	vec2 w = clamp((cell+radius-vec2(hi))/max(2.*radius,vec2(.0001)),0.,1.);
	vec4 sum = vec4(0.);
	for (int i=0; i<4; ++i) {
		vec4 tap = pixel(kind,age,ivec2((i&1)==0 ? lo.x : hi.x, i<2 ? lo.y : hi.y));
		float weight = ((i&1)==0 ? 1.-w.x : w.x)*(i<2 ? 1.-w.y : w.y);
		sum += vec4(tap.rgb,1.)*tap.a*weight;
	}
	return vec4(sum.rgb/max(sum.a,.0001),sum.a);
}

void main() {
	int kind = int(sprite.x);
	vec4 tex;
	if (kind>=2 && kind<12 && span<10.) {
		tex = smallSprite(kind,appearance.x);
		if (span>4.) {
			vec4 detailed = spriteColor(kind,appearance.x);
			float t = smoothstep(4.,10.,span);
			tex.rgb = mix(tex.rgb*tex.a,detailed.rgb*detailed.a,t);
			tex.a = mix(tex.a,detailed.a,t);
			tex.rgb /= max(.0001,tex.a);
		}
	} else tex = spriteColor(kind,appearance.x);
	if (tex.a < .001) discard;
	// The background has already been fogged. Attenuate coverage by transmittance.
	float d = length(center);
	float transmission = 1.;
	if (waterDensity>0.) transmission = .88*exp(-waterDensity*d);
	else if (netherAmbient>0.) transmission = 1.-smoothstep(fogRange.x,fogRange.y,d);
	else if (fogRange.y>0.) {
		float t = clamp((d-fogRange.x)/max(.001,fogRange.y-fogRange.x),0.,1.);
		transmission = 1.-t*(1.-exp(-2.*t));
	}
	// Water and ice blend without writing scene depth. Lava has alpha one.
	ivec2 pixelCoord = ivec2(gl_FragCoord.xy);
	if (gl_FragCoord.z > texelFetch(liquidDepth,pixelCoord,0).r)
		transmission *= 1.-texelFetch(liquidColor,pixelCoord,0).a;
	// Ease the last few pixels of a clipped sprite out of the picture.
	// Use the fragment position so the rest of the sprite stays visible
	// when its centre has already crossed the edge.
	vec2 edge = min(gl_FragCoord.xy,viewportSize-gl_FragCoord.xy);
	transmission *= smoothstep(0.,max(2.,viewportSize.y*.009),min(edge.x,edge.y));
	color = vec4(tex.rgb*light,tex.a*appearance.y*transmission);
}
