// miniaudio and stb_vorbis implementations (both fetched by `make deps`, the subject
// allows audio libraries). GCC warnings inside miniaudio itself, not our code:
// stringop-overflow on its 64-bit atomics at -O3, unused-but-set in its WAV reader without -O,
// maybe-uninitialized on its PCM frame counter at -O3,
// unused-result where its ALSA backend drains a wakeup pipe with read() (glibc with
// _FORTIFY_SOURCE, Ubuntu's default, marks read() warn_unused_result).
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wunused-result"

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
