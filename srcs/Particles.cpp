#include "Particles.hpp"
#include "BlockMaterial.hpp"
#include "PlayerFootprint.hpp"
#include "Placement.hpp"

namespace particles {
namespace {
struct Profile {
	float acceleration, drag, life, width, spin, growth;
	bool collide, luminous;
};
constexpr Profile profiles[] = {
	// vertical acceleration, drag, seconds, blocks, radians/s, size change
	{-17, 1.5, .76, .13, 9, -.3, true, false}, // chip
	{-10, 3, .46, .08, 5, -.5, true, false}, // dust
	{3, 2, 1.3, .095, 0, .35, false, false}, // bubble
	{-15, 1, .42, .075, 3, -.55, true, false}, // splash
	{-12, .5, 1.1, .068, 0, 0, true, false}, // drip
	{1, 2, .38, .16, 0, -.62, false, true}, // flame
	{.8, 1, 1.55, .18, .65, 1.1, true, false}, // smoke
	{.5, 1, 1.5, .055, 4, -.7, false, true}, // ember
	{-12, .8, .68, .09, 3, -.4, true, true}, // magma
	{0, 3, .35, .15, 0, .4, false, true}, // lava bubble
	{1, 1, .95, .22, .6, 1, true, false}, // steam
	{.16, .6, 1.35, .095, 1, -.4, true, true}, // portal
	{0, 0, .235, .62, 0, .2, false, false}, // sprint flight
	{0, 0, .42, .11, 0, 3.5, false, false} // rain ring
};
static_assert(std::size(profiles) == Count);
constexpr size_t budgets[] = {Manager::capacity, 768, 192};
constexpr float rates[] = {1, .5f, .16f};
constexpr ivec3 front[] = {{-1,0,0},{1,0,0},{0,0,-1},{0,0,1}};
int major(vec3 v) {
	v = abs(v);
	return v.y > v.x && v.y > v.z ? 1 : v.x > v.z ? 0 : 2;
}
}

int Material::layer(ivec3 n) const {
	if (plant >= 0) return -1 - plant;
	if (isFurnace(block))
		return blockTextureLayer(n.y ? (n.y > 0 ? T_FURNACE_TOP : T_FURNACE_BOTTOM) :
			n != front[int(furnaceFace(block))] ? T_FURNACE_SIDE : isLitFurnace(block) ? T_LIT_FURNACE : T_FURNACE);
	if (block == GRASS) {
		if (n.y < 0) return T_DIRT;
		return blockTextureLayer(n.y ? (dry ? T_DRY_GRASS_TOP : jungle ? T_JUNGLE_GRASS_TOP : T_GRASS_TOP)
			: dry ? T_DRY_GRASS_SIDE : jungle ? T_JUNGLE_GRASS_SIDE : T_GRASS_SIDE);
	}
	if (block == SAVANNAH_LOG_X) return blockTextureLayer(n.x ? T_SAVANNAH_TOP : T_ACACIA_HORIZONTAL);
	if (block == SAVANNAH_LOG_Z) return blockTextureLayer(n.z ? T_SAVANNAH_TOP : n.x ? T_ACACIA_HORIZONTAL : T_SAVANNAH_SIDE);
	if (block == SNOW_LAYER) return blockTextureLayer(T_SNOW_LAYER);
	if (coralCube(block)) return blockTextureLayer(TextureType(T_CORAL + block - CORAL));
	if (n.y) switch (block) {
		case CRAFTING_TABLE: return blockTextureLayer(n.y > 0 ? T_CRAFTING_TOP : T_PLANKS);
		case SAVANNAH_LOG: return blockTextureLayer(T_SAVANNAH_TOP);
		case JUNGLE_LOG: return blockTextureLayer(T_JUNGLE_TOP);
		case OAK_LOG: return blockTextureLayer(T_OAK_LOG_TOP);
		case SPRUCE_LOG: return T_LOG_TOP;
		case CACTUS: return T_CACTUS_TOP;
	}
	return portalMaterial(block) - 1;
}

Manager::Manager() {
	pool.reserve(capacity);
	batch.reserve(capacity);
}

void Manager::reset() {
	pool.clear();
	previous.reset();
	target.reset();
	ambientTime = stride = windDistance = swimTime = miningTime = 0;
	wet = false;
}

float Manager::random() {
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return float(seed >> 8) / 16777216.f;
}

vec3 Manager::spread() { return vec3{random(),random(),random()} * 2.f - 1.f; }

void Manager::configure(dvec3 camera, int setting) {
	eye = camera;
	quality = std::clamp(setting, 0, 2);
	if (pool.size() > budgets[quality]) pool.resize(budgets[quality]);
}

void Manager::emit(Kind kind, dvec3 pos, vec3 v, float scale, Material mat, ivec3 normal) {
	const float distance = float(length(pos - eye));
	const float rate = rates[quality] * std::clamp((32.f-distance)/20.f, 0.f, 1.f);
	// Leave room for direct interactions even beside a large lava lake.
	const bool ambient = kind >= Drip && kind != Steam;
	if (pool.size() >= budgets[quality] * (ambient ? 3 : 4) / 4 || random() >= rate) return;
	const auto &p = profiles[kind];
	float spin = (random()*2-1)*p.spin;
	int tile = int(random()*16);
	if (mat.block == GLASS) tile = (tile & 3) + (random() < .5f ? 0 : 12);
	if (isTreeLog(mat.block) || isPlank(mat.block)) spin *= .58f;
	if (isOre(mat.block)) scale *= .88f;
	if (kind==Chip && isFlower(mat.block)) tile = (tile & 12) + 1 + (tile & 1);
	const int8_t gateAxis = mat.block==PORTAL_X ? 2 : 0;
	float life = p.life*(.72f+.56f*random());
	if (kind==Ripple) life *= scale;
	pool.push_back({pos,v,0,life,p.width*scale*(.7f+.6f*random()),
		p.spin > 1 ? random()*6.28f : 0, spin, mat.layer(normal), tile, kind,
		p.luminous || mat.block == GLOWSTONE, false, kind==Chip && (isLeaf(mat.block) || isFlower(mat.block)),
		gateAxis, kind==Portal ? int(std::floor(pos[gateAxis])) : 0});
}

void Manager::destroy(ivec3 cell, Material mat) {
	if (distance(eye,dvec3(cell)+.5) > 32 || isPortal(mat.block) || mat.block == AIR) return;
	if (mat.block == FIRE) { emit(Smoke,dvec3(cell)+.5,{0,1,0}); return; }
	if (isLiquid(mat.block) && !isFlower(mat.block)) return;
	const bool light = isLeaf(mat.block) || isFlower(mat.block);
	const int count = light ? 24 : mat.block == GLASS ? 44 : 36;
	for (int i=0; i<count; ++i) {
		vec3 r = spread();
		ivec3 n(0);
		int axis = major(r);
		n[axis] = r[axis] < 0 ? -1 : 1;
		vec3 v = r*(light ? 1.4f : 2.6f) + vec3(0,1.35,0);
		if (mat.block == SNOW_LAYER) r.y = (r.y+1)*.125f-1;
		emit(Chip,dvec3(cell)+.5+dvec3(r)*.48,v,mat.block == GLASS ? .85f : 1.f,mat,n);
	}
}

void Manager::mine(float dt, std::optional<ivec3> cell, Material mat, dvec3 origin, vec3 dir) {
	if (mat.block == FIRE || isPortal(mat.block)) cell.reset();
	if (target != cell) miningTime = 0;
	target = cell;
	if (!cell || (miningTime -= dt) > 0) return;
	miningTime = .095f;
	// Entry plane of the targeted cell, including rays parallel to a face.
	double enter = -1e20;
	ivec3 n(0);
	for (int i=0; i<3; ++i) if (std::abs(dir[i]) > 1e-7f) {
		double t = ((*cell)[i] + (dir[i] < 0) - origin[i]) / dir[i];
		if (t > enter) {
			enter = t;
			n = ivec3(0);
			n[i] = dir[i] < 0 ? 1 : -1;
		}
	}
	if (enter < 0 || enter > 6) return;
	for (int i=0; i<2; ++i) {
		dvec3 offset = clamp(origin + dvec3(dir)*enter - dvec3(*cell) + dvec3(spread())*.11, .05, .95);
		for (int j=0; j<3; ++j) if (n[j]) offset[j] = .5 + .55*n[j];
		emit(Chip,dvec3(*cell)+offset,vec3(n)*1.3f+spread()*.8f+vec3(0,1,0),.7f,mat,n);
	}
}

static vec3 radial(float angle) {
	return {std::cos(angle),0,std::sin(angle)};
}

void Manager::ground(Material mat, dvec3 at, float speed) {
	constexpr float threshold = 5.f, maximum = 24.f;
	if (playerPassable(mat.block) || speed <= threshold) return;
	const float force = std::min(1.f,(speed-threshold)/(maximum-threshold));
	const int count = 12+int(60*force);
	float phase = random()*6.28f;
	for (int i=0; i<count; ++i) {
		vec3 out = radial(phase+6.283f*(i+random())/count);
		vec3 v = out*(1.6f+random()*(2.5f+force));
		v.y = 1.1f+random()*(1.6f+force);
		emit(Dust,at+dvec3(out)*(.15+.28*random())+dvec3(0,.075,0),v,1.55f,mat);
	}
}

void Manager::sprint(Material mat, dvec3 feet, vec3 back) {
	if (playerPassable(mat.block)) return;
	const vec3 side(-back.z,0,back.x);
	for (int i=0; i<4; ++i) {
		float sign = i%2 ? 1.f : -1.f;
		vec3 offset = back*(.08f+.23f*random())+side*(sign*(.16f+.15f*random()));
		vec3 velocity = back*(1.4f+random())+side*(sign*(.7f+1.6f*random()));
		velocity.y = 1.5f+random()*1.55f;
		emit(Dust,feet+dvec3(offset)+dvec3(0,.075,0),velocity,1.65f,mat);
	}
}

void Manager::splash(dvec3 surface, float speed, bool lava) {
	const float force = std::clamp(speed/24.f,0.f,1.f);
	const int count = lava ? 14+int(22*force) : 24+int(48*force);
	const float phase = random()*6.28f;
	for (int i=0; i<count; ++i) {
		vec3 out = radial(phase+6.283f*(i+random())/count);
		vec3 v = out*(.9f+random()*(2.1f+force));
		v.y = 2.2f+random()*(2.2f+force*2);
		dvec3 pos = surface+dvec3(out)*(.23+.28*random())+dvec3(0,.055,0);
		if (lava) emit(i%4 ? Magma : Ember,pos,v*.74f);
		else emit(Splash,pos,v,1.75f+force*.45f);
	}
}

void Manager::wind(dvec3 feet, vec3 forward, float speed, float distance) {
	// Spawn in a ring outside the sight line, including straight up/down flight.
	vec3 up = std::abs(forward.y)>.96f ? vec3(0,0,1) : vec3(0,1,0);
	vec3 right = normalize(cross(forward,up));
	up = cross(right,forward);
	windDistance += distance;
	while (windDistance >= 2.5f) {
		windDistance -= 2.5f;
		float a = random()*6.283f;
		vec3 side = right*std::cos(a)+up*std::sin(a);
		vec3 offset = side*(1.3f+random()*.85f)+forward*(4.f+random()*1.4f);
		// Slip past the player at a slower relative speed than stationary terrain.
		emit(Wind,feet+dvec3(0,EYE_HEIGHT,0)+dvec3(offset),forward*std::max(1.f,speed-16.f));
	}
}

void Manager::move(float dt, Motion m, Material floor, char liquid) {
	const dvec3 delta = m.feet - previous.value_or(m.feet);
	const float moved = float(length(delta));
	const bool discontinuity = !previous || moved > (m.sprintFlight ? 11 : 8);
	previous = m.feet;
	const float travel = float(length(dvec2(delta.x,delta.z)));
	if (!discontinuity && m.sprintFlight && !m.gravity && !liquid && moved>.001f && dt>0)
		wind(m.feet,vec3(delta)/moved,moved/dt,moved);
	else windDistance = 0;
	const bool resetMotion = discontinuity || !m.gravity;
	if (resetMotion || m.swimming || liquid) {
		if (liquid && !wet && !resetMotion) {
			dvec3 surface = m.feet+dvec3(0,m.submerged,0);
			splash(surface,m.descentSpeed,isLava(liquid));
		}
		if (!resetMotion && isWater(liquid) && m.swimming && moved>.001f && (swimTime -= dt) <= 0) {
			swimTime = .1f;
			emit(Bubble,m.feet+dvec3(0,.4,0)+dvec3(spread())*.28,{0,.7,0});
		}
		stride = 0;
	} else {
		if (m.landing) ground(floor,*m.landing,m.descentSpeed);
		if (m.grounded && m.sprint && travel > .0001f) {
			stride += travel;
			const vec3 back = -vec3(delta.x,0,delta.z)/travel;
			while (stride >= .30f) {
				stride -= .30f;
				sprint(floor,m.feet+dvec3(back)*double(stride),back);
			}
		} else stride = 0;
	}
	wet = liquid != AIR;
}

void Manager::falling(dvec3 bottom, char block, bool impact) {
	if (impact) {
		for (int i=0; i<12; ++i) {
			vec3 r = spread();
			r[std::abs(r.x)>std::abs(r.z) ? 0 : 2] = random()<.5f ? -1.08f : 1.08f;
			r.y = .12f;
			emit(Dust,bottom+dvec3(r)*.5,r*1.7f+vec3(0,random(),0),1.2f,{block});
		}
	} else {
		vec3 r = spread();
		r.y = -.16f;
		emit(Dust,bottom+dvec3(r)*.45,r+vec3(0,-.8,0),.65f,{block});
	}
}

void Manager::steam(ivec3 cell) {
	for (int i=0; i<9; ++i)
		emit(Steam,dvec3(cell)+dvec3(.5,1.04,.5)+dvec3(spread())*dvec3(.39,0,.39),
			spread()*.5f+vec3(0,1.2,0));
}

void Manager::rain(dvec3 at, float intensity, bool water) {
	const float scale = .65f + .55f*intensity;
	if (water) emit(Ripple,at+dvec3(0,.008,0),vec3(0),scale);
	vec3 v = spread()*.75f;
	v.y = (.9f+random()*1.2f)*scale;
	emit(Splash,at+dvec3(0,.025,0),v,scale);
}

void Manager::drip(dvec3 at) { emit(Drip,at,{0,-.3,0}); }

void Manager::torch(dvec3 tip, float scale) {
	emit(Flame,tip,{0,.48,0},scale);
	if (random()<.28f) emit(Smoke,tip,vec3(0,.72,0)+spread()*.18f,scale);
	if (random()<.09f) emit(Ember,tip,vec3(0,1.2,0)+spread()*.48f);
}

void Manager::source(ivec3 cell, char b, bool nether) {
	dvec3 c = dvec3(cell)+.5;
	dvec3 jitter = dvec3(spread())*dvec3(.39,0,.39);
	if (isTorch(b)) {
		torch(dvec3(cell)+dvec3(placement::torchTip(b)),.94f);
	} else if (isPortal(b)) {
		if (random()<.35f) {
			// Start clear of the depth-writing gate and stay on that side.
			int axis = b == PORTAL_X ? 2 : 0;
			float side = random()<.5f ? -1.f : 1.f;
			vec3 v = spread()*.38f, offset = spread()*.46f;
			offset[axis] = side*(.12f+.18f*random());
			v[axis] = side*(.32f+.68f*random());
			emit(Portal,c+dvec3(offset),v,1,{b});
		}
	} else if (isLitFurnace(b)) {
		dvec3 n(front[int(furnaceFace(b))]);
		torch(c+n*.55+dvec3(0,-.18,0)+jitter*abs(dvec3(n.z,0,n.x))*.45,.68f);
	} else if (b == FIRE) torch(c+jitter,1.3f);
	else if (isLava(b)) {
		c.y = cell.y + lavaHeight(b)/15. + .04;
		float r = random();
		if (r < .012f) emit(Magma,c+jitter,spread()*.65f+vec3(0,3.6,0));
		else if (r < .054f) emit(Foam,c+jitter,{0,.14,0});
		else if (r < .074f) emit(Smoke,c+jitter,{0,.5,0});
		else if (r < .1f) emit(Ember,c+jitter,vec3(0,1,0)+spread()*.45f);
	}
	if (nether && (isLava(b) || b == FIRE) && random()<.025f)
		emit(Ember,c+jitter+dvec3(0,random()*2,0),spread()*.6f+vec3(0,.55,0),.65f);
}

bool Manager::ambientTick(float dt) {
	ambientTime += dt;
	if (ambientTime < .1f) return false;
	ambientTime = std::fmod(ambientTime,.1f);
	return true;
}

// Integrate in bounded steps. Only a voxel crossing needs a terrain lookup.
void Manager::step(float dt, void *world, Read read) {
	dt = std::clamp(dt,0.f,.1f);
	const int steps = std::max(1,int(std::ceil(dt*45)));
	const float h = dt/steps;
	for (size_t i=0; i<pool.size();) {
		auto &p = pool[i];
		const auto &cfg = profiles[p.kind];
		p.age += dt;
		if (p.age >= p.life || distance(p.position,eye)>36) {
			p = pool.back();
			pool.pop_back();
			continue;
		}
		++i;
		if (p.resting) continue;
		p.angle += p.spin*dt;
		if (p.kind == Bubble && !isWater(read(world,ivec3(floor(p.position))))) {
			p.age = p.life;
			continue;
		}
		for (int sub=0; sub<steps; ++sub) {
			if (p.flutter) {
				p.velocity.y -= 5.f*h;
				p.velocity.x += std::sin(p.angle)*3.f*h;
			} else p.velocity.y += cfg.acceleration*h;
			p.velocity *= 1.f/(1.f+h*cfg.drag);
			const dvec3 advance = dvec3(p.velocity)*double(h);
			if (!cfg.collide) { p.position += advance; continue; }
			for (int axis : {0,2,1}) {
				const double old = p.position[axis];
				p.position[axis] += advance[axis];
				if (std::floor(old) == std::floor(p.position[axis])) continue;
				char b = read(world,ivec3(floor(p.position)));
				if (playerPassable(b) && !(isLiquid(b) && (p.kind==Drip || p.kind==Splash || p.kind==Magma))) continue;
				double edge = std::floor(old)+(advance[axis]>0);
				p.position[axis] = edge - std::copysign(.28*p.size,advance[axis]);
				// Slide out past the rim instead of passing through obsidian
				// and popping back into view on the other side of the block.
				if (p.kind==Portal) {
					p.velocity[axis] = 0;
					continue;
				}
				p.velocity[axis] *= -.19f;
				if (axis == 1) {
					if (p.kind==Drip || p.kind==Splash || p.kind==Magma) p.age = p.life;
					p.velocity *= vec3(.55,1,.55);
					p.spin *= .45f;
					if (std::abs(p.velocity.y)<.38f) p.resting = true;
				}
			}
			if (p.resting) break;
		}
	}
}

const std::vector<Instance>& Manager::visible(const mat4 &view, const mat4 &projection, int height) {
	batch.clear();
	// Include the filter footprint of the shader-expanded quads at all four edges.
	const float pixel = 2.f/(std::max(1,height)*projection[1][1]);
	for (const Particle &p : pool) {
		const vec3 rel = vec3(p.position-eye);
		const vec4 camera = view*vec4(rel,1);
		const vec4 clip = projection*camera;
		const float age = p.age/p.life;
		const bool cloud = p.kind==Smoke || p.kind==Steam;
		const float growth = cloud ? 1.f-(1.f-age)*(1.f-age) : age;
		const float size = p.size*(1+profiles[p.kind].growth*growth);
		const float extent = size + clip.w*pixel;
		if (age>=1 || clip.w<.07f || std::abs(clip.z)>clip.w ||
			std::abs(clip.x)>clip.w+projection[0][0]*extent ||
			std::abs(clip.y)>clip.w+projection[1][1]*extent) continue;
		// Match the simulation's spherical distance cutoff, including screen corners.
		float opacity = (1-smoothstep(cloud ? .35f : .57f,1.f,age))*smoothstep(.07f,.32f,clip.w)
			*(1-smoothstep(25.f,35.f,length(rel)));
		vec4 sprite(p.kind,p.layer,p.tile,p.angle);
		if (cloud || p.kind==Portal) opacity *= smoothstep(0.f,.1f,age);
		if (p.kind == Portal) {
			// A live gate is a window into another dimension. A mote drifting
			// away on the far side must not peek through gaps in its depth mask.
			const int axis = p.gateAxis;
			const float side = p.position[axis] < p.gateCell+.5 ? -1.f : 1.f;
			float separation = side*float(eye[axis]-(p.gateCell+.5));
			opacity *= smoothstep(0.f,.22f,separation);
		}
		if (p.kind == Wind) {
			opacity *= smoothstep(0.f,.18f,age);
			sprite = vec4(float(Wind),normalize(p.velocity));
		}
		if (opacity < .004f) continue;
		batch.push_back({vec4(rel,size),sprite,vec4(age,opacity,p.glow,clip.w)});
	}
	std::sort(batch.begin(),batch.end(),[](const Instance &a,const Instance &b) {
		return a.appearance.w>b.appearance.w;
	});
	return batch;
}
}
