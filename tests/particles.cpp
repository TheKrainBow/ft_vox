#include "Particles.hpp"
#include <cassert>
#include <chrono>

using namespace particles;

static char floorAtZero(void *, ivec3 cell) { return cell.y < 0 ? STONE : AIR; }
static const mat4 view(1), projection = perspective(radians(90.f),1.f,.01f,50.f);

static void materials() {
	const ivec3 up(0,1,0), east(1,0,0);
	Material grass{GRASS,-1,true};
	assert(grass.layer(up)==blockTextureLayer(T_DRY_GRASS_TOP));
	assert(grass.layer(-up)==T_DIRT);
	assert(grass.layer(east)==blockTextureLayer(T_DRY_GRASS_SIDE));
	assert(Material{SAVANNAH_LOG_X}.layer(east)==blockTextureLayer(T_SAVANNAH_TOP));
	assert(Material{OAK_LOG}.layer(up)==blockTextureLayer(T_OAK_LOG_TOP));
	assert(Material{DIAMOND_ORE}.layer(east)==blockTextureLayer(T_DIAMOND_ORE));
	Material burning{furnaceBlock(FurnaceFace::East,true)};
	assert(burning.layer(east)==blockTextureLayer(T_LIT_FURNACE));
	assert(burning.layer(-east)==blockTextureLayer(T_FURNACE_SIDE));
}

static void movement() {
	Manager fx;
	Motion m{{0,4,-5},{},true,true,true,false};
	auto move = [&]{ fx.move(.05f,m,{SAND},AIR); };
	move();
	move();
	assert(!fx.size());
	m.grounded=false;
	m.feet.x+=1;
	move();
	assert(!fx.size());
	m.gravity=false;
	m.feet.x+=1;
	move();
	assert(!fx.size());
	m.gravity=true;
	m.swimming=true;
	m.feet.x+=1;
	move();
	assert(!fx.size());
	m.swimming=false;
	m.grounded=true;
	m.feet.x+=.5;
	move();
	assert(fx.size()==4);
	for (auto &p : fx.visible(view,projection))
		assert(p.sprite.x==Dust && p.centerSize.w>.09f && p.centerSize.x<m.feet.x);
	fx.reset();
	move();
	m.grounded=false;
	m.feet.y=2;
	move();
	assert(!fx.size());
	m.feet.y=0;
	m.landing=m.feet;
	m.descentSpeed=12;
	m.grounded=true;
	move();
	assert(fx.size()==34);
	m.landing.reset();
	move();
	assert(fx.size()==34);
	fx.reset();
	move();
	m.swimming=true;
	fx.move(.05f,m,{AIR},WATER);
	assert(fx.size()==48);
	for (auto &p : fx.visible(view,projection)) assert(p.sprite.x==Splash);
}

// Same path and contact point, different incoming speeds.
static size_t impact(float speed, char fluid) {
	Manager fx;
	Motion m{{0,1,-5},{},true,false,false,false};
	fx.move(.05f,m,{STONE},AIR);
	m.feet.y=0;
	m.descentSpeed=speed;
	if (fluid) m.submerged=.3f;
	else m.landing=m.feet;
	fx.move(.05f,m,{STONE},fluid);
	for (auto &p : fx.visible(view,projection)) {
		if (fluid==LAVA) assert(p.sprite.x==Magma || p.sprite.x==Ember);
		else if (fluid==WATER) assert(p.sprite.x==Splash && p.centerSize.y>.3f);
		else assert(p.sprite.x==Dust);
	}
	const size_t count = fx.size();
	m.landing.reset();
	fx.move(.05f,m,{STONE},fluid);
	assert(fx.size()==count);
	return count;
}

static void flight() {
	Manager fx;
	Motion m{{0,0,0},{},false,false,false,false};
	for (int i=0; i<3; ++i) {
		m.feet.z-=3;
		fx.move(.03f,m,{AIR},AIR);
	}
	assert(!fx.size());
	m.sprintFlight=true;
	fx.move(.03f,m,{AIR},AIR);
	assert(!fx.size());
	m.feet.z-=5;
	fx.move(.05f,m,{AIR},AIR);
	assert(fx.size()==2);
	fx.step(.04f,nullptr,floorAtZero);
	fx.configure(m.feet+dvec3(0,EYE_HEIGHT,-4),0);
	auto &wind = fx.visible(view,projection);
	assert(wind.size()==2);
	for (auto &p : wind) assert(p.sprite.x==Wind && p.sprite.w<-.99f);
	for (int i=0; i<4; ++i) fx.step(.1f,nullptr,floorAtZero);
	assert(!fx.size());
}

static void fade() {
	Manager fx;
	fx.destroy({0,0,-5},{FIRE}); // one rising smoke puff
	float previous = 1;
	int fading = 0;
	for (int i=0; i<250; ++i) {
		fx.step(.01f,nullptr,floorAtZero);
		for (auto &p : fx.visible(view,projection)) {
			assert(p.sprite.x==Smoke);
			if (p.appearance.x<.4f) continue;
			assert(p.appearance.y<=previous && previous-p.appearance.y<.04f);
			previous = p.appearance.y;
			++fading;
		}
	}
	assert(fading>50 && !fx.size() && previous<.01f);
}

