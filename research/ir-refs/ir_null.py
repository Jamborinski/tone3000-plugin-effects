#!/usr/bin/env python3
"""
ir_null.py -- batch 3c IR measurement tool.

Compares the per-octave-band spectral BALANCE of a rendered RackReVerb mode IR
(our 16-bit PCM, 48 kHz mono WAV from the RackReVerb.DumpModeIrs dumper) against
one or more of the user's reference IR "beds" (96 kHz 32-bit-float RIFF, parsed
manually because Python's `wave` module cannot read format tag 3).

Method (pure stdlib -- numpy is NOT assumed):
  * Read ours with `wave` (16-bit PCM). Read each bed by walking the RIFF
    chunks for `fmt ` + `data` and struct.unpack-ing the IEEE-float samples.
  * Resample ours 48 kHz -> 96 kHz with linear interpolation (exact 2x
    upsample; the imaging it adds lives above the 24 kHz Nyquist of the 48 kHz
    source and does not reach the 10 Hz..16 kHz bands we measure).
  * Pick a comparison window:
      - OURS: the settled reverb tail, default t = 1.5 s .. 2.0 s (0.5 s).
      - BED:  the first 0.5 s (after a 10 ms skip). The reference beds decay
        strongly (they are NOT flat room-tone, contrary to the batch brief --
        see the header note in residuals-3c.md), so the early window, which is
        above the noise floor and carries the bed's full tonal content, is the
        representative slice. Position therefore DOES matter; a "middle" window
        would land in the near-noise tail of the short beds.
  * Per-octave-band energy via Goertzel (5 log-spaced freqs per band, averaged),
    10 bands from 31.5 Hz to 16 kHz.
  * The beds are stereo with a very low L/R correlation (~0.03-0.09), so we do
    NOT sum L+R in the time domain (that would comb-filter). Instead we compute
    the band energies for L and R independently and average the two band spectra
    -- a spectral downmix that preserves the tonal balance without notches.

Output, per bed: a residual table
    band | our dB (rel to our max) | bed dB (rel to bed max) | diff dB
and a per-band NULL depth (how close the two level-normalised band shapes are):
    null dB = 20*log10( |amp_our - amp_bed| / amp_our )
  amp_* = sqrt(band energy rel to that signal's max band).
  null -> -inf dB where the two bands match exactly (deep cancellation);
  null = 0 dB where the bed has no energy in a band our signal does. Polarity is
  irrelevant to a magnitude null; the tool still reports a time-domain
  polarity-alignment sign (from a short-window cross-correlation of the
  down-mixed signals) for reference.

Usage:
    python3 ir_null.py OUR.wav BED1.wav [BED2.wav ...] [--window 0.5] [--our-start 1.5]
"""
import argparse
import math
import struct
import sys
import wave

SQRT2 = math.sqrt(2.0)
# 10 standard octave-band centre frequencies, 31.5 Hz .. 16 kHz ("~9 bands"
# per the brief; 10 is the conventional full-octave set reaching 16 kHz).
BANDS = [31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0]
K_FREQS = 5  # log-spaced Goertzel freqs averaged per band
TARGET_FS = 96000.0


def goertzel(x, freq, fs):
    """Generalised Goertzel |X(freq)|^2 over the whole signal `x` (O(n))."""
    w = 2.0 * math.pi * freq / fs
    c = 2.0 * math.cos(w)
    s1 = 0.0
    s2 = 0.0
    for a in x:
        s0 = a + c * s1 - s2
        s2 = s1
        s1 = s0
    return s1 * s1 + s2 * s2 - c * s1 * s2


def band_energies(x, fs):
    """Per-octave-band energy (Goertzel averaged over K_FREQS log-spaced bins)."""
    out = []
    for c in BANDS:
        lo = max(c / SQRT2, 5.0)
        hi = min(c * SQRT2, fs / 2.0 - 1.0)
        e = 0.0
        for j in range(K_FREQS):
            t = j / (K_FREQS - 1)
            f = lo * (hi / lo) ** t
            e += goertzel(x, f, fs)
        out.append(e / K_FREQS)
    return out


