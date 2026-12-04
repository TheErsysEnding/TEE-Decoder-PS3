#!/usr/bin/env python3
"""mksounds.py - TEE Media Player PS3 asset tool (Mac, Python 3 standard library only): synthesizes the player's UI
sounds (mp_assets.h MP_SND_*) and writes them as C (48 kHz, stereo, 16-bit, mp_sounds[]) and as WAV copies.

    python3 mksounds.py <out.c> <wav_dir>

The C table holds the sounds mp_assets.h's enum names, in its order (read from the header next to this tool:
../../src/core/mp_assets.h); a sound made here that the header does not name yet (V0.0.2: "notify", the gallery's
note for new files - proposed to the driver as MP_SND_NOTIFY) is written as its WAV only, for review.

Sine and FM partials with exponential envelopes, a little stereo width (panned notes, a few cents of detune between
the channels, decorrelated noise), a short Schroeder reverb on the startup chord. Every sound starts and ends on
exactly zero (raised-cosine fades) and peaks at its own level, at most -1 dBFS. Deterministic: random.Random with a
fixed seed, no time stamps. All original work of this project."""
import math
import random
import struct
import sys
import wave

RATE = 48000
TWO_PI = 2.0 * math.pi
CEILING_DBFS = -1.0

# mp_assets.h's first comment holds a slash followed by an asterisk, which -Wcomment (in -Wall) reports: until the
# header words it otherwise, the generated file wraps the include in a pragma that clang and GCC honour
ASSETS_INCLUDE = (
    "/* mp_assets.h's first comment holds a slash followed by an asterisk (the path of the generated files), which\n"
    '   -Wcomment (part of -Wall) reports; until the header words it otherwise, its include is wrapped (clang and GCC\n'
    '   both honour this pragma) */\n'
    '#pragma GCC diagnostic push\n'
    '#pragma GCC diagnostic ignored "-Wcomment"\n'
    '#include "mp_assets.h"\n'
    '#pragma GCC diagnostic pop\n')


def note(name):
    """'A4' = 440 Hz, equal temperament; sharps as '#'."""
    names = {'C': -9, 'C#': -8, 'D': -7, 'D#': -6, 'E': -5, 'F': -4, 'F#': -3, 'G': -2, 'G#': -1, 'A': 0,
             'A#': 1, 'B': 2}
    pitch, octave = name[:-1], int(name[-1])
    return 440.0 * 2.0 ** ((names[pitch] + 12 * (octave - 4)) / 12.0)


def cents(f, c):
    return f * 2.0 ** (c / 1200.0)


def silence(seconds):
    n = int(round(seconds * RATE))
    return [0.0] * n, [0.0] * n


def pan_gains(pan):
    """equal-power pan, -1 = left .. 1 = right"""
    a = (pan + 1.0) * math.pi / 4.0
    return math.cos(a), math.sin(a)


def env_value(t, attack, decay):
    """raised-cosine attack over `attack` s, then exponential decay with time constant `decay` s"""
    if t < 0.0:
        return 0.0
    if t < attack:
        return 0.5 - 0.5 * math.cos(math.pi * t / attack)
    return math.exp(-(t - attack) / decay)


def add_fm(buf, start, dur, f, amp, pan=0.0, attack=0.002, decay=0.05, ratio=1.0, index=0.0, index_decay=0.05,
           detune=0.0, partials=((1.0, 1.0),), index_attack=0.0):
    """adds an FM voice to buf (L, R) at `start` s for `dur` s: carrier f (each partial: frequency multiple and gain),
    modulator ratio x f, modulation index decaying from `index` with time constant `index_decay` (rising over
    `index_attack` first, for a bloom); the channels detuned by +-detune cents"""
    L, R = buf
    gl, gr = pan_gains(pan)
    n0 = int(round(start * RATE))
    n = int(round(dur * RATE))
    for out, g, dt in ((L, gl, -detune), (R, gr, detune)):
        fc = cents(f, dt)
        for i in range(n):
            j = n0 + i
            if j >= len(out):
                break
            t = i / RATE
            e = env_value(t, attack, decay)
            if e < 1e-6 and t > attack:
                break
            if index_attack > 0.0 and t < index_attack:
                idx = index * (0.35 + 0.65 * math.sin(0.5 * math.pi * t / index_attack))
            else:
                idx = index * math.exp(-(t - index_attack) / index_decay)
            mod = idx * math.sin(TWO_PI * fc * ratio * t)
            s = 0.0
            for mult, pg in partials:
                s += pg * math.sin(TWO_PI * fc * mult * t + mult * mod)
            out[j] += amp * g * e * s


