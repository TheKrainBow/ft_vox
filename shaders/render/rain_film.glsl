// The roof cache is shared with precipitation.vert. One weather texel
// stores current rain and cloud base, previous film and last rain base.
layout(binding=1) uniform sampler2D rainRoof;
layout(binding=2) uniform sampler2D rainNormal;
layout(binding=3) uniform sampler2D rainWeather;
layout(binding=9) uniform sampler2D rainSky;
uniform bool physicalSky;
uniform bool rainEnabled;
uniform vec3 rainGrid; // map origin relative to renderOrigin, blocks per region
uniform vec2 rainEase; // fraction of wetting / drying completed since snapshot
uniform float rainTime;
uniform vec3 skyColor;

float retention(int layer) {
	// Stone, cobble, logs, planks and crafting tables (atlas, not block IDs).
	if (layer==1 || layer==2 || layer==9 || layer==10 ||
		(layer>=18 && layer<=25) || (layer>=32 && layer<=34) || layer==37 || layer==38)
		return 1.;
	if (layer==0 || layer==5 || layer==29 || layer==30) return .28;
	if (layer==4 || layer==28 || layer==36) return .86; // grass tops
	return .56;
}

// One randomly timed, short-lived wave per cell. Keep its radius within
// the cell, so no search of neighbouring cells is needed.
float dropWave(vec2 pos, float rain) {
	vec2 cell = mod(floor(pos),256.);
	vec3 h = fract(vec3(cell.xyx)*vec3(.1031,.1030,.0973));
	h += dot(h,h.yzx+33.33);
	h = fract((h.xxy+h.yzz)*h.zyx);
	float age = fract(rainTime*(.32+.54*rain)+h.z)*3.5;
	vec2 offset = fract(pos)-(.29+.42*h.xy);
	float edge = abs(length(offset)-.24*age);
	return (1.-smoothstep(.006,.032,edge)) * max(0.,1.-age) * rain;
}

// Blend toward the drier region over the last few blocks of a storm.
// Never extend a storm into a region with no rain history.
float regionFilm(ivec2 region, float height, out float rain) {
	vec4 weather = texelFetch(rainWeather,region,0);
	rain = height<weather.y ? max(weather.x,0.) : 0.;
	// A lowering fog bank or a change to snow stops new drops. Only
	// surfaces below the last rain layer have any water left to dry.
	float history = height<weather.w ? weather.z : 0.;
	return mix(history,rain,rain>0. ? rainEase.x : rainEase.y);
}

// A broad, stationary variation in drainage. Keep the pattern continuous
// across render-origin changes and independent of the block texture UVs.
float pooling(vec2 p) {
	vec2 q = p*.5;
	vec2 f = smoothstep(vec2(0.),vec2(1.),fract(q));
	vec4 x = mod(floor(q.x)+vec4(0,1,0,1),128.);
	vec4 z = mod(floor(q.y)+vec4(0,0,1,1),128.);
	vec4 h = fract(x*.1031+z*.11369);
	h = fract(h*(h+33.33)*(h+5.23));
	return mix(mix(h.x,h.y,f.x),mix(h.z,h.w,f.x),f.y);
}

// Optional local detail from the last resolved scene.
layout(binding=12) uniform sampler2D rainScene;
layout(binding=13) uniform sampler2D rainDepth;
uniform bool rainSceneValid;
uniform mat4 rainViewProj;
uniform vec2 rainDepthParams;

// Positive in front of the visible surface, negative behind. Reciprocal
// scene depth is affine on a projected plane. Multiplying by clip.w makes
// this difference linear along the ray even for a wall seen at an angle.
float depthGap(vec4 clip, vec2 uv) {
	float z = textureLod(rainDepth,uv,0.).r*2.-1.;
	return 1.-clip.w*(z+rainDepthParams.y)/rainDepthParams.x;
}