def resample_linear(x, fs_from, fs_to):
    """Linear-interpolation resample (documented as approximate; 2x upsample)."""
    if fs_from == fs_to:
        return list(x)
    ratio = fs_to / fs_from
    n_out = int(round(len(x) * ratio))
    out = [0.0] * n_out
    for i in range(n_out):
        p = i / ratio
        i0 = int(p)
        i1 = i0 + 1 if i0 + 1 < len(x) else i0
        fr = p - i0
        out[i] = x[i0] * (1.0 - fr) + x[i1] * fr
    return out


def read_our_wav(path):
    """Read our 16-bit PCM (or 32-bit float) mono WAV via the stdlib `wave`."""
    with wave.open(path, "rb") as w:
        nch = w.getnchannels()
        sr = w.getframerate()
        sw = w.getsampwidth()
        n = w.getnframes()
        raw = w.readframes(n)
    if nch != 1:
        raise ValueError(f"{path}: expected mono, got {nch} channels")
    if sw == 2:
        vals = struct.unpack(f"<{n}h", raw)
        x = [v / 32768.0 for v in vals]
    elif sw == 4:
        x = list(struct.unpack(f"<{n}f", raw))
    else:
        raise ValueError(f"{path}: unsupported sampwidth {sw}")
    return x, sr


