#!/usr/bin/env python3
"""Original arcade-style sound effects for the BLING poker pod's scenes.

Every sound is synthesized from scratch the way early arcade sound chips
worked - square/pulse waves, triangle waves, an LFSR noise generator, pitch
sweeps and fast envelopes. Nothing is sampled or transcribed from any game:
each sound is a new piece in that style, timed to its scene's animation in
src/poker_pod_bling.ino (the timings are noted next to each scene).

The one exception is the game-start announcement, a recording supplied by the
pod's owner: tools/audio/shuffle_up_and_deal.wav (16 kHz 16-bit mono).

Usage:
    python3 tools/sfx_synth.py                    # writes include/sounds.h
    python3 tools/sfx_synth.py --preview DIR      # ...and a preview .wav per scene

Output is 16 kHz, 16-bit mono - the same format the firmware will play, so
what you hear here is what the pod plays (apart from the speaker itself).
"""
import os
import sys
import wave

import numpy as np

RATE = 16000


# ---------------------------------------------------------------- primitives

def t_axis(dur):
    return np.arange(int(dur * RATE)) / RATE


def phase_from_freq(freq):
    """Integrate an instantaneous-frequency array into phase (cycles)."""
    return np.cumsum(freq) / RATE


def as_freq(f, n):
    return np.full(n, float(f)) if np.isscalar(f) else np.asarray(f, float)


def square(f, dur, duty=0.5):
    """Pulse wave. duty may be an array (pulse-width sweep) - sweeping the
    width while a note plays is what gives a pulse a squelchy, vocal edge."""
    n = int(dur * RATE)
    ph = phase_from_freq(as_freq(f, n)) % 1.0
    return np.where(ph < as_freq(duty, n), 1.0, -1.0)


def triangle(f, dur):
    n = int(dur * RATE)
    ph = phase_from_freq(as_freq(f, n)) % 1.0
    return 4.0 * np.abs(ph - 0.5) - 1.0


def noise(dur, rate_hz=8000, short=False, seed=1):
    """LFSR noise like the chips used: held at rate_hz, optionally the short
    (metallic) 93-step mode."""
    n = int(dur * RATE)
    reg = seed or 1
    steps = max(1, int(n * rate_hz / RATE) + 1)
    vals = np.empty(steps)
    for i in range(steps):
        tap = 6 if short else 1
        bit = (reg ^ (reg >> tap)) & 1
        reg = (reg >> 1) | (bit << 14)
        vals[i] = 1.0 if reg & 1 else -1.0
    idx = (np.arange(n) * rate_hz / RATE).astype(int)
    return vals[np.minimum(idx, steps - 1)]


def sweep(f0, f1, dur, curve="exp"):
    n = int(dur * RATE)
    x = np.linspace(0.0, 1.0, n, endpoint=False)
    if curve == "exp":
        return f0 * (f1 / f0) ** x
    return f0 + (f1 - f0) * x


def env(dur, attack=0.003, decay=None, sustain=1.0, release=0.01):
    """Attack / (optional exponential decay) / release envelope."""
    n = int(dur * RATE)
    e = np.ones(n) * sustain
    a = min(n, int(attack * RATE))
    if a:
        e[:a] = np.linspace(0, 1, a)
    if decay:
        k = np.arange(n - a) / RATE
        e[a:] = np.exp(-k / decay)
    r = min(n, int(release * RATE))
    if r:
        e[-r:] *= np.linspace(1, 0, r)
    return e


def note(name):
    """'A4' -> Hz."""
    names = {"C": -9, "C#": -8, "D": -7, "D#": -6, "E": -5, "F": -4, "F#": -3,
             "G": -2, "G#": -1, "A": 0, "A#": 1, "B": 2}
    octave = int(name[-1])
    semis = names[name[:-1]] + (octave - 4) * 12
    return 440.0 * 2 ** (semis / 12)


class Track:
    def __init__(self, dur):
        self.buf = np.zeros(int(dur * RATE) + 1)

    def add(self, at, sig, vol=1.0):
        i = int(at * RATE)
        if i >= len(self.buf):
            return
        sig = sig[: len(self.buf) - i]
        self.buf[i : i + len(sig)] += sig * vol

    def finish(self, peak=0.85):
        """Normalized float samples, with a 5 ms fade so a cut never clicks."""
        return normalize(self.buf, peak)


