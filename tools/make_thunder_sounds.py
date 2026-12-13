#!/usr/bin/env python3
"""Synthesizes the thunderstorm sounds into sounds/thunder/ and sounds/rain/ (placeholders,
CC0: made here from noise, no samples). Run from the repo root: python3 tools/make_thunder_sounds.py

- buzz/:  the charge crackling and humming where a bolt is about to strike (~1.6 s, rising)
- crack/: the bolt's crack, heard close (~1 s)
- near/:  a clap and its rumble (~6 s)
- far/:   a distant rumble, highs absorbed by the air (~7 s)
- blast/: a strike right next to you: a crack, a saturated boom and its rumble (~5 s)
- rain/:  steady rain, a seamless loop (6 s)
Pure Python (no numpy); deterministic: the same files every run.
"""
import math
import os
import random
import struct
import wave


def write(path, samples, rate):
    peak = max(1e-9, max(abs(s) for s in samples))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", int(s / peak * 0.9 * 32767)) for s in samples))


def lowpass(samples, cutoff, rate, passes=1):
    a = 1.0 - math.exp(-2.0 * math.pi * cutoff / rate)
    for _ in range(passes):
        y, out = 0.0, []
        for x in samples:
            y += a * (x - y)
            out.append(y)
        samples = out
    return samples


def highpass(samples, cutoff, rate):
    low = lowpass(samples, cutoff, rate)
    return [x - l for x, l in zip(samples, low)]


def swells(rng, n, rate, count, start, spread):
    """An envelope of `count` rolls: each rises fast and dies slowly, spread over time."""
    env = [0.0] * n
    for i in range(count):
        at = start + rng.random() * spread * (0.3 + 0.7 * i / max(1, count - 1))
        rise, fall, level = 0.03 + 0.25 * rng.random(), 0.4 + 1.2 * rng.random(), 0.35 + 0.65 * rng.random()
        for k in range(max(0, int(at * rate)), n):
            t = k / rate - at
            env[k] += level * (t / rise if t < rise else math.exp(-(t - rise) / fall))
    return env


def crack(rng, rate, length=1.0):
    n = int(length * rate)
    noise = [rng.uniform(-1, 1) for _ in range(n)]
    sharp = highpass(noise, 1500, rate)
    body = lowpass(noise, 400, rate, 2)
    out = []
    strikes = [0.0] + [0.03 + 0.1 * rng.random() for _ in range(2)]
    for k in range(n):
        t = k / rate
        e = sum(math.exp(-(t - s) / 0.05) for s in strikes if t >= s)
        out.append(e * (sharp[k] * 1.2 + body[k] * 3.0) + 0.6 * math.exp(-t / 0.3) * body[k] * 4.0)
    return out


def rumble(rng, rate, length, cutoff, rolls, clap):
    n = int(length * rate)
    noise = [rng.uniform(-1, 1) for _ in range(n)]
    low = lowpass(noise, cutoff, rate, 3)
    env = swells(rng, n, rate, rolls, 0.1 if clap else 0.3, length * 0.5)
    out = [low[k] * env[k] * 8.0 for k in range(n)]
    if clap:
        c = crack(rng, rate, 0.8)
        for k in range(len(c)):
            out[k] += c[k] * 0.5
    fade = int(0.5 * rate)
    for k in range(fade):
        out[n - 1 - k] *= k / fade
    return out


def buzz(rng, rate, length=1.6):
    n = int(length * rate)
    hiss = highpass([rng.uniform(-1, 1) for _ in range(n)], 3000, rate)
    out, phase = [], 0.0
    crackles = sorted(rng.random() * length for _ in range(int(40 * length)))
    for k in range(n):
        t = k / rate
        rise = (t / length) ** 1.5
        phase += 2 * math.pi * (100.0 + 20.0 * rise + 3.0 * math.sin(t * 37.0)) / rate
        hum = sum(math.sin(phase * h) / h for h in range(1, 7))  # a rough, saw-like hum
        flutter = 0.6 + 0.4 * math.sin(t * 2 * math.pi * 9.0 + rng.random() * 0.3)
        c = sum(math.exp(-(t - s) / 0.004) for s in crackles if 0.0 <= t - s < 0.03)
        out.append(rise * (0.35 * hum * flutter + hiss[k] * (0.15 + 1.5 * c)))
    fade = int(0.08 * rate)
    for k in range(fade):
        out[k] *= k / fade
    return out


def blast(rng, rate, length=5.0):
    n = int(length * rate)
    noise = [rng.uniform(-1, 1) for _ in range(n)]
    sharp = highpass(noise, 2000, rate)
    body = lowpass(noise, 150, rate, 2)
    tail = rumble(rng, rate, length, 220.0, 4, False)
    out, phase = [], 0.0
    for k in range(n):
        t = k / rate
        phase += 2 * math.pi * (30.0 + 45.0 * math.exp(-t / 0.25)) / rate  # the boom drops 75 -> 30 Hz
        boom = math.sin(phase) * math.exp(-t / 0.45)
        snap = sharp[k] * math.exp(-t / 0.015) * 3.0  # the first few ms: everything at once
        roar = body[k] * math.exp(-t / 0.9) * 10.0
        x = 2.5 * boom + snap + roar + 0.6 * tail[k] * min(1.0, t / 0.3)
        out.append(math.tanh(1.8 * x))  # driven into saturation: it is louder than the speakers
    fade = int(0.5 * rate)
    for k in range(fade):
        out[n - 1 - k] *= k / fade
    return out


def rain(rng, rate, length=6.0, overlap=0.5):
    n, m = int(length * rate), int(overlap * rate)
    total = n + m
    hiss = lowpass(highpass([rng.uniform(-1, 1) for _ in range(total)], 500, rate), 5000, rate)
    out = [0.0] * total
    for k in range(total):
        t = k / rate
        out[k] = hiss[k] * (0.8 + 0.2 * math.sin(2 * math.pi * 0.23 * t) * math.sin(2 * math.pi * 0.07 * t + 1.0))
    for _ in range(int(350 * total / rate)):  # drops on leaves and ground: short taps, a few loud
        at, size = rng.randrange(total), 0.15 + 0.85 * rng.random() ** 4
        decay, tone = rate * (0.002 + 0.004 * rng.random()), 1.0 if rng.random() < 0.5 else -1.0
        for k in range(at, min(total, at + int(decay * 5))):
            out[k] += size * tone * rng.uniform(0.2, 1.0) * math.exp(-(k - at) / decay)
    # The extra `overlap` at the end fades into the start: the loop has no seam.
    for k in range(m):
        w = k / m
        out[k] = out[k] * w + out[n + k] * (1.0 - w)
    return out[:n]


def main():
    rng = random.Random(20261213)
    for i in range(1, 3):
        write("sounds/thunder/buzz/buzz%d.wav" % i, buzz(rng, 22050), 22050)
    for i in range(1, 4):
        write("sounds/thunder/crack/crack%d.wav" % i, crack(rng, 22050), 22050)
    for i in range(1, 4):
        write("sounds/thunder/near/near%d.wav" % i, rumble(rng, 22050, 6.0, 260.0, 5, True), 22050)
    for i in range(1, 4):
        write("sounds/thunder/far/far%d.wav" % i, rumble(rng, 11025, 7.0, 110.0, 6, False), 11025)
    for i in range(1, 3):
        write("sounds/thunder/blast/blast%d.wav" % i, blast(rng, 22050), 22050)
    write("sounds/rain/rain_loop.wav", rain(rng, 22050), 22050)


if __name__ == "__main__":
    main()
