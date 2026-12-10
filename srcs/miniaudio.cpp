// miniaudio and stb_vorbis implementations (both fetched by `make deps`, the subject
// allows audio libraries). Two GCC false positives inside miniaudio itself, not our code:
// stringop-overflow on its 64-bit atomics at -O3, unused-but-set in its WAV reader without -O.
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
