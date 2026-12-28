// Floor and wall variants share one shaft. Bits 16..18 encode the support
// normal and bits 20..21 select a pair of opposing faces.
vec3 torchVertex(int type, vec2 uv, out vec2 atlasUV) {
	int mount = (type>>16)&7;
	int pair = type>>20;
	bool first = gl_VertexID<6;
	float side = first ? -.0625 : .0625;
	vec2 edge = (uv-.5)*.125;
	vec3 p = pair==0 ? vec3(edge.x,.75*uv.y,side) :
		pair==1 ? vec3(side,.75*uv.y,edge.x) :
		vec3(edge.x,first ? 0. : .75,edge.y);
	atlasUV = pair==2 ? vec2(.48,first ? .96 : .28) :
		vec2(.5+edge.x*1.94,.995-.74*uv.y);
	if (mount!=0) {
		vec2 n = mount==1 ? vec2(1,0) : mount==2 ? vec2(0,1) :
			mount==3 ? vec2(-1,0) : vec2(0,-1);
		p.xz += n*(.47*p.y-.5);
		p.y += .17;
	}
	return p;
}
