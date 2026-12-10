# 20261210-01 — Sound engine and proximity voice chat

## Status
accepted

## Context
Subject V.4 requires a different ambient music for each biome, with smooth transitions; sounds for walking, attacking and swimming, for players and monsters; and volume that falls with distance. Stereo sound is a bonus. Chapter IV allows "libraries for image loading, window management, audio, and mathematical operations" as long as they are downloaded by a script and never committed, and forbids "a library that does the heavy lifting for you". On top of the subject, the user wants proximity voice chat for up to 32 players, and a broadcast mode for ops. Settled in a grilling session on 2026-12-10.

## Decision
- **Audio library: miniaudio 0.11.21** (one header, pinned by tag) **plus stb_vorbis** (for `.ogg`), both fetched by `make deps`, git-ignored and compiled in `srcs/miniaudio.cpp`. One library covers output, microphone capture, mixing, 3D placement and decoding, on Linux and Windows (MinGW, no DLL).
- **Others' sounds need no messages.** Steps, swim strokes, splashes, punches and wind are worked out by each client from `World::entities` (walk phase, swim phase, swing, speed), which is already synced; breaks and places come from `Edits`. Mobs get the same treatment when they exist.
- **Voice goes over UDP, on the server's TCP port number.** Over TCP, one lost packet holds back everything behind it, which is bad for live speech. At join, the server sends `VoiceSetup` over TCP: the port, a random 64-bit token for this player, and the range. The client speaks first (HELLO with the token) so the server learns its address even behind a NAT, and waits for ACK. With no ACK after 5 s, the voice chat is shown as blocked: there is no fallback to TCP.
- **Codec: 16 kHz mono, 8-bit mu-law, 20 ms frames** (16 KB/s for each player talking). No extra library to build for two platforms.
- **The server picks who hears what.** `VoiceRelay`, on its own thread, forwards a frame only to players within `voiceDistance` (32 blocks, from `server.cfg`), or to everyone while an op broadcasts (`/broadcast`, not saved). This saves bandwidth and keeps talk private, the same way `playerDistance` works for entities. Packets with the wrong size or an unknown token are dropped with no reply, and each player can send at most 50 frames per second.
- **Protocol 7.**

## Rejected alternatives
- OpenAL Soft or SDL audio: they must be built from source, and cross-built for MinGW, for no feature miniaudio lacks.
- Voice over the existing TCP connection: simpler, but a single loss delays all speech behind it.
- Opus: about 5 times less bandwidth, but one more library to build on both platforms. Kept in `docs/TODO.md` for when bandwidth matters.
- Clients filtering voices by distance themselves: every client would receive every voice, eavesdropping would be trivial, and bandwidth would grow with the square of the player count.
- Sound messages from the server: they would duplicate state every client already has.

## Consequences
- Operators must open the port in UDP as well as TCP. A hosted world's voice starts when it is opened to the network, and the host talks to its own server over 127.0.0.1.
- Voice chat is IPv4 only, like the TCP listener.
- The positional sound itself (panning, distance fade, Doppler) is computed by miniaudio's engine. If a reviewer argues that this is "heavy lifting" and denies the stereo bonus, the fix is to do the panning and fade ourselves, with miniaudio only as a mixer.
- Without an audio device, the game is silent and reports no error. No microphone means no voice chat, and the rest of the game still works.
