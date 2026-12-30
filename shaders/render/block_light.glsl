// Sparse world-space light field rebuilt when lava geometry changes. Entries
// point to exposed face centers; falloff is evaluated at the actual fragment.
layout(std430,binding=13) readonly buffer LavaLightCells { ivec4 lavaCells[]; };
layout(std430,binding=14) readonly buffer LavaLightEmitters { vec4 lavaFaces[]; };
uniform int lavaLightMask;
uint lavaHash(ivec3 p) {
	uint h=uint(p.x)*73856093u ^ uint(p.y)*19349663u ^ uint(p.z)*83492791u;
	h^=h>>16; h*=0x7feb352du; h^=h>>15;
	return h;
}
int lavaTileAt(ivec3 p) {
	uint index=lavaHash(p)&uint(lavaLightMask);
	for (int probe=0;probe<16;++probe) {
		ivec4 cell=lavaCells[index];
		if (cell.w==0) return 0;
		if (all(equal(cell.xyz,p))) return cell.w;
		index=(index+1u)&uint(lavaLightMask);
	}
	return 0;
}
uniform float netherAmbient;
uniform vec3 renderOrigin;
uniform int pendingLightCount;
uniform vec4 pendingLights[16];
uniform int heldTorchCount;
uniform vec3 heldTorches[8]; // relative to renderOrigin

vec3 blockRadiance(float d, float level) {
	vec3 color=level==-11.0 ? vec3(.45,.08,.72) :
		level<0.0 ? vec3(1.,.53,.14) : level>0.0 ? vec3(.64,1.0,.38)*(level/15.0) : vec3(1.0,.28,.04);
	return color*0.85*(1.0-smoothstep(0.0,4.0,d));
}

vec3 blockRadiance(vec3 worldPos, vec4 source) {
	return blockRadiance(distance(worldPos,source.xyz - renderOrigin), source.w);
}

// An edit supersedes any older source in that voxel, including lava faces
// on its boundary. A removal (-16) contributes no replacement light.
bool superseded(vec3 source) {
	for (int i=0; i<pendingLightCount; ++i) {
		vec3 center=floor(pendingLights[i].xyz)+0.5;
		if (all(lessThanEqual(abs(source-center),vec3(0.5)))) return true;
	}
	return false;
}

vec3 lavaRadiance(vec3 worldPos) {
	vec3 light=vec3(0.0);
	// Equal sources combine by maximum brightness, so only the closest matters.
	if (heldTorchCount>0) {
		float nearest=16.0;
		for (int i=0; i<heldTorchCount; ++i) {
			vec3 delta=worldPos-heldTorches[i];
			nearest=min(nearest,dot(delta,delta));
		}
		light=blockRadiance(sqrt(nearest),-14.0);
	}
	for (int i=0; i<pendingLightCount; ++i)
		if (pendingLights[i].w!=-16.0) light=max(light,blockRadiance(worldPos,pendingLights[i]));
	if (lavaLightMask<=0) return light;
	ivec3 base=ivec3(floor(worldPos-vec3(0.5))) + ivec3(renderOrigin);
	ivec3 first=base>>3;
	int firstTile=lavaTileAt(first);
	if (firstTile==0 && all(equal((base+1)>>3,first))) return light;
	for (int z=0;z<2;++z) for (int y=0;y<2;++y) for (int x=0;x<2;++x) {
		ivec3 p=base+ivec3(x,y,z);
		int tile=all(equal(p>>3,first)) ? firstTile : lavaTileAt(p>>3);
		if (tile==0) continue;
		ivec3 local=p&7;
		int k=local.z*64+local.y*8+local.x;
		int emitter;
		if (tile>0) {
			int word=lavaCells[tile+k/16][(k/4)%4];
			int id=(word>>(8*(k%4)))&255;
			if (id==0) continue;
			emitter=lavaCells[tile+32+id/4][id%4]-1;
		} else emitter=lavaCells[-tile+k/4][k%4]-1;
		if (emitter<0) continue;
		vec4 source=lavaFaces[emitter];
		if (!superseded(source.xyz)) light=max(light,blockRadiance(worldPos,source));
	}
	return light;
}
