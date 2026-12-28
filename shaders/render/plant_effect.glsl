// Bits 14..15 are independent of the texture layer, attachment and tint.
// Keep in sync with plantEffect() in StoneEngine.cpp.
const int EFFECT_FIRE = 1;
const int EFFECT_PORTAL_X = 2;
const int EFFECT_PORTAL_Z = 3;
int plantEffect(int type) { return (type >> 14) & 3; }