def normalize(sig, peak=0.85):
    out = np.array(sig, float)
    m = np.max(np.abs(out)) or 1.0
    out = out / m * peak
    k = min(len(out), int(0.005 * RATE))
    out[-k:] *= np.linspace(1, 0, k)
    return out


def to_pcm(sig):
    return np.clip(np.round(sig * 32767), -32768, 32767).astype("<i2")


def write_wav(path, sig):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(to_pcm(sig).tobytes())


def mix(*sigs):
    """Sum signals of different lengths (shorter ones padded with silence)."""
    n = max(len(x) for x in sigs)
    out = np.zeros(n)
    for x in sigs:
        out[: len(x)] += x
    return out


def blip(f, dur, wave_fn=square, decay=0.05, **kw):
    return wave_fn(f, dur, **kw) * env(dur, decay=decay)


def arpeggio(notes, step, wave_fn=square, decay=0.08, gap=0.0, **kw):
    parts = []
    for n_ in notes:
        f = note(n_) if isinstance(n_, str) else n_
        parts.append(blip(f, step - gap, wave_fn, decay=decay, **kw))
        if gap:
            parts.append(np.zeros(int(gap * RATE)))
    return np.concatenate(parts)


# ---------------------------------------------------------------- scenes

def scene_maze():
    """Maze chase - ~3.2 s. The muncher chomps across (0-2.2 s, mouth cycle
    100 ms/frame), the chaser follows and leaves ~2.75 s, text settles
    ~3.2 s."""
    # Chomp: "WA-ka" pairs, 82 ms each half (164 ms a pair), back to back.
    # Two slightly different pulse tones - WA bends down a little, ka bends
    # up a little - each with a pulse-width sweep for a buzzy, squelchy,
    # vocal edge. Instant attack, short decay, hard cut (a 1.5 ms ramp only
    # so the cut doesn't click). WA is accented.
    half = 0.082

    def chomp(f0, f1, w0, w1):
        n = int(half * RATE)
        sig = square(sweep(f0, f1, half), half, duty=np.linspace(w0, w1, n))
        e = 0.55 + 0.45 * np.exp(-np.arange(n) / RATE / 0.03)  # quick decay, no fade-out
        k = int(0.0015 * RATE)
        e[-k:] *= np.linspace(1, 0, k)
        return sig * e

    wa = normalize(chomp(330, 285, 0.18, 0.42), 0.85)
    ka = normalize(chomp(300, 345, 0.42, 0.18), 0.7)  # WA is the accent
    end = normalize(arpeggio(["E5", "G#5", "B5", "E6"], 0.09, duty=0.5, decay=0.06), 0.85)

    # On the pod these are separate sounds fired by the animation: each dot
    # eaten plays the next half (WA, ka, WA, ...) and the run plays when the
    # chaser leaves. This preview places them where that happens: dots at
    # x = 8/20/32 are eaten at 0.72/1.26/1.80 s, the chaser leaves ~2.75 s.
    tr = Track(3.25)
    for k, at in enumerate((0.72, 1.26, 1.80)):
        tr.add(at, wa if k % 2 == 0 else ka)
    tr.add(2.75, end)
    return tr.buf, {"maze_wa": wa, "maze_ka": ka, "maze_end": end}


def scene_family():
    """Robotron family - 2.95 s. Old text lifts off (0-0.45 s), the family
    rises bottom to top (0.45-2.45 s, walk frame every 150 ms), new text
    fades in (2.45-2.95 s)."""
    tr = Track(2.95)
    # Lift-off: fast upward zap.
    tr.add(0.0, square(sweep(220, 1400, 0.3), 0.3, duty=0.125) * env(0.3, decay=0.12), 0.5)
    # Rise: stepped climbing pulse with a fast arpeggio shimmer.
    d = 2.0
    tt = t_axis(d)
    base = sweep(180, 720, d)
    shimmer = np.array([1.0, 1.25, 1.5])[(tt / 0.035).astype(int) % 3]
    tr.add(0.45, square(base * shimmer, d, duty=0.125) * env(d, attack=0.05, release=0.1), 0.3)
    # Footsteps: a tick on every walk frame.
    s = 0.45
    while s < 2.4:
        tr.add(s, noise(0.03, 12000, short=True) * env(0.03, decay=0.008), 0.35)
        s += 0.15
    # Rescued: bright rising chime as the text fades in.
    tr.add(2.45, arpeggio(["C6", "E6", "G6", "C7"], 0.11, wave_fn=triangle, decay=0.12), 0.6)
    out = tr.finish()
    return out, {"family": out}


