"""Synthesize the six on-court cues as deterministic, mono 48 kHz PCM."""
from math import cos, exp, log10, sin, sqrt, tau
from pathlib import Path
from random import Random
from struct import pack, unpack
import wave

OUT = Path(__file__).resolve().parents[2] / "Projects/Badminton/Badminton.steer/Assets/Sounds"
RATE = 48_000


class Cue:
    def __init__(self, seed, length_ms):
        self.rng = Random(seed)
        self.data = [0.] * round(RATE * length_ms / 1000)

    def envelope(self, start_ms, decay_ms, attack_ms):
        start = round(RATE * start_ms / 1000)
        for i in range(start, min(len(self.data), start + round(RATE * decay_ms * .008))):
            t = (i - start) / RATE
            yield i, t, (1 - exp(-1000*t/attack_ms)) * exp(-1000*t/decay_ms)

    def mode(self, at, freq, gain, decay, bend=0., attack=.18):
        # An initially stretched membrane settles to its resting frequency.
        phase = self.rng.uniform(-.55, .55)
        for i, t, e in self.envelope(at, decay, attack):
            cycles = freq * (t + .004*bend*(1 - exp(-t/.004)))
            self.data[i] += gain * e * sin(tau*cycles + phase)

    def noise(self, at, freq, q, gain, decay, attack=.25):
        # Band-pass filtered bursts model the cork, rubbing strings and skirt.
        w = tau*freq/RATE
        alpha = sin(w)/(2*q)
        a, b, c = 2*cos(w)/(1+alpha), (alpha-1)/(1+alpha), alpha/(1+alpha)
        x1 = x2 = y1 = y2 = 0.
        for i, _, e in self.envelope(at, decay, attack):
            x = self.rng.uniform(-1., 1.)
            y = a*y1 + b*y2 + c*(x-x2)
            x2, x1, y2, y1 = x1, x, y1, y
            self.data[i] += gain*e*y

    def room(self):
        # Short early reflections, progressively more diffuse and less bright.
        dry = []
        v = 0.
        for sample in self.data:
            v += .43*(sample-v)
            dry.append(v)
        for k in range(100):
            delay = round(RATE*(.009 + .0019*k + self.rng.uniform(-.0009, .0009)))
            level = self.rng.choice((-1, 1)) * .106 * exp(-k/32)
            for i in range(delay, len(dry)):
                self.data[i] += dry[i-delay]*level

    def save(self, name, peak_db):
        scale = 32767 * 10**(peak_db/20) / max(map(abs, self.data))
        samples = [round(x*scale*min(1., (len(self.data)-1-i)/480))
                   for i, x in enumerate(self.data)]
        path = OUT / (name + ".wav")
        with wave.open(str(path), "wb") as file:
            file.setparams((1, 2, RATE, 0, "NONE", ""))
            file.writeframes(pack(f"<{len(samples)}h", *samples))
        with wave.open(str(path), "rb") as file:
            n = file.getnframes()
            decoded = unpack(f"<{n}h", file.readframes(n))
            peak = max(map(abs, decoded))
            rms = sqrt(sum(x*x for x in decoded)/n)
            assert peak < 32767 and decoded[0] == decoded[-1] == 0
            print(f"{name:6} {n/file.getframerate():.3f} s   peak {20*log10(peak/32768):5.1f} dBFS"
                  f"   RMS {20*log10(rms/32768):5.1f} dBFS")


def strike(seed, force):
    sound = Cue(seed, 210 + round(64*force))
    t = 4 + 4*force
    sound.noise(0, 840, .82, .08 + .5*force, 12 + 19*force, 2)
    # Cork contact, followed by the flexing frame and two main string modes.
    sound.noise(t, 2450, 1.45, 1.18, 3.8)
    sound.noise(t+.4, 4800, 1.7, .39 + .31*force, 2.4)
    sound.noise(t+1.3, 1330, 2.05, 1.18, 7.3)
    sound.mode(t, 210 + 97*force, .28 + .45*force, 8.4, .41)
    sound.mode(t+.6, 488, .35, 6.2, .29)
    sound.mode(t+.3, 1068, .37, 20.4, .08 + .08*force)
    sound.mode(t+.8, 1346, .25, 15.2, .09 + .06*force)
    sound.mode(t+1, 2178, .11, 7, .13)
    sound.noise(t+3, 3280, .87, .10 + .24*force, 14 + 12*force, 2.2)
    sound.room()
    return sound


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    strike(67, .12).save("serve", -10)
    strike(13, .56).save("hit", -7)
    strike(89, 1).save("smash", -5)

    net = Cue(24, 245)
    net.noise(1, 705, 1.3, .98, 14, .55)
    net.mode(1, 138, .37, 16, .39)
    for t, level in ((2, .82), (10, .49), (24, .35), (41, .16), (70, .08)):
        net.noise(t, 2800, 1, level, 7, 1.1)
        net.noise(t+2, 1350, 1.4, level, 11, 2)
    net.room()
    net.save("net", -12)

    floor = Cue(94, 263)
    for t, level in ((1, 1), (87, .24), (141, .09)):
        floor.noise(t, 2010, 1.3, 1.3*level, 4.5)
        floor.noise(t, 510, 1.8, 3.*level, 8)
        floor.mode(t, 336, .39*level, 5.8, .20)
        floor.mode(t+.2, 720, .19*level, 4.1, .09)
        floor.noise(t+3, 3500, 1, .18*level, 10, 2)
    floor.room()
    floor.save("floor", -11)

    point = Cue(159, 377)
    for start, freq in ((0, 587.33), (91, 880.)):
        point.mode(start, freq, 1, 53, attack=3.4)
        point.mode(start, 2.01*freq, .15, 26, attack=2)
        point.mode(start, 3.18*freq, .06, 13, attack=1.6)
    point.save("point", -16)


if __name__ == "__main__":
    build()
