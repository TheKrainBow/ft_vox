// The visible portal fragment is the near clip plane. Start the ray at
// that point in the exit frame, preserving its angle from either side.
uniform vec4 entrances[3], exits[3];
uniform vec2 sizes[3];
uniform sampler3D portalVolume;
uniform sampler2DArray portalAtlas;
uniform vec3 skyColor;

vec3 turnPortal(vec3 p, float turn) {
	return turn == 0. ? p : vec3(-turn*p.z, p.y, turn*p.x);
}

vec3 throughPortal(int slot, vec3 offset) {
	vec3 d = normalize(turnPortal(vWorldPos-cameraPos, exits[slot].w));
	vec3 start = exits[slot].xyz + turnPortal(offset, exits[slot].w) + .0001*d;
	ivec3 cell = ivec3(floor(start));
	ivec3 stepAxis = ivec3(sign(d));
	vec3 stride = 1./max(abs(d), vec3(1e-7));
	vec3 edge = (vec3(cell) + step(vec3(0.),d) - start)*sign(d)*stride;
	edge = mix(edge,vec3(1e8),equal(stepAxis,ivec3(0)));
	bool nether = netherAmbient == 0.;
	vec3 haze = nether ? vec3(.2,.031,.031) : skyColor*(1.+.25*d.y);
	float t = 0.;
	int axis = 1;
	for (int i=0; i<176; ++i) {
		if (any(lessThan(cell,ivec3(0))) || any(greaterThanEqual(cell,ivec3(96)))) break;
		ivec3 address = cell.xzy + ivec3(0,0,96*slot);
		int material = int(texelFetch(portalVolume,address,0).r*255.+.5);
		if (material != 0) {
			vec3 hit = start + t*d;
			vec2 uv = fract(axis==0 ? hit.zy : axis==1 ? hit.xz : hit.xy);
			int layer = material-1;
			if (axis==1) {
				if (layer==3) layer = d.y<0. ? 4 : 0;
				else if (layer==9 || layer==12 || layer==21 || layer==24 || layer==32) layer++;
			}
			vec4 tex = textureLod(portalAtlas,vec3(uv,min(66,layer)),clamp(log2(max(1.,t/15.)),0.,4.));
			float flame = .44+.14*sin(time*6.+uv.x*14.)+.1*cos(time*9.+uv.x*21.);
			bool visible = material==242 ? axis!=1 && uv.y<flame : material>=240 || tex.a>.35;
			if (visible) {
				vec3 coord = (clamp(hit.xzy,vec3(4.),vec3(92.))+vec3(0,0,96*slot))/vec3(96,96,288);
				vec3 field = textureLod(portalVolume,coord,2.).gba;
				float daylight = smoothstep(-.12,.28,sunDir.y);
				float sky = nether ? .115 : .075 + (.16+.69*daylight)*min(1.,field.z*2.5);
				float shade = axis==1 ? (d.y<0. ? 1. : .58) : axis==0 ? .8 : .68;
				vec3 light = vec3(sky*shade) + vec3(1.,.32,.08)*min(1.,field.x*8.)
					+ vec3(.44,.12,.84)*min(1.,field.y*9.);
				vec3 color = tex.rgb * (fullBright ? vec3(1.) : light);
				if (layer==65) color = tex.rgb*1.3;
				if (material==240 || material==242) {
					vec2 p=floor(uv*16.)/16.;
					float wave=sin(p.x*11.+time+sin(p.y*13.-time*2.));
					color=vec3(1.,.32+.14*wave,.025);
				}
				if (material==241) color=vec3(.11,.35,.64)*(.35+sky);
				float rim = min(min(hit.x,hit.y),hit.z);
				rim = min(rim,96.-max(max(hit.x,hit.y),hit.z));
				return mix(color,haze,max(smoothstep(10.,68.,t),1.-smoothstep(0.,8.,rim)));
			}
		}
		axis = edge.x<edge.y ? 0 : 1;
		if (edge.z<edge[axis]) axis=2;
		t=edge[axis];
		edge[axis]+=stride[axis];
		cell[axis]+=stepAxis[axis];
	}
	return haze;
}

bool portalWindow(int layer, out vec3 color) {
	for (int i=0; i<3; ++i) {
		if (sizes[i].x==0. || int(entrances[i].w)!=layer) continue;
		vec3 p=vWorldPos-entrances[i].xyz;
		vec3 local=layer==41 ? p : p.zyx;
		if (abs(local.z)>.01 || abs(local.x)>sizes[i].x+.001 || local.y<-.001 || local.y>sizes[i].y+.001) continue;
		color=throughPortal(i,p);
		float edge=min(sizes[i].x-abs(local.x),min(local.y,sizes[i].y-local.y));
		color+=vec3(.24,.04,.45)*(1.-smoothstep(0.,.09,edge))*(.8+.2*sin(time*2.+local.y*6.));
		return true;
	}
	return false;
}