def scene_frog():
    """Frog crossing - ~3.1 s. A car speeds past (0-0.9 s), then the frog
    hops across: 7 hops every 240 ms from 0.95 s (airborne 120 ms). Text
    follows from 1.91 s."""
    tr = Track(3.15)
    # Car: buzzy engine with a pitch drop as it passes, loudest mid-pass.
    d = 0.9
    tt = t_axis(d)
    pitch = 150 - 45 * tt / d
    loud = np.sin(np.pi * tt / d) ** 1.5
    engine = square(pitch, d, duty=0.3) * 0.7 + noise(d, 3000) * 0.3
    tr.add(0.0, engine * loud, 0.4)
    # Hops: a springy upward blip each time it leaves the ground.
    for k in range(7):
        at = 0.95 + k * 0.24
        tr.add(at, square(sweep(420, 1050, 0.07), 0.07, duty=0.25) * env(0.07, release=0.02), 0.45)
        tr.add(at + 0.1, blip(180, 0.03, decay=0.01), 0.25)  # landing tap
    # Safe across: a little skipping tune as the blinds follow it in.
    tr.add(2.65, arpeggio(["G5", "C6", "E6", "C6", "G6"], 0.085, duty=0.25, decay=0.05), 0.45)
    out = tr.finish()
    return out, {"frog": out}


def scene_invaders():
    """Invaders - ~3.9 s. The formation marches across (0-2.9 s, a step
    every 300 ms), then the text slides in behind it (2.2-3.9 s)."""
    tr = Track(3.95)
    # March: a deep two-note thump per step.
    pattern = [98.0, 73.4]
    for k in range(10):
        at = k * 0.3
        f = pattern[k % 2]
        tr.add(at, square(f, 0.11, duty=0.5) * env(0.11, decay=0.05), 0.55)
    # Shots from below, each answered by a crunchy hit.
    for at in (0.45, 1.35, 2.25):
        tr.add(at, square(sweep(1800, 260, 0.16), 0.16, duty=0.125) * env(0.16, decay=0.07), 0.35)
        tr.add(at + 0.17, noise(0.22, 6000) * env(0.22, decay=0.06), 0.4)
    # Wave cleared as the new blinds slide in.
    tr.add(3.2, arpeggio(["A4", "E5", "A5"], 0.13, duty=0.5, decay=0.1), 0.45)
    out = tr.finish()
    return out, {"invaders": out}


def liftoff():
    """Old text scrolling up and off at the start of every rise scene."""
    return square(sweep(220, 1400, 0.3), 0.3, duty=0.125) * env(0.3, decay=0.12)


def scene_qbert():
    """Q*bert - 3.15 s: text exits 0-0.45, rises 0.45-2.65, text fades in
    2.65-3.15. A springy hop every 0.3 s, each a step higher, as he climbs."""
    tr = Track(3.15)
    tr.add(0.0, liftoff(), 0.45)
    for k in range(7):
        at = 0.5 + k * 0.3
        f0 = 260 * 2 ** (k / 6)
        boing = triangle(sweep(f0, f0 * 2.2, 0.06), 0.06) * env(0.06, release=0.01)
        land = square(sweep(f0 * 1.6, f0 * 0.9, 0.08), 0.08, duty=0.25) * env(0.08, decay=0.03)
        tr.add(at, boing, 0.55)
        tr.add(at + 0.07, land, 0.3)
    tr.add(2.65, arpeggio(["D5", "F#5", "A5", "D6"], 0.1, wave_fn=triangle, decay=0.09), 0.6)
    out = tr.finish()
    return out, {"qbert": out}


def scene_donkey_kong():
    """Donkey Kong - ~3.5 s: the climber runs across (gone 1.84 s, step every
    120 ms) chased by two rolling barrels (gone 2.66 s); text follows from
    2.09 s."""
    tr = Track(3.55)
    for k in range(int(1.84 / 0.12)):
        f = 200 if k % 2 == 0 else 240
        tr.add(k * 0.12, blip(f, 0.04, duty=0.5, decay=0.012), 0.35)
    d = 2.66
    tt = t_axis(d)
    roll = 0.55 + 0.45 * (np.sin(2 * np.pi * tt / 0.2) > 0)
    rumble = (square(62, d, duty=0.5) * 0.6 + noise(d, 900) * 0.4) * roll
    tr.add(0.0, rumble * env(d, attack=0.2, release=0.25), 0.35)
    tr.add(2.75, arpeggio(["C5", "E5", "G5", "E5", "C6"], 0.1, duty=0.25, decay=0.07), 0.5)
    out = tr.finish()
    return out, {"donkey_kong": out}