// Look up nearby vertical faces at their exact grid planes. This works
// right down to the contact line, even when the previous image contains
// only the floor there, or the reflected face lies outside the viewport.
vec4 wallReflection(vec3 pos, vec3 dir, vec3 light, vec4 start, vec4 stepClip) {
	if (!localShadows || dir.y<=0.) return vec4(0.);
	vec3 p = pos-localShadowCorner;
	ivec2 cell = ivec2(floor(p.xz));
	ivec2 stepCell = ivec2(sign(dir.xz));
	vec2 delta = 1./max(abs(dir.xz),vec2(.00001));
	vec2 next = mix(fract(p.xz),1.-fract(p.xz),greaterThanEqual(dir.xz,vec2(0)))*delta;
	ivec3 size = textureSize(localBlocks,0);
	// At most four X/Z boundaries within two blocks, including diagonals.
	for (int i=0;i<4;i++) {
		int axis = next.x<next.y ? 0 : 1;
		float t = next[axis];
		if (t>=2.) break;
		cell[axis] += stepCell[axis];
		next[axis] += delta[axis];
		vec3 hit = p+dir*t;
		ivec3 index = ivec3(cell,int(floor(hit.y)));
		if (any(lessThan(index,ivec3(0))) || any(greaterThanEqual(index,size))) break;
		uint material = texelFetch(localBlocks,index,0).g;
		if (material==0u) continue;

		float u = axis==0 ? hit.z : hit.x;
		if (axis==1 && stepCell.y<0) u = -u;
		vec3 atlas = vec3(fract(vec2(u,-hit.y)),float(material-1u));
		vec3 color = textureLod(textureArray,atlas,0.).rgb*light*.78;
		// Blend in the actual lit texel only when the previous camera saw
		// this face. Keep the crease independent of subpixel depth changes.
		vec4 clip = start+stepClip*t;
		if (clip.w>.1 && t>.08) {
			vec2 uv = .5+.5*clip.xy/clip.w;
			float edge = max(abs(uv.x-.5),abs(uv.y-.5));
			if (edge<.5) {
				float error = abs(depthGap(clip,uv))*clip.w;
				float weight = smoothstep(.08,.35,t)*(1.-smoothstep(.42,.5,edge));
				color = mix(color,textureLod(rainScene,uv,0.).rgb,weight*(1.-smoothstep(.02,.09,error)));
			}
		}
		return vec4(color,1.-smoothstep(1.45,2.,t));
	}
	return vec4(0.);
}

vec3 localReflection(vec3 pos, vec3 dir, vec3 sky, vec3 light) {
	vec4 start = rainViewProj*vec4(pos,1.);
	vec4 stepClip = rainViewProj*vec4(dir,0.);
	vec4 wall = wallReflection(pos,dir,light,start,stepClip);
	if (wall.a>=1.) return wall.rgb;
	vec3 fallback = mix(sky,wall.rgb,wall.a);
	if (start.w<.1) return fallback;

	// Search contiguous intervals, with short steps at the foot of a wall.
	// Only refine the first crossing, keeping the cost bounded on open ground.
	float limit = 2.6/max(dir.y,.24);
	// Looking down can send the reflected ray back toward the camera.
	// Keep the visible segment up to the near plane regardless of direction.
	if (stepClip.w<0.) limit = min(limit,(start.w-.1)/-stepClip.w);
	float lo = 0., gapLo = 0.;
	float hi = .035;
	for (int i=0;i<8;i++) {
		vec4 clip = start+stepClip*hi;
		if (clip.w<.1) break;
		vec2 uv = .5+.5*clip.xy/clip.w;
		if (any(greaterThan(abs(uv-.5),vec2(.5)))) break;
		float gapHi = depthGap(clip,uv);
		if (gapHi<=0. && gapLo>0.) {
			// A bracket can straddle two faces. Keep the crossing inside it
			// and reject depth jumps that never converge on an actual surface.
			for (int j=0;j<3;j++) {
				float t = mix(lo,hi,gapLo/(gapLo-gapHi));
				clip = start+stepClip*t;
				uv = .5+.5*clip.xy/clip.w;
				float gap = depthGap(clip,uv);
				float error = abs(gap)*clip.w;
				if (error<.025 || j==2) {
					float edge = max(abs(uv.x-.5),abs(uv.y-.5));
					float weight = (1.-smoothstep(.44,.5,edge))*(1.-smoothstep(.025,.10,error));
					return mix(fallback,textureLod(rainScene,uv,0.).rgb,weight);
				}
				if (gap>0.) { lo=t; gapLo=gap; }
				else { hi=t; gapHi=gap; }
			}
		}
		lo = hi;
		gapLo = gapHi;
		if (hi>=limit) break;
		hi = min(limit,hi*1.72+.028*limit);
	}
	return fallback;
}