def _pcm_to_float(data, bits):
    """Interleave a little-endian signed PCM blob into float32 in [-1, 1]."""
    n = len(data) // (bits // 8)
    out = [0.0] * n
    scale = float(1 << (bits - 1))
    for i in range(n):
        b = data[i * (bits // 8):(i + 1) * (bits // 8)]
        v = 0
        for j, byte in enumerate(b):
            v |= byte << (8 * j)
        # two's-complement sign extension
        if v & (1 << (bits - 1)):
            v -= 1 << bits
        out[i] = v / scale
    return out


def read_bed_riff(path):
    """Read a 96 kHz reference bed RIFF (32-bit float fmt 3, or 16/24/32-bit
    signed PCM fmt 1) manually; return (L, R, sr)."""
    with open(path, "rb") as f:
        d = f.read()
    if d[:4] != b"RIFF":
        raise ValueError(f"{path}: not a RIFF file")
    pos = 12
    nch = sr = fmt = bits = None
    data = None
    while pos + 8 <= len(d):
        cid = d[pos:pos + 4]
        size = struct.unpack("<I", d[pos + 4:pos + 8])[0]
        body = d[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            fmt, nch, sr, _br, _ba, bits = struct.unpack("<HHIIHH", body[:16])
            if fmt == 3 and bits != 32:
                raise ValueError(f"{path}: expected 32-bit float, got {bits}-bit")
            if fmt == 1 and bits not in (16, 24, 32):
                raise ValueError(f"{path}: expected 16/24/32-bit PCM, got {bits}-bit")
            if fmt not in (1, 3):
                raise ValueError(f"{path}: expected float32/PCM (fmt 1/3), got fmt {fmt}")
        elif cid == b"data":
            data = body
        pos += 8 + size + (size & 1)
    if data is None:
        raise ValueError(f"{path}: no data chunk")
    if nch is None or sr is None:
        raise ValueError(f"{path}: no fmt chunk")
    if fmt == 3:
        total = len(data) // 4
        vals = struct.unpack(f"<{total}f", data[: total * 4])
    else:  # fmt 1 PCM
        vals = _pcm_to_float(data, bits)
    frames = len(vals) // nch
    L = [vals[i * nch] for i in range(frames)]
    R = [vals[i * nch + 1] for i in range(frames)] if nch > 1 else list(L)
    return L, R, sr


def db_rel(energies):
    mx = max(energies)
    return [10.0 * math.log10(e / mx) if e > 0 else -99.0 for e in energies]


def null_db(our_e, bed_e):
    """Per-band null depth from level-normalised band amplitudes (polarity-free)."""
    mo = max(our_e)
    mb = max(bed_e)
    out = []
    for eo, eb in zip(our_e, bed_e, strict=True):
        ao = math.sqrt(eo / mo) if eo > 0 else 0.0
        ab = math.sqrt(eb / mb) if eb > 0 else 0.0
        if ao <= 0.0:
            out.append(0.0)
            continue
        ratio = abs(ao - ab) / ao
        v = 20.0 * math.log10(ratio) if ratio > 0 else -99.0
        out.append(max(-99.0, min(99.0, v)))
    return out


def polarity_sign(a, b):
    """+1 / -1 from a short-window cross-correlation of two mono signals."""
    n = min(len(a), len(b), int(TARGET_FS // 10))  # ~100 ms
    s = 0.0
    for i in range(n):
        s += a[i] * b[i]
    return 1 if s >= 0 else -1


def window(x, start_s, length_s, fs):
    s0 = int(start_s * fs)
    s1 = min(len(x), s0 + int(length_s * fs))
    return x[s0:s1]


def compare(our, bed_L, bed_R, our_start, win_s, bed_fs):
    # our is already at 96 kHz; the bed runs at its own rate (96 kHz for the
    # 224XL packs, 48 kHz for the 0.1 Rich Plate pack) -- the per-band
    # shapes are level-normalised, so the two rates only enter through each
    # signal's own window slicing + Goertzel fs.
    our_win = window(our, our_start, win_s, TARGET_FS)
    bed_L_win = window(bed_L, 0.01, win_s, bed_fs)
    bed_R_win = window(bed_R, 0.01, win_s, bed_fs)
    # Each window is already bounded to its own signal length by window()
    # (s1 = min(len(x), s0 + length)), so a short bed cannot be over-read.
    # Do NOT cross-truncate to the bed's sample count: for a 48 kHz bed the
    # 0.5 s bed window is 24000 samples, which would cut our 96 kHz 0.5 s
    # window (48000) down to 0.25 s -- a rate-mismatch artifact that biases
    # the treble low. Keep the min only for the display header.
    n = min(len(our_win), len(bed_L_win), len(bed_R_win))

    our_e = band_energies(our_win, TARGET_FS)
    bedL_e = band_energies(bed_L_win, bed_fs)
    bedR_e = band_energies(bed_R_win, bed_fs)
    bed_e = [(le + r) * 0.5 for le, r in zip(bedL_e, bedR_e, strict=True)]  # spectral downmix

    our_db = db_rel(our_e)
    bed_db = db_rel(bed_e)
    nul = null_db(our_e, bed_e)

    # informational polarity of the bed vs ours (down-mixed time domain)
    dm = [(a + b) * 0.5 for a, b in zip(bed_L_win, bed_R_win, strict=True)]
    pol = polarity_sign(our_win, dm)

    return our_db, bed_db, nul, pol, n


def print_table(title, our_db, bed_db, nul, pol, n_win):
    print(f"\n### {title}")
    print(f"(bed polarity vs ours: {'+' if pol > 0 else '-'}; comparison window {n_win} samples @ 96 kHz)")
    print("| band    | our dB | bed dB | diff dB | null dB |")
    print("|---------|-------:|-------:|--------:|--------:|")
    for i, c in enumerate(BANDS):
        diff = our_db[i] - bed_db[i]
        print(f"| {c:>7.1f} | {our_db[i]:>6.1f} | {bed_db[i]:>6.1f} | {diff:>+7.1f} | {nul[i]:>7.1f} |")


def main(argv):
    ap = argparse.ArgumentParser(description="RackReVerb mode IR vs reference-bed residual")
    ap.add_argument("our", help="our rendered mode IR (16-bit PCM mono WAV, 48 kHz)")
    ap.add_argument("beds", nargs="+", help="one or more reference bed WAVs (96 kHz float32 RIFF)")
    ap.add_argument("--window", type=float, default=0.5, help="comparison window seconds (default 0.5)")
    ap.add_argument("--our-start", type=float, default=1.5, help="our tail window start seconds (default 1.5)")
    args = ap.parse_args(argv)

    our, sr = read_our_wav(args.our)
    our96 = resample_linear(our, sr, TARGET_FS)
    print(f"# ir_null: OUR={args.our} ({sr:.0f} Hz -> {TARGET_FS:.0f} Hz, {len(our96)} samples)")

    for bed_path in args.beds:
        try:
            L, R, bsr = read_bed_riff(bed_path)
        except Exception as e:  # keep going over a bad bed
            print(f"\n### {bed_path}\nERROR: {e}", file=sys.stderr)
            continue
        if bsr != TARGET_FS:
            print(f"WARNING: {bed_path} is {bsr:.0f} Hz, expected 96000", file=sys.stderr)
        our_db, bed_db, nul, pol, n_win = compare(our96, L, R, args.our_start, args.window, bsr)
        print_table(f"{bed_path}  (bed {len(L) / bsr:.3f} s)", our_db, bed_db, nul, pol, n_win)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