def scene_galaga():
    """Galaga - ~3.3 s: fighter slides in (0-0.4 s) as the bee flutters in
    (0-0.6 s), fires at 0.70 s, the bee bursts at 0.95 s (0.45 s), the
    fighter flies off from 1.40 s (gone 2.57 s), text follows from 2.09 s."""
    tr = Track(3.3)
    d = 0.6
    flutter = 900 + 250 * np.sin(2 * np.pi * 13 * t_axis(d))
    tr.add(0.0, triangle(flutter, d) * env(d, attack=0.02, release=0.08), 0.3)
    tr.add(0.0, square(sweep(160, 420, 0.4), 0.4, duty=0.25) * env(0.4, attack=0.05, release=0.1), 0.25)
    tr.add(0.70, square(sweep(2200, 500, 0.14), 0.14, duty=0.25) * env(0.14, decay=0.06), 0.4)
    boom = noise(0.45, 5000) * env(0.45, decay=0.12) + square(sweep(300, 60, 0.45), 0.45) * env(0.45, decay=0.1) * 0.5
    tr.add(0.95, boom, 0.55)
    d = 1.17
    tr.add(1.40, square(sweep(300, 1500, d), d, duty=0.125) * env(d, attack=0.05, release=0.3), 0.28)
    tr.add(2.6, arpeggio(["G5", "B5", "D6", "G6"], 0.09, duty=0.5, decay=0.06), 0.45)
    out = tr.finish()
    return out, {"galaga": out}


def scene_robotron():
    """Robotron brain - 3.25 s: text exits 0-0.45, the brain rises
    0.45-2.75, text fades in 2.75-3.25. A menacing pulsing drone with
    electric crackle."""
    tr = Track(3.25)
    tr.add(0.0, liftoff(), 0.45)
    d = 2.3
    tt = t_axis(d)
    throb = 0.5 + 0.5 * (np.sin(2 * np.pi * 4 * tt) > 0)
    drone = square(sweep(70, 110, d), d, duty=0.3) * throb
    tr.add(0.45, drone * env(d, attack=0.1, release=0.2), 0.4)
    for at in (0.8, 1.3, 1.75, 2.15, 2.45):
        tr.add(at, noise(0.08, 10000, short=True) * env(0.08, decay=0.02), 0.35)
        tr.add(at, square(sweep(1800, 900, 0.08), 0.08, duty=0.125) * env(0.08, decay=0.03), 0.25)
    tr.add(2.75, arpeggio(["A4", "C5", "D#5", "A5"], 0.11, duty=0.25, decay=0.09), 0.5)
    out = tr.finish()
    return out, {"robotron": out}


def snake_timing():
    """Replicates buildSnakePath() / stepCelebrationSnake(): returns the
    times (s) each pellet is eaten and when the snake has left the screen."""
    wp_x = [-1, 3, 3, 8, 8, 13, 13, 17, 17, 20]
    wp_y = [1, 1, 3, 3, 0, 0, 2, 2, 1, 1]
    x, y = wp_x[0], wp_y[0]
    path = [(x, y)]
    for wx, wy in zip(wp_x[1:], wp_y[1:]):
        while (x, y) != (wx, wy) and len(path) < 80:
            x += (wx > x) - (wx < x)
            y += (wy > y) - (wy < y)
            path.append((x, y))
    pellets = [(6, 3), (10, 0), (15, 2)]
    eat = [path.index(p) for p in pellets]
    length = 5 + 2 * len(pellets)
    last_visible = max(i for i, (px, _) in enumerate(path) if 0 <= px < 20)
    end_step = last_visible + length
    return [s * 0.045 for s in eat], end_step * 0.045