def add_noise_sweep(buf, rng, start, dur, f0, f1, amp, q=1.6):
    """band-passed noise whose centre frequency glides exponentially from f0 to f1 (a state-variable filter), each
    channel its own noise; a smooth swell / fade envelope"""
    L, R = buf
    n0 = int(round(start * RATE))
    n = min(int(round(dur * RATE)), len(L) - n0)
    for out in (L, R):
        low = band = 0.0
        for i in range(n):
            t = i / n
            fc = f0 * (f1 / f0) ** t
            g = 2.0 * math.sin(math.pi * fc / RATE)
            x = rng.uniform(-1.0, 1.0)
            high = x - low - band / q
            band += g * high
            low += g * band
            e = math.sin(math.pi * min(1.0, t / 0.85) * 0.5) ** 2 * (1.0 - t) ** 1.5
            out[n0 + i] += amp * e * band


class Comb:
    def __init__(self, size, feedback, damp):
        self.buf = [0.0] * size
        self.i = 0
        self.fb = feedback
        self.damp = damp
        self.store = 0.0

    def run(self, x):
        y = self.buf[self.i]
        self.store = y * (1.0 - self.damp) + self.store * self.damp
        self.buf[self.i] = x + self.store * self.fb
        self.i = (self.i + 1) % len(self.buf)
        return y


class Allpass:
    def __init__(self, size, g=0.5):
        self.buf = [0.0] * size
        self.i = 0
        self.g = g

    def run(self, x):
        b = self.buf[self.i]
        y = -x + b
        self.buf[self.i] = x + b * self.g
        self.i = (self.i + 1) % len(self.buf)
        return y


def reverb(buf, wet, room=0.80, damp=0.35):
    """a small Schroeder / Freeverb-style room: 4 damped combs and 2 allpasses per channel, the right channel's delays
    23 samples longer (decorrelation); returns dry + wet"""
    L, R = buf
    combs = (1116, 1188, 1277, 1356)
    alls = (556, 441)
    scale = RATE / 44100.0
    out = []
    for ch, x in enumerate((L, R)):
        spread = 23 * ch
        cs = [Comb(int((c + spread) * scale), room, damp) for c in combs]
        aps = [Allpass(int((a + spread) * scale)) for a in alls]
        y = []
        for v in x:
            s = 0.0
            inp = v * 0.25
            for c in cs:
                s += c.run(inp)
            for a in aps:
                s = a.run(s)
            y.append(v + wet * s)
        out.append(y)
    return out[0], out[1]


def short_term_db(L, R, window=0.030):
    """the loudest `window` s of the sound: its mean power (both channels) in dBFS"""
    w = max(1, int(round(window * RATE)))
    p = [(a * a + b * b) / 2.0 for a, b in zip(L, R)]
    acc = sum(p[:w])
    best = acc
    for i in range(w, len(p)):
        acc += p[i] - p[i - w]
        best = max(best, acc)
    return 10.0 * math.log10(best / w + 1e-30)


def finish(buf, level_db, fade_in=0.0015, fade_out=0.02):
    """raised-cosine fades so the sound starts and ends on zero, then scaled so its loudest 30 ms have the mean power
    level_db dBFS (the sounds' relative loudness), never above a peak of -1 dBFS; returns int16 frames"""
    L, R = buf
    n = len(L)
    fi = max(2, int(round(fade_in * RATE)))
    fo = max(2, int(round(fade_out * RATE)))
    for i in range(n):
        g = 1.0
        if i < fi:
            g *= 0.5 - 0.5 * math.cos(math.pi * i / fi)
        k = n - 1 - i
        if k < fo:
            g *= 0.5 - 0.5 * math.cos(math.pi * k / fo)
        L[i] *= g
        R[i] *= g
    peak = max(max(abs(v) for v in L), max(abs(v) for v in R))
    if peak <= 0.0:
        raise SystemExit('a silent sound')
    gain = 10.0 ** ((level_db - short_term_db(L, R)) / 20.0)
    ceiling = 10.0 ** (CEILING_DBFS / 20.0)
    if peak * gain > ceiling:
        gain = ceiling / peak
    pcm = []
    for a, b in zip(L, R):
        pcm.append(int(round(a * gain * 32767.0)))
        pcm.append(int(round(b * gain * 32767.0)))
    pcm[0] = pcm[1] = pcm[-1] = pcm[-2] = 0
    return pcm


