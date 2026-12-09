# Debug log collection + join/leave chat lines

Branch `feat/debug-logs` from `main`. Decisions settled in a grilling session (2026-12-09).

## Goal

A player who started the game in log mode can opt in to send their debug output to the
server, which keeps one file per session in `logs/`. Each file starts with a hardware and
settings snapshot, so different GPU/CPU/settings combinations can be compared.
Separately, the server announces joins and leaves in the chat.

## Decisions

1. **Log mode** = `perf::enabled()` (`FT_VOX_PERF=1`, or `ft_voxDebug.exe` on Windows).
   Without it, the setting is hidden.
2. **Content sent** = everything the game writes to stdout and stderr (what `console.log` and `error.log` hold:
   perf lines, `[gl]` warnings, errors).
3. **Setting** `Send debug logs to the server`: off by default, saved in `settings.cfg`
   (`ClientSettings`), shown only in log mode.
4. **Snapshot** (`DebugInfo`): OS, CPU model, thread count, RAM, GL vendor/renderer/version,
   worker count, and every `ClientSettings` field. Sent at join (if the toggle is on), when
   the toggle is turned on, and on every settings change while it is on.
5. **Server files**: `logs/<username>/<YYYY-MM-DD_HH-MM-SS>.log`, one per connection. Each
   line gets a server timestamp; snapshots are written as a marked block
   (`==== debug info ====` ... `====`).
6. **Location**: `logs/` in the server's working directory (prod: `~/ft_vox-server/logs`).
   A world hosted from the game writes to the game's working directory.
   `make prod` creates the symlink `~/Code/ft_vox/logs -> ~/ft_vox-server/logs` (skip if
   it already exists); `logs/` goes into `.gitignore`.
7. **Limits** (network input): accepted only from joined clients; each line is capped at
   `MAX_STRING`; the cap is **200 MB per session file**, after which the server writes one
   `[truncated]` line and drops the rest of that session.
8. **Server opt-out**: `server.cfg` key `debugLogs=1` (default on). When it is off, the
   server silently drops `DebugLog`/`DebugInfo` (no reply to the client).
9. **Protocol**: `PROTOCOL_VERSION` 3 -> 4. New `Msg::DebugLog` (client -> server, a batch
   of lines, flushed about once a second) and `Msg::DebugInfo` (client -> server, the
   snapshot as text lines). Old clients are refused, so they need a launcher update.
10. **No backlog**: turning the toggle on mid-session sends only lines from that moment on
    (plus a snapshot). Earlier lines stay in the local `console.log`.
11. **Join/leave chat**: server lines `Chat{0, "", ...}` with the text `X joined the server.` and
    `X left the server.`, sent to everyone **except** that player, for every leave
    reason (quit, timeout, kick). In single-player nothing is shown.

## Where it goes

- `includes/Protocol.hpp`: bump the version; add `DebugLog { std::vector<std::string> lines; }`
  and `DebugInfo { std::vector<std::string> lines; }` with `io()`. Check the reader's vector
  size limit against `MAX_MESSAGE` (4 MB).
- `includes/ServerCore.hpp` / `srcs/ServerCore.cpp`:
  - `ServerConfig::debugLogs` (parsed with the other `server.cfg` keys).
  - `Client` gets `std::ofstream debugLog; uint64_t debugBytes; bool debugTruncated;`.
    The file is opened lazily on the first `DebugLog`/`DebugInfo`, using a sanitised username
    (`[A-Za-z0-9_-]` only: usernames come from the network) and `create_directories`.
  - Handle `Msg::DebugLog` and `Msg::DebugInfo` in the message switch (next to `Msg::Chat`).
  - Join: after `client.joined = true` (near the `log(... joined from ...)` call), send
    the join line to the others. Leave: in or next to `logLeave`, only when `client.joined`.
    The file closes when the Client is destroyed.
- Client:
  - `includes/ClientSettings.hpp`: `bool sendDebugLogs = false;` with save/load.
  - `includes/StoneEngine.hpp` / `drawSettings()`: a toggle in the Video tab (or a small
    "Debug" row) when `perf::enabled()`.
  - Capture: in log mode, add a tee for `std::cout`/`std::cerr` on all platforms (reuse the
    Windows `TeeBuf` idea from `srcs/main.cpp`) that also appends complete lines to a
    mutex-guarded queue while the toggle is on. The network thread (or the once-a-second
    perf tick) drains it into one `DebugLog` message.
  - Snapshot builder: one function returning `std::vector<std::string>`. CPU name from
    `/proc/cpuinfo` (Linux) or the registry `HARDWARE\DESCRIPTION\System\CentralProcessor\0`
    (Windows); RAM from `sysconf` or `GlobalMemoryStatusEx`; GL strings are already read at
    `StoneEngine.cpp:4621`; worker count from the chunk loader.
  - Send it at join (after `Welcome`), on toggle on, and on settings apply. In single-player
    (in-memory pipe) the same path works and writes to the game's `logs/`.
- `Makefile` `prod` / `scripts/prod-server.sh deploy`: `ln -sfn` the symlink when it is missing.
- `.gitignore`: `logs/`.
- `CLAUDE.md` (`## Commands` or Gotchas): where the logs are and how to stream them
  (`tail -f logs/<user>/*.log`).

## Tests

- Protocol round-trip for `DebugLog`/`DebugInfo` (existing protocol test style).
- ServerCore with an in-memory pipe: a log batch creates `logs/<user>/<stamp>.log` with
  timestamped lines; the 200 MB cap writes `[truncated]` once (use a small injected cap in
  the test); `debugLogs=0` writes nothing; a username like `../x` cannot escape `logs/`.
- Join/leave: a second client receives `X joined the server.` / `X left the server.`; the
  player who joined or left receives neither.

## Out of scope

Log rotation or a global quota, compression, an in-game log viewer, and a server reply
when logs are refused.