def scene_snake():
    """Snake - slithers along a fixed path a step every 45 ms, eating three
    pellets (growing each time), then the text drags in (0.45 s)."""
    eats, gone = snake_timing()
    tr = Track(gone + 0.45)
    d = gone
    tick = (np.sin(2 * np.pi * t_axis(d) / 0.09) > 0.6).astype(float)
    tr.add(0.0, triangle(110, d) * tick * env(d, release=0.05), 0.15)
    for k, at in enumerate(eats):
        f = 500 * 1.26 ** k
        tr.add(at, square(sweep(f, f * 2, 0.08), 0.08, duty=0.25) * env(0.08, release=0.02), 0.5)
    tr.add(gone, arpeggio(["E5", "A5", "C#6"], 0.1, duty=0.5, decay=0.07), 0.45)
    out = tr.finish()
    return out, {"snake": out}


def scene_joust():
    """Joust - 3.95 s: text exits 0-0.45, the rider rises 0.45-3.45 on a
    wing beat, text fades in 3.45-3.95."""
    tr = Track(3.95)
    tr.add(0.0, liftoff(), 0.45)
    k = 0
    at = 0.5
    while at < 3.4:
        flap = noise(0.12, 2500 + 150 * k) * env(0.12, attack=0.03, release=0.06)
        tr.add(at, flap, 0.4)
        tr.add(at, square(sweep(180 + 12 * k, 120 + 12 * k, 0.1), 0.1, duty=0.5) * env(0.1, decay=0.04), 0.3)
        at += 0.27
        k += 1
    tr.add(3.45, arpeggio(["F5", "A5", "C6", "F6"], 0.11, wave_fn=triangle, decay=0.1), 0.6)
    out = tr.finish()
    return out, {"joust": out}


def scene_plumber():
    """Plumber - ~2.8 s: runs in grabbing coins at 0.28 and 0.60 s, jumps at
    0.95 s and stomps the mushroom at 1.25 s, gone by 1.8 s; text follows
    from 1.16 s to 2.76 s."""
    tr = Track(2.8)
    for at in (0.28, 0.60):
        tr.add(at, blip(1320, 0.05, duty=0.5, decay=0.03), 0.4)
        tr.add(at + 0.05, blip(1760, 0.2, duty=0.5, decay=0.08), 0.4)
    tr.add(0.95, square(sweep(330, 1100, 0.18), 0.18, duty=0.25) * env(0.18, release=0.04), 0.45)
    squish = square(sweep(500, 90, 0.12), 0.12, duty=0.5) * env(0.12, decay=0.05)
    tr.add(1.25, squish, 0.55)
    tr.add(1.25, noise(0.06, 3000) * env(0.06, decay=0.02), 0.3)
    tr.add(2.15, arpeggio(["G5", "D6", "G6"], 0.11, duty=0.5, decay=0.08), 0.45)
    out = tr.finish()
    return out, {"plumber": out}


def scene_centipede():
    """Centipede - ~2.75 s: the chain crawls in from the right, legs
    rippling every 120 ms, eating the three mushrooms on its way, gone by
    2.35 s; text follows from 1.75 s."""
    tr = Track(2.8)
    notes = [130.8, 155.6, 174.6, 155.6]
    k = 0
    at = 0.0
    while at < 2.3:
        tr.add(at, blip(notes[k % 4], 0.09, duty=0.25, decay=0.03), 0.4)
        tr.add(at + 0.06, noise(0.025, 9000, short=True) * env(0.025, decay=0.006), 0.2)
        at += 0.12
        k += 1
    # It eats each mushroom as its head reaches it: (40 - x) * 25 ms for
    # mushrooms at x = 31, 18, 5 (CENT_MUSHROOM_X / CENT_MS_PER_PX).
    for x in (31, 18, 5):
        at = (40 - x) * 0.025
        crunch = mix(noise(0.09, 7000) * env(0.09, decay=0.025),
                     square(sweep(700, 180, 0.09), 0.09, duty=0.25) * env(0.09, decay=0.03))
        tr.add(at, crunch, 0.6)
    tr.add(2.35, arpeggio(["C5", "D#5", "G5", "C6"], 0.09, duty=0.25, decay=0.07), 0.45)
    out = tr.finish()
    return out, {"centipede": out}


def scene_grunts():
    """Grunts - 2.95 s: text exits 0-0.45, the grunts march up 0.45-2.45
    (walk frame every 150 ms), text fades in 2.45-2.95."""
    tr = Track(2.95)
    tr.add(0.0, liftoff(), 0.45)
    at = 0.45
    k = 0
    while at < 2.4:
        f = 82 if k % 2 == 0 else 92
        stomp = mix(square(f, 0.1, duty=0.4) * env(0.1, decay=0.035), noise(0.05, 2000) * env(0.05, decay=0.015) * 0.5)
        tr.add(at, stomp, 0.55)
        at += 0.15
        k += 1
    tr.add(2.45, arpeggio(["D5", "F5", "A5", "D6"], 0.11, duty=0.5, decay=0.09), 0.5)
    out = tr.finish()
    return out, {"grunts": out}