# ---- the sounds ---------------------------------------------------------------------------------------------------

def snd_move(rng):
    """focus moved: a soft, very short wooden / glass tick"""
    buf = silence(0.050)
    # a woody body and two glassy partials, all very short
    add_fm(buf, 0.0, 0.05, 1046.5, 0.55, pan=0.0, attack=0.0012, decay=0.0095, ratio=1.0, index=0.6,
           index_decay=0.004, detune=3)
    add_fm(buf, 0.0, 0.05, 2093.0, 0.32, pan=-0.08, attack=0.0008, decay=0.0055, detune=4)
    add_fm(buf, 0.0, 0.05, 3135.9, 0.16, pan=0.08, attack=0.0006, decay=0.0035, detune=4)
    return finish(buf, -22.0, fade_in=0.0008, fade_out=0.012)


def bell(buf, start, f, amp, pan, decay, bright=1.0, dur=0.20):
    """a bright FM bell note: harmonic modulator, index falling quickly; plus a soft octave partial"""
    add_fm(buf, start, dur, f, amp, pan=pan, attack=0.0025, decay=decay, ratio=2.0, index=1.15 * bright,
           index_decay=0.03, detune=3, partials=((1.0, 1.0), (2.0, 0.12)))


def snd_select(rng):
    """confirm / open: a bright two-note rise (a fifth up)"""
    buf = silence(0.190)
    bell(buf, 0.000, note('E6'), 0.75, -0.18, 0.040, dur=0.10)
    bell(buf, 0.055, note('B6'), 0.85, 0.18, 0.050, dur=0.135)
    return finish(buf, -13.5, fade_out=0.035)


def snd_back(rng):
    """back / close: a softer two-note fall (a fourth down)"""
    buf = silence(0.190)
    add_fm(buf, 0.000, 0.11, note('G5'), 0.8, pan=0.18, attack=0.004, decay=0.045, ratio=1.0, index=0.55,
           index_decay=0.04, detune=3, partials=((1.0, 1.0), (2.0, 0.10)))
    add_fm(buf, 0.060, 0.13, note('D5'), 0.85, pan=-0.18, attack=0.004, decay=0.055, ratio=1.0, index=0.45,
           index_decay=0.05, detune=3, partials=((1.0, 1.0), (2.0, 0.10)))
    return finish(buf, -15.0, fade_out=0.04)


def snd_error(rng):
    """not possible / failed: a low, muted double tone (a semitone apart, the second lower)"""
    buf = silence(0.260)
    for start, f in ((0.000, note('A#3')), (0.125, note('A3'))):
        add_fm(buf, start, 0.13, f, 0.8, pan=0.0, attack=0.006, decay=0.045, ratio=1.0, index=0.9,
               index_decay=0.06, detune=4, partials=((1.0, 1.0), (2.0, 0.35), (3.0, 0.10)))
    return finish(buf, -13.0, fade_out=0.04)


def snd_play(rng):
    """playback starts: a short airy upward sweep that lands on a soft tonal chime"""
    buf = silence(0.380)
    add_noise_sweep(buf, rng, 0.0, 0.26, 450.0, 4000.0, 2.0, q=1.5)
    # the landing: a soft fifth, A5 and E6
    add_fm(buf, 0.185, 0.195, note('A5'), 0.40, pan=-0.10, attack=0.020, decay=0.075, ratio=2.0, index=0.7,
           index_decay=0.05, detune=4)
    add_fm(buf, 0.195, 0.185, note('E6'), 0.30, pan=0.10, attack=0.020, decay=0.065, ratio=2.0, index=0.6,
           index_decay=0.05, detune=4)
    return finish(buf, -13.5, fade_in=0.004, fade_out=0.05)


