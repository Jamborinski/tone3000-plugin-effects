#!/usr/bin/env python3
"""demo_modal_vs_140.py -- A/B the Modal Plate vs 140 Plate contrast push.

Renders a 3 s plucked/broadband burst through the REAL rendered IRs of Modal
Plate (mode 7) and 140 Plate (mode 11) and writes two 48 kHz mono 16-bit WAVs
to research/ir-refs/demo-modal-vs-140/. Both are the same pure Dattorro
figure-eight tank family (numCombs=0); the contrast push (2026-12-02) makes
Modal Plate the SHORT / BRIGHT / DEAD-TAIL pole (tankLoopGain 0.075, T60
~1.5 s) and 140 Plate the LUSH pole (tankLoopGain 0.30, darker top, T60 ~3.2 s
with the living loop ripple), so the A/B isolates the short/dead vs long/lush
character.

Method (numpy FFT convolution, seeded burst):
  * Read each mode's rendered wet IR (16-bit PCM, 48 kHz mono, from
    RackReVerb.DumpModeIrs -- seeded dither, byte-deterministic).
  * Build a 3 s burst: two broadband plucks (20 ms white noise with a 5 ms
    exponential decay) at t=0 and t=1.5 s, the rest silence (the reverb tail).
  * convolve(burst, IR) -- the linear wet reverb response to the burst.
  * Peak-normalise BOTH outputs to -3 dBFS so the A/B is a tonal/character
    comparison, not a level fight (the modes' kModeGain differ by design).

Usage:
    python3 demo_modal_vs_140.py   (from research/ir-refs/)
"""
import os
import struct
import wave

import numpy as np

SR = 48000
DUR = 3.0


def read_wav16(path):
    with wave.open(path, "rb") as w:
        sr = w.getframerate()
        n = w.getnframes()
        raw = w.readframes(n)
    vals = struct.unpack(f"<{n}h", raw)
    return np.array(vals, dtype=np.float64) / 32768.0, sr


def write_wav16(path, sig, sr):
    sig = np.clip(sig, -1.0, 1.0)
    out = (sig * 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(out.tobytes())


def make_burst():
    rng = np.random.default_rng(42)
    n = int(SR * DUR)
    burst = np.zeros(n)
    pl = int(0.020 * SR)  # 20 ms pluck
    noise = rng.standard_normal(pl)
    env = np.exp(-np.arange(pl) / (0.005 * SR))  # 5 ms decay
    burst[:pl] = noise * env
    p2 = int(1.5 * SR)
    burst[p2:p2 + pl] = 0.8 * noise * env
    return burst


def conv_fft(sig, ir):
    n = len(sig) + len(ir) - 1
    f = np.fft.rfft(sig, n) * np.fft.rfft(ir, n)
    return np.fft.irfft(f, n)[: len(sig)]


def peak_norm(sig, dbfs=-3.0):
    p = float(np.max(np.abs(sig)))
    if p <= 0:
        return sig
    target = 10.0 ** (dbfs / 20.0)
    return sig / p * target


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out_dir = os.path.join(here, "demo-modal-vs-140")
    os.makedirs(out_dir, exist_ok=True)

    modal, _ = read_wav16(os.path.join(here, "rendered", "Modal Plate.wav"))
    p140, _ = read_wav16(os.path.join(here, "rendered", "140 Plate.wav"))
    burst = make_burst()

    om = peak_norm(conv_fft(burst, modal))
    o140 = peak_norm(conv_fft(burst, p140))

    pm = os.path.join(out_dir, "modal_plate_mode7.wav")
    p14 = os.path.join(out_dir, "plate_140_mode11.wav")
    write_wav16(pm, om, SR)
    write_wav16(p14, o140, SR)
    print(f"wrote {pm}")
    print(f"wrote {p14}")
    # Informational: per-band spectral tilt + tail length of each.
    for name, sig in (("modal(7)", om), ("140(11)", o140)):
        sp = np.abs(np.fft.rfft(sig[: int(0.5 * SR)] * np.hanning(int(0.5 * SR))))
        freqs = np.fft.rfftfreq(int(0.5 * SR), 1.0 / SR)
        band = (freqs >= 1000) & (freqs <= 8000)
        c = (freqs[band] * sp[band]).sum() / max(1e-12, sp[band].sum())
        print(f"  {name}: 1-8 kHz centroid {c:.0f} Hz, peak "
              f"{float(np.max(np.abs(sig))):.4f}")


if __name__ == "__main__":
    main()