def pong_timing():
    """Replicates stepCelebrationPong(): ball moves 1 px per 14 ms, 37 px a
    crossing; returns paddle-hit times, wall-bounce times, the miss time and
    when the ball has left the court."""
    ms = 0.014
    cross = 37
    hits = [(k + 1) * cross * ms for k in range(4)]
    miss = (4 * cross + 38) * ms   # passes the right paddle's column
    gone = (4 * cross + 41) * ms   # ballX > MATRIX_WIDTH + 1
    walls = []
    prev = None
    for s in range(1, int(gone / ms) + 1):
        ys = (s * 5) // 9
        ph = ys % 14
        y = ph if ph < 7 else 14 - ph
        if y in (0, 7) and prev not in (0, 7):
            walls.append(s * ms)
        prev = y
    return hits, walls, miss, gone


def scene_pong():
    """Pong - a four-hit rally, then the right paddle misses and the ball
    goes out; the text drags in after (0.45 s)."""
    hits, walls, miss, gone = pong_timing()
    tr = Track(gone + 0.45)
    for at in hits:
        tr.add(at, square(980, 0.045) * env(0.045, release=0.008), 0.45)
    for at in walls:
        tr.add(at, square(490, 0.03) * env(0.03, release=0.006), 0.3)
    tr.add(miss, square(sweep(240, 180, 0.4), 0.4) * env(0.4, release=0.05), 0.4)
    out = tr.finish()
    return out, {"pong": out}


def scene_digdug():
    """Dig Dug - ~3.35 s: the digger tunnels in (0-0.72 s), shoots the pump
    (0.72-0.92 s), pumps the Pooka up in three stages (0.92/1.12/1.32 s),
    it pops at 1.52 s, the digger tunnels off (1.77-2.89 s), text drags in
    (0.45 s)."""
    tr = Track(3.35)

    def dig(start, end):
        at = start
        while at < end:
            tr.add(at, noise(0.03, 4000) * env(0.03, decay=0.01), 0.3)
            tr.add(at, blip(150, 0.03, decay=0.01), 0.2)
            at += 0.12

    dig(0.0, 0.72)
    tr.add(0.72, square(sweep(400, 1600, 0.2), 0.2, duty=0.125) * env(0.2, release=0.03), 0.3)
    for k, at in enumerate((0.92, 1.12, 1.32)):
        f = 300 * 1.3 ** k
        pump = noise(0.12, 7000) * env(0.12, decay=0.04) * 0.6 + square(sweep(f, f * 1.4, 0.12), 0.12, duty=0.5) * env(0.12, decay=0.05)
        tr.add(at, pump, 0.45)
    pop = mix(noise(0.25, 8000) * env(0.25, decay=0.05), square(sweep(900, 120, 0.15), 0.15) * env(0.15, decay=0.04))
    tr.add(1.52, pop, 0.6)
    dig(1.77, 2.89)
    tr.add(2.9, arpeggio(["C6", "G5", "C6", "E6"], 0.09, duty=0.25, decay=0.06), 0.45)
    out = tr.finish()
    return out, {"digdug": out}


# Blind-change alert: three gong strikes, then the scene starts this long
# after the last one (the firmware reads ALERT_* from sounds.h).
ALERT_STRIKES = (0.0, 0.8, 1.6)
ALERT_PAUSE_AFTER = 2.0


def gong(f0=440.0, dur=1.9):
    """A gong: inharmonic partials (as a real gong's are), each decaying at
    its own rate, a slight downward pitch sag, and a soft mallet thump.
    Pitched well above the pods' 23 mm speakers' low cutoff (~500-800 Hz
    for the bulk of the energy): pure sine partials have no harmonics to
    carry a low note the way the scenes' square waves do, so a low gong
    simply vanishes on them. Upper partials are kept strong for the same
    reason."""
    tt = t_axis(dur)
    out = np.zeros(len(tt))
    partials = [(1.0, 1.0, 1.1), (1.47, 0.8, 0.8), (2.09, 0.7, 0.6),
                (2.56, 0.5, 0.45), (3.31, 0.35, 0.3), (4.1, 0.25, 0.2)]
    sag = 1.0 - 0.015 * (1 - np.exp(-tt / 0.3))
    for ratio, amp, decay in partials:
        ph = np.cumsum(f0 * ratio * sag) / RATE
        out += amp * np.sin(2 * np.pi * ph) * np.exp(-tt / decay)
    thump = noise(0.03, 4000) * env(0.03, decay=0.01)
    out[: len(thump)] += thump * 0.4
    a = int(0.004 * RATE)
    out[:a] *= np.linspace(0, 1, a)
    return out