def snd_toggle(rng):
    """a switch in the settings: a crisp click and its softer echo (attacks of about 2 ms: crisp, not clicky)"""
    buf = silence(0.070)
    L, R = buf
    # the contact: a short burst of high-passed noise
    prev = 0.0
    for i in range(int(0.005 * RATE)):
        x = rng.uniform(-1.0, 1.0)
        hp = x - prev
        prev = x
        e = env_value(i / RATE, 0.0018, 0.0008)
        L[i] += 0.16 * e * hp
        R[i] += 0.16 * e * hp
    add_fm(buf, 0.0, 0.03, 1760.0, 0.65, pan=0.0, attack=0.0018, decay=0.0042, ratio=1.5, index=0.8,
           index_decay=0.003, detune=5)
    add_fm(buf, 0.0, 0.03, 2637.0, 0.25, pan=0.0, attack=0.0016, decay=0.0028, detune=5)
    add_fm(buf, 0.022, 0.03, 1318.5, 0.30, pan=0.0, attack=0.0018, decay=0.0055, ratio=1.5, index=0.5,
           index_decay=0.003, detune=5)
    return finish(buf, -19.0, fade_in=0.0015, fade_out=0.015)


def snd_startup(rng):
    """the app starts: a warm major-7th chord (D4, F#4, C#5) that blooms in a soft strum and fades into a short room"""
    buf = silence(2.10)
    voices = ((0.000, 'D4', -0.30, 1.00), (0.070, 'F#4', 0.25, 0.80), (0.140, 'C#5', 0.05, 0.62))
    for start, name, pan, amp in voices:
        f = note(name)
        # an electric-piano-like FM voice whose brightness swells (the bloom) and then mellows
        add_fm(buf, start, 2.10 - start, f, amp, pan=pan, attack=0.045, decay=0.62, ratio=1.0, index=1.05,
               index_decay=0.55, index_attack=0.16, detune=4, partials=((1.0, 1.0), (2.0, 0.18), (3.0, 0.05)))
        # a soft octave-up shimmer, slower
        add_fm(buf, start + 0.02, 2.0 - start, 2.0 * f, 0.16 * amp, pan=-pan, attack=0.20, decay=0.50, detune=6)
    # a warm sub tone under the root
    add_fm(buf, 0.0, 2.10, note('D3'), 0.30, pan=0.0, attack=0.08, decay=0.55, detune=2)
    buf = reverb(buf, wet=0.22)
    return finish(buf, -14.5, fade_in=0.002, fade_out=0.45)


def snd_notify(rng):
    """new files in the library (the home screen's note): a soft, warm two-note chime a fifth up - gentle attacks, a
    longer tail, quieter than the actions' sounds (it comes without a key press)"""
    buf = silence(0.560)
    add_fm(buf, 0.000, 0.30, note('A5'), 0.70, pan=-0.20, attack=0.006, decay=0.090, ratio=2.0, index=0.55,
           index_decay=0.05, detune=4, partials=((1.0, 1.0), (2.0, 0.10)))
    add_fm(buf, 0.095, 0.46, note('E6'), 0.62, pan=0.20, attack=0.006, decay=0.140, ratio=2.0, index=0.45,
           index_decay=0.06, detune=4, partials=((1.0, 1.0), (2.0, 0.08)))
    # a faint octave shimmer on the second note
    add_fm(buf, 0.105, 0.44, note('E7'), 0.08, pan=0.0, attack=0.020, decay=0.120, detune=6)
    buf = reverb(buf, wet=0.12, room=0.70)
    return finish(buf, -19.0, fade_in=0.002, fade_out=0.08)


SOUNDS = (
    ('MP_SND_MOVE', 'move', snd_move, 0.060),
    ('MP_SND_SELECT', 'select', snd_select, 0.200),
    ('MP_SND_BACK', 'back', snd_back, 0.200),
    ('MP_SND_ERROR', 'error', snd_error, 0.300),
    ('MP_SND_PLAY', 'play', snd_play, 0.400),
    ('MP_SND_TOGGLE', 'toggle', snd_toggle, 0.080),
    ('MP_SND_STARTUP', 'startup', snd_startup, 2.500),
    ('MP_SND_NOTIFY', 'notify', snd_notify, 0.700),
)


