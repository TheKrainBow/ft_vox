#pragma once

// Voice chat datagrams (UDP, the server's TCP port number). 16 kHz mono, 20 ms
// frames, 8-bit mu-law. A client first sends HELLO with the token from VoiceSetup
// until the server answers ACK (its address is then known, through NAT too), then
// FRAMEs while it talks. The server relays each frame, with the speaker's id, to the
// players in range (everyone while the speaker broadcasts). Little-endian. GL-free.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace voice {

constexpr int RATE = 16000;
constexpr int FRAME = 320; // samples: 20 ms
constexpr uint8_t MAGIC = 0xF7;
enum Kind : uint8_t { HELLO = 1, ACK = 2, UP = 3, DOWN = 4 };
// Client -> server: magic kind token(8), then for UP seq(2) and FRAME bytes.
constexpr size_t HELLO_SIZE = 10, UP_SIZE = 12 + FRAME;
// Server -> client: magic ACK; magic DOWN speaker(4) seq(2) flags(1) and FRAME bytes.
constexpr size_t ACK_SIZE = 2, DOWN_SIZE = 9 + FRAME;
constexpr uint8_t FLAG_BROADCAST = 1;

// G.711 mu-law: 14-bit range in 8 bits, louder detail where the ear needs it.
inline uint8_t encodeMuLaw(int16_t sample)
{
	constexpr int BIAS = 0x84, CLIP = 32635;
	int s = sample;
	const int sign = s < 0 ? 0x80 : 0;
	if (s < 0) s = -s;
	if (s > CLIP) s = CLIP;
	s += BIAS;
	int exponent = 7;
	for (int mask = 0x4000; !(s & mask) && exponent > 0; mask >>= 1) --exponent;
	const int mantissa = (s >> (exponent + 3)) & 0x0F;
	return uint8_t(~(sign | (exponent << 4) | mantissa));
}

inline int16_t decodeMuLaw(uint8_t byte)
{
	const int u = ~byte & 0xFF;
	const int t = (((u & 0x0F) << 3) + 0x84) << ((u & 0x70) >> 4);
	return int16_t(u & 0x80 ? 0x84 - t : t - 0x84);
}

// Sequence numbers wrap: a is newer than b when it is less than half the range ahead.
inline bool newer(uint16_t a, uint16_t b) { return a != b && uint16_t(a - b) < 0x8000; }

inline void put(uint8_t *at, uint64_t v, int n) { for (int i = 0; i < n; ++i) at[i] = uint8_t(v >> (8 * i)); }
inline uint64_t get(const uint8_t *at, int n) { uint64_t v = 0; for (int i = 0; i < n; ++i) v |= uint64_t(at[i]) << (8 * i); return v; }

}