def scene_alert():
    """Played before every blind change: three strikes 0.8 s apart, ringing
    out into the 2 s pause before the scene starts."""
    total = ALERT_STRIKES[-1] + ALERT_PAUSE_AFTER
    tr = Track(total)
    g = gong()
    for at in ALERT_STRIKES:
        tr.add(at, g)
    out = tr.finish()
    return out, {"alert_gong": out}


def scene_game_start():
    """The recorded "Shuffle up and deal" announcement, played as a game's
    first level arrives. To replace it, overwrite the .wav (same format)."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "audio", "shuffle_up_and_deal.wav")
    with wave.open(path, "rb") as w:
        if (w.getnchannels(), w.getsampwidth(), w.getframerate()) != (1, 2, RATE):
            raise ValueError("%s must be %d Hz 16-bit mono" % (path, RATE))
        pcm = np.frombuffer(w.readframes(w.getnframes()), "<i2")
    out = normalize(pcm / 32768.0)
    return out, {"game_start": out}


SCENES = {
    "00_game_start": scene_game_start,
    "00_alert": scene_alert,
    "01_maze": scene_maze,
    "02_family": scene_family,
    "03_frog": scene_frog,
    "04_invaders": scene_invaders,
    "05_qbert": scene_qbert,
    "06_donkey_kong": scene_donkey_kong,
    "07_galaga": scene_galaga,
    "08_robotron": scene_robotron,
    "09_snake": scene_snake,
    "10_joust": scene_joust,
    "11_plumber": scene_plumber,
    "12_centipede": scene_centipede,
    "13_grunts": scene_grunts,
    "14_pong": scene_pong,
    "15_digdug": scene_digdug,
}

def write_header(path, clips):
    lines = [
        "// Generated by tools/sfx_synth.py - do not edit; rerun it instead.",
        "// Original synthesized sound effects, plus the recorded game-start",
        "// announcement (see that script), 16 kHz",
        "// 16-bit mono, played by the audio task in poker_pod_bling.ino.",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "const uint32_t SOUND_SAMPLE_RATE = %d;" % RATE,
        "",
        "struct SoundClip { const int16_t *data; uint32_t len; };",
        "",
        "// Blind-change alert: the scene starts this long after the alert begins.",
        "const uint32_t ALERT_LEAD_MS = %d;" % round((ALERT_STRIKES[-1] + ALERT_PAUSE_AFTER) * 1000),
        "",
    ]
    for name, sig in clips.items():
        pcm = to_pcm(sig)
        ident = name.upper()
        lines.append("// %s: %.2f s" % (name, len(pcm) / RATE))
        lines.append("const int16_t SND_%s_DATA[] = {" % ident)
        for i in range(0, len(pcm), 20):
            lines.append("  " + ", ".join(str(int(v)) for v in pcm[i:i + 20]) + ",")
        lines.append("};")
        lines.append("const SoundClip SND_%s = { SND_%s_DATA, %d };" % (ident, ident, len(pcm)))
        lines.append("")
    with open(path, "w") as f:
        f.write("\n".join(lines))


if __name__ == "__main__":
    # sfx_synth.py [--preview DIR] [--header PATH]
    args = sys.argv[1:]
    preview = args[args.index("--preview") + 1] if "--preview" in args else None
    header = args[args.index("--header") + 1] if "--header" in args else \
        os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "include", "sounds.h")
    clips = {}
    if preview:
        os.makedirs(preview, exist_ok=True)
    for name, fn in SCENES.items():
        out, scene_clips = fn()
        clips.update(scene_clips)
        if preview:
            path = os.path.join(preview, name + ".wav")
            write_wav(path, normalize(out))
            print("wrote", path)
    write_header(header, clips)
    total = sum(len(c) for c in clips.values()) * 2
    print("wrote %s (%d clips, %.0f KB of audio)" % (os.path.normpath(header), len(clips), total / 1024))