def header_sounds():
    """the MP_SND_* ids of mp_assets.h's enum, in order (before MP_SND_COUNT)"""
    import os
    import re
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'core', 'mp_assets.h')
    with open(path, encoding='utf-8') as f:
        text = f.read()
    m = re.search(r'enum\s*\{([^}]*?)MP_SND_COUNT', text)
    if not m:
        raise SystemExit('mp_assets.h: no MP_SND_* enum')
    body = re.sub(r'/\*.*?\*/', '', m.group(1), flags=re.S)
    return re.findall(r'(MP_SND_[A-Z_]+)', body)


def main():
    if len(sys.argv) != 3:
        raise SystemExit('usage: mksounds.py <out.c> <wav_dir>')
    out_c, wav_dir = sys.argv[1], sys.argv[2]
    ids = header_sounds()
    known = [e for e, _, _, _ in SOUNDS]
    for e in ids:
        if e not in known:
            raise SystemExit('mp_assets.h names %s, which mksounds.py does not make' % e)
    made = []
    for k, (enum, name, fn, limit) in enumerate(SOUNDS):
        rng = random.Random(0x7EE5 + k)
        pcm = fn(rng)
        frames = len(pcm) // 2
        if frames >= limit * RATE:
            raise SystemExit('%s: %d frames, longer than %.0f ms' % (name, frames, limit * 1000))
        peak = max(abs(v) for v in pcm)
        if peak > 32767.0 * 10.0 ** (CEILING_DBFS / 20.0):
            raise SystemExit('%s: peak above %.1f dBFS' % (name, CEILING_DBFS))
        level = short_term_db([v / 32767.0 for v in pcm[0::2]], [v / 32767.0 for v in pcm[1::2]])
        made.append((enum, name, pcm, frames, peak, level))
        with wave.open('%s/%s.wav' % (wav_dir, name), 'wb') as w:
            w.setnchannels(2)
            w.setsampwidth(2)
            w.setframerate(RATE)
            w.writeframes(struct.pack('<%dh' % len(pcm), *pcm))
    in_c = [m for e in ids for m in made if m[0] == e]
    with open(out_c, 'w', newline='\n') as f:
        f.write('/* mp_sounds.c - generated by player/assets/tools/mksounds.py - do not edit; remake with\n'
                '   player/assets/tools/build_assets.sh.\n\n'
                '   The player\'s UI sounds (mp_assets.h): 48 kHz, stereo, 16-bit, interleaved; synthesized from sine and FM\n'
                '   partials (original work of this project). Lengths, peaks and the loudest 30 ms (mean power, both channels):\n')
        for enum, name, pcm, frames, peak, level in in_c:
            f.write('     %-8s %6d frames  %6.1f ms  peak %5.1f dBFS  loudest 30 ms %5.1f dBFS\n'
                    % (name, frames, frames * 1000.0 / RATE, 20.0 * math.log10(peak / 32767.0), level))
        f.write('*/\n' + ASSETS_INCLUDE + '\n')
        for enum, name, pcm, frames, peak, level in in_c:
            f.write('static const int16_t snd_%s[%d * 2] = {\n' % (name, frames))
            for i in range(0, len(pcm), 16):
                f.write('\t' + ''.join('%d,' % v for v in pcm[i:i + 16]) + '\n')
            f.write('};\n\n')
        f.write('const mp_sound_data mp_sounds[MP_SND_COUNT] = {\n')
        for enum, name, pcm, frames, peak, level in in_c:
            f.write('\t[%s] = { "%s", %d, snd_%s },\n' % (enum, name, frames, name))
        f.write('};\n')
    for enum, name, pcm, frames, peak, level in made:
        print('%-8s %6d frames %7.1f ms  peak %5.1f dBFS  loudest 30 ms %5.1f dBFS%s'
              % (name, frames, frames * 1000.0 / RATE, 20.0 * math.log10(peak / 32767.0), level,
                 '' if enum in ids else '  (WAV only: mp_assets.h does not name %s yet)' % enum))


if __name__ == '__main__':
    main()