static void portalDrift() {
	// A one-cell opening with a solid rim on all four sides.
	auto rim = [](void *context, ivec3 at) -> char {
		int axis = *static_cast<int *>(context);
		const ivec3 gate(0,0,-6);
		return at[axis]==gate[axis] && at!=gate ? OBSIDIAN : AIR;
	};
	for (char gate : {PORTAL_X,PORTAL_Z}) {
		Manager fx;
		ivec3 cell(0,0,-6);
		int axis = gate==PORTAL_X ? 2 : 0;
		for (int i=0; i<160; ++i) fx.source(cell,gate,true);
		dvec3 centre = dvec3(cell)+.5;
		for (int i=0; i<8; ++i) {
			fx.step(.1f,&axis,rim);
			size_t total = 0;
			for (int side : {-1,1}) {
				dvec3 eye = centre;
				eye[axis] += side*5.;
				fx.configure(eye,0);
				auto rotation = lookAt(vec3(0),vec3(centre-eye),vec3(0,1,0));
				auto &batch = fx.visible(rotation,projection);
				assert(batch.size()>10);
				for (auto &p : batch) {
					double offset = p.centerSize[axis]+eye[axis]-centre[axis];
					assert(p.sprite.x==Portal && offset*side>.12f+.02f*i);
					assert(rim(&axis,ivec3(floor(eye+dvec3(p.centerSize))))==AIR);
				}
				total += batch.size();
			}
			assert(total==fx.size()); // each mote stays on exactly one side
		}
	}
}

static void rainImpacts() {
	Manager fx;
	fx.configure(dvec3(0),0);
	fx.rain({0,0,-40},1,true);
	assert(!fx.size());
	fx.rain({0,0,-4},1,false);
	assert(fx.size()==1 && fx.visible(view,projection)[0].sprite.x==Splash);
	fx.reset();
	fx.rain({0,0,-4},1,true);
	assert(fx.size()==2);
	auto ring = [&]() {
		for (auto &p : fx.visible(view,projection)) if (p.sprite.x==Ripple) return p.centerSize;
		assert(false);
		return vec4(0);
	};
	auto start = ring();
	fx.step(.1f,nullptr,floorAtZero);
	auto later = ring();
	assert(vec3(start)==vec3(later) && later.w>start.w);
	for (int i=0; i<6; ++i) fx.step(.1f,nullptr,floorAtZero);
	assert(!fx.size());
}

int main() {
	rainImpacts();
	materials();
	movement();
	assert(impact(4,AIR)==0);
	for (char fluid : {char(AIR),char(WATER),char(LAVA)}) {
		assert(impact(8,fluid)<impact(17,fluid));
		assert(impact(17,fluid)<impact(24,fluid));
		assert(impact(24,fluid)==impact(90,fluid));
	}
	flight();
	portalDrift();
	fade();
	Manager fx;
	fx.configure(dvec3(0),0);
	fx.mine(.01f,ivec3(0,0,-4),{GRASS},{.5,.5,0},{0,0,-1});
	assert(fx.size()==2);
	for (auto &p : fx.visible(view,projection)) {
		assert(p.centerSize.z > -3 && p.sprite.y==T_GRASS_SIDE);
	}
	fx.reset();
	fx.destroy({0,0,-60},{STONE});
	assert(!fx.size());
	fx.destroy({0,0,4},{STONE});
	assert(fx.visible(view,projection).empty());
	fx.reset();
	fx.destroy({0,0,-5},{GLASS});
	assert(fx.size()==44);
	for (int i=0; i<90; ++i) {
		fx.step(.016f,nullptr,floorAtZero);
		float depth = 1e5;
		for (auto &p : fx.visible(view,projection)) {
			assert(p.centerSize.y>=0 && p.sprite.y==blockTextureLayer(T_GLASS));
			assert(p.appearance.w<=depth);
			depth=p.appearance.w;
		}
	}
	assert(!fx.size());
	fx.falling({.5,0,-4},GRAVEL,true);
	assert(fx.size()==12);
	fx.reset();
	fx.steam({0,0,-5});
	fx.source({0,0,-5},FIRE,true);
	fx.source({0,0,-5},LIT_FURNACE,false);
	assert(fx.size()>=11);
	fx.reset();
	for (int i=0; i<80; ++i) fx.destroy({0,1,-6},{STONE});
	assert(fx.size()==Manager::capacity);
	auto start = std::chrono::steady_clock::now();
	for (int i=0; i<300; ++i) {
		fx.step(.016f,nullptr,floorAtZero);
		fx.visible(view,projection);
		while (fx.size()<Manager::capacity) fx.destroy({0,1,-6},{STONE});
	}
	auto elapsed = std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start);
	std::cout << "2048 particles, flat floor, simulation and sorted batch: " << elapsed.count()/300 << " us/frame\n";
	fx.configure(dvec3(0),1);
	assert(fx.size()==768);
	fx.configure(dvec3(0),2);
	assert(fx.size()==192);
	fx.reset();
	assert(fx.visible(view,projection).empty());
}