vec3 rainFilm(vec3 albedo, vec3 light, vec3 pos, int layer, float directVisibility) {
	vec3 eye = cameraPos-pos;
	float dist = length(eye);
	vec3 dry = albedo*light;
	if (dist>=28. || layer==7 || (layer>=39 && layer<=42)) return dry;
	vec2 column = floor(pos.xz)+renderOrigin.xz;
	float size = float(textureSize(rainRoof,0).x);
	vec4 roof = texelFetch(rainRoof,ivec2(mod(column,size)),0);
	if (roof.zw!=column || roof.y==0. || abs(pos.y-roof.x)>.01) return dry;

	vec2 grid = (pos.xz-rainGrid.xy)/rainGrid.z;
	ivec2 region = ivec2(floor(grid));
	float rain;
	float wet = regionFilm(region,pos.y,rain);
	if (wet<.002) return dry;
	vec2 offset = fract(grid)-.5;
	vec2 edge = (.5-abs(offset))*rainGrid.z;
	float unused;
	if (edge.x<8.) {
		float other = regionFilm(region+ivec2(sign(offset.x),0),pos.y,unused);
		wet = mix(min(wet,other),wet,smoothstep(0.,8.,edge.x));
	}
	if (edge.y<8.) {
		float other = regionFilm(region+ivec2(0,sign(offset.y)),pos.y,unused);
		wet = mix(min(wet,other),wet,smoothstep(0.,8.,edge.y));
	}
	if (roof.y>1.) wet *= smoothstep(0.,8.,rainTime-(roof.y-2.));
	if (wet<.002) return dry;

	// Fade on the rainy side of a biome edge only. The exact height test
	// above stays unfiltered, even beside a one-block overhang.
	vec2 p = pos.xz + mod(renderOrigin.xz,256.);
	vec4 neighbours = min(vec4(1.),textureGather(rainRoof,p/size,1));
	vec2 f = smoothstep(vec2(0.),vec2(1.),fract(p-.5));
	float mask = mix(mix(neighbours.w,neighbours.z,f.x),mix(neighbours.x,neighbours.y,f.x),f.y);
	wet *= retention(layer)*smoothstep(.5,1.,mask)*(1.-smoothstep(17.,28.,dist));
	float grey = dot(albedo,vec3(.2126,.7152,.0722));
	vec3 base = max(vec3(0.),mix(vec3(grey),albedo,1.+.13*wet))*(1.-.16*wet);

	// The clear layer fills low spots first. Its reflection replaces a
	// fraction of the lit ground, preserving the original pixels below it.
	float pool = smoothstep(.18,.86,pooling(p)+.42*(wet-.65));
	float film = wet*mix(.24,1.,pool);
	vec2 slope = textureLod(rainNormal,p*.125+rainTime*vec2(.013,-.009),max(0.,log2(max(dist,1.))-2.)).rg*2.-1.;
	vec3 n = normalize(vec3(slope.x,0.,slope.y)*mix(.082,.025,pool)+vec3(0.,1.,0.));
	vec3 v = eye/max(.001,dist);
	float cosine = clamp(dot(n,v),0.,1.);
	float fresnel = fresnelSchlick(cosine,.02);
	vec3 reflected = reflect(-v,n);
	// Match the sun/moon direction used by the shadow map. Soften the
	// moon highlight and let it follow the phase and cloud cover.
	vec3 source = sunDir.y>=0. ? sunDir : -sunDir;
	float moon = moonLightStrength*smoothstep(0.,.15,-sunDir.y);
	float glint = pow(max(0.,dot(reflected,source)),mix(32.,180.,film))*
		(max(sunDir.y,0.)+moon*weatherSkyLight());
	float ring = 0.;
	if (rain>0. && dist<11.) ring = dropWave(p,rain)*(1.-smoothstep(6.,11.,dist));

	// An overcast sky is bright even where the ground receives little
	// direct sun. Preserve its day/night luminance when desaturating it.
	float brightness = dot(skyColor,vec3(.2126,.7152,.0722));
	vec3 sky = mix(skyColor,brightness*vec3(.95,.99,1.02),min(1.,weatherDimming*1.6));
	// The daytime gradient alone falls nearly to black at midnight.
	// Use the rendered atmosphere and a cool, phase-dependent horizon
	// for the legacy sky or when the moon is behind cloud.
	float night = smoothstep(0.,.22,-sunDir.y);
	if (night>0.) {
		vec3 moonSky = vec3(.54,.68,.94)*(.05+.27*moon)*weatherSkyLight();
		if (physicalSky)
			moonSky = max(moonSky,textureLod(rainSky,skyViewUV(reflected),0.).rgb);
		sky = mix(sky,max(sky,moonSky),night);
	}
	vec3 reflection = sky;
	if (rainSceneValid && film>.08 && dist<16. && cosine<.99) {
		float detail = smoothstep(.08,.22,film)*(1.-smoothstep(10.,16.,dist))*(1.-smoothstep(.85,.99,cosine));
		reflection = mix(sky,localReflection(pos,reflected,sky,light),detail);
	}
	float coverage = film*min(.58,.065+.24*(1.-cosine)+.64*fresnel);
	// Keep a dim reflection in shade, but no direct sun glint.
	reflection *= mix(.45,1.,directVisibility);
	vec3 color = mix(light*base,reflection,coverage);
	return color+light*(.27*film*glint*directVisibility+.16*wet*ring);
}
