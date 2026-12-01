# RackReVerb IR residuals — batch 3c

First measurement pass of the IR harness. Compares the per-octave-band spectral
BALANCE of each mode's rendered impulse response against the user's reference IR
beds. **Measurement only — no mode-table tuning applied in this batch.**

## Reference-asset discrepancy (IMPORTANT)

The batch brief described the reference beds as **mono, 4.6–13.2 s, FLAT
room-tone (RMS within ~0.2–1.7 dB of peak, no decaying tail)**. The files on disk
do **not** match that:

| property     | brief said        | actual (all 31 files)                          |
|--------------|-------------------|------------------------------------------------|
| channels     | mono              | **stereo** (`nch = 2`)                         |
| sample rate  | 96 kHz            | 96 kHz ✓                                       |
| format       | IEEE float (tag 3)| 32-bit float (tag 3) ✓                         |
| duration     | 4.6–13.2 s        | **1.1–3.3 s** (shortest 1.147 s, longest 3.291 s) |
| envelope     | flat, no decay    | **decays strongly** (e.g. *Small Dark 11*: −28 → −82 dB over 1.1 s; *Medium 17*: −25 / −49 / −63 dB per 0.5 s) |
| L/R          | —                 | low cross-correlation (~0.03–0.09)             |

Consequences for methodology (adapted, documented here):

- **Window:** a 2.5 s "middle" window (the brief's choice) does not fit the
  shortest bed (1.147 s) and, because the beds **decay**, the middle of a short
  bed is near the noise floor. We use a **0.5 s window**: OURS from the settled
  tail `t = 1.5 s .. 2.0 s`; BED from the **first 0.5 s** (after a 10 ms skip),
  which is above the noise floor and carries the bed's full tonal content.
- **Stereo:** we do **not** sum L+R in the time domain (that would comb-filter
  given the low L/R correlation). Instead we compute the band energies for L and
  R independently and **average the two band spectra** (spectral downmix).
- **Null:** a per-band magnitude null on level-normalised band amplitudes
  (polarity-invariant). `null dB = 20·log10(|amp_our − amp_bed| / amp_our)`.
  Negative = matched/cancelled; → 0 dB = one band weak; **positive = the bed is
  louder than ours in that band**.

Our IRs are the 6 mode renders from `RackReVerb.DumpModeIrs` (4 s @ 48 kHz,
mono, 16-bit PCM) in `research/ir-refs/rendered/`, resampled 48→96 kHz
(linear) by `ir_null.py`.

Tool: `research/ir-refs/ir_null.py`. Bands: 31.5 / 63 / 125 / 250 / 500 / 1k /
2k / 4k / 8k / 16 kHz (10 full octaves). "our dB" / "bed dB" are each relative to
that signal's own max band; `diff = our − bed` (positive = we are brighter).

---

## Chamber (mode 2) vs Chamber beds

Our Chamber tail peak band = **500 Hz** (0.0 dB); 4 kHz is a second peak (−0.0 dB);
16 kHz rolls off to −11.7 dB.

### vs Small Dark Chamber 18 (bed 1.819 s, polarity +)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -1.4 |   -1.5 |    +0.2 |   -34.3 |
|    63.0 |   -2.5 |   -1.7 |    -0.8 |   -20.8 |
|   125.0 |   -4.5 |    0.0 |    -4.5 |    -3.4 |
|   250.0 |   -1.7 |   -1.0 |    -0.8 |   -20.7 |
|   500.0 |    0.0 |   -1.4 |    +1.4 |   -16.5 |
|  1000.0 |   -3.2 |   -2.8 |    -0.4 |   -26.7 |
|  2000.0 |   -1.2 |   -3.0 |    +1.9 |   -14.3 |
|  4000.0 |   -0.0 |   -4.3 |    +4.2 |    -8.3 |
|  8000.0 |   -4.1 |   -6.9 |    +2.8 |   -11.1 |
| 16000.0 |  -11.7 |  -15.2 |    +3.5 |    -9.6 |

### vs Medium Chamber 17 (bed 1.702 s, polarity −)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -1.4 |   -2.5 |    +1.1 |   -18.5 |
|    63.0 |   -2.5 |    0.0 |    -2.5 |    -9.5 |
|   125.0 |   -4.5 |   -2.3 |    -2.2 |   -10.8 |
|   250.0 |   -1.7 |   -3.5 |    +1.8 |   -14.6 |
|   500.0 |    0.0 |   -2.5 |    +2.5 |   -12.0 |
|  1000.0 |   -3.2 |   -2.3 |    -0.9 |   -19.0 |
|  2000.0 |   -1.2 |   -2.7 |    +1.5 |   -16.1 |
|  4000.0 |   -0.0 |   -4.5 |    +4.5 |    -7.9 |
|  8000.0 |   -4.1 |   -6.6 |    +2.5 |   -12.1 |
| 16000.0 |  -11.7 |  -16.5 |    +4.8 |    -7.4 |

### vs Large Chamber 20 (bed 2.043 s, polarity −)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -1.4 |   -4.7 |    +3.3 |    -9.9 |
|    63.0 |   -2.5 |   -1.6 |    -0.9 |   -18.9 |
|   125.0 |   -4.5 |   -2.7 |    -1.7 |   -13.1 |
|   250.0 |   -1.7 |   -2.5 |    +0.8 |   -21.2 |
|   500.0 |    0.0 |   -2.3 |    +2.3 |   -12.8 |
|  1000.0 |   -3.2 |    0.0 |    -3.2 |    -7.1 |
|  2000.0 |   -1.2 |   -0.4 |    -0.8 |   -20.5 |
|  4000.0 |   -0.0 |   -2.0 |    +1.9 |   -14.0 |
|  8000.0 |   -4.1 |   -5.9 |    +1.8 |   -14.6 |
| 16000.0 |  -11.7 |  -15.8 |    +4.2 |    -8.3 |

### vs Old Chamber 33 (bed 3.291 s, polarity −)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -1.4 |   -6.7 |    +5.4 |    -6.7 |
|    63.0 |   -2.5 |   -2.9 |    +0.4 |   -27.0 |
|   125.0 |   -4.5 |   -4.5 |    -0.0 |   -71.2 |
|   250.0 |   -1.7 |   -2.4 |    +0.7 |   -22.4 |
|   500.0 |    0.0 |    0.0 |    +0.0 |   -99.0 |
|  1000.0 |   -3.2 |   -4.0 |    +0.9 |   -20.4 |
|  2000.0 |   -1.2 |   -5.4 |    +4.2 |    -8.3 |
|  4000.0 |   -0.0 |   -8.5 |    +8.5 |    -4.1 |
|  8000.0 |   -4.1 |  -17.4 |   +13.3 |    -2.1 |
| 16000.0 |  -11.7 |  -30.5 |   +18.8 |    -1.1 |

**What this suggests.** Our Chamber tail is brighter than **all four** Chamber beds
above ~4 kHz, in the same direction every time: +4 to +9 dB at 4 kHz, +2 to +13 dB
at 8 kHz, +4 to +19 dB at 16 kHz — and the gap grows as the bed gets darker. The
beds are darker up top; our 16 kHz rolloff (−11.7 dB) is far shallower than the
darker beds (Old 33 −30.5 dB, Large 20 −15.8 dB). Signature: **our Chamber needs
more high-frequency damping (a darker treble tail)**.

---

## Ambient (mode 4) vs Ambience beds

Our Ambient tail peak band = **4000 Hz** (0.0 dB); 16 kHz rolls off hard to −23.4 dB.

### vs Small Dark 11 (bed 1.147 s, polarity +)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -2.6 |   -4.5 |    +1.9 |   -14.2 |
|    63.0 |   -1.8 |   -0.2 |    -1.6 |   -13.6 |
|   125.0 |   -2.5 |   -2.6 |    +0.1 |   -37.9 |
|   250.0 |   -2.0 |   -1.1 |    -0.9 |   -18.8 |
|   500.0 |   -2.0 |    0.0 |    -2.0 |   -11.7 |
|  1000.0 |   -1.3 |   -3.2 |    +2.0 |   -13.8 |
|  2000.0 |   -2.6 |   -4.3 |    +1.7 |   -14.9 |
|  4000.0 |    0.0 |   -5.3 |    +5.3 |    -6.8 |
|  8000.0 |   -3.8 |   -9.7 |    +5.9 |    -6.1 |
| 16000.0 |  -23.4 |  -18.7 |    -4.7 |    -2.9 |

### vs Med Ambience 13 (bed 1.286 s, polarity +)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -2.6 |   -4.7 |    +2.1 |   -13.4 |
|    63.0 |   -1.8 |   -1.1 |    -0.7 |   -20.9 |
|   125.0 |   -2.5 |   -1.0 |    -1.5 |   -14.5 |
|   250.0 |   -2.0 |   -1.2 |    -0.8 |   -20.0 |
|   500.0 |   -2.0 |   -1.3 |    -0.7 |   -21.3 |
|  1000.0 |   -1.3 |    0.0 |    -1.3 |   -16.2 |
|  2000.0 |   -2.6 |   -0.2 |    -2.3 |   -10.2 |
|  4000.0 |    0.0 |   -0.7 |    +0.7 |   -22.1 |
|  8000.0 |   -3.8 |   -1.1 |    -2.7 |    -8.9 |
| 16000.0 |  -23.4 |   -9.8 |   -13.6 |   +11.5 |

### vs Deep Ambience 15 (bed 1.553 s, polarity +)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -2.6 |   -6.0 |    +3.4 |    -9.7 |
|    63.0 |   -1.8 |   -2.6 |    +0.7 |   -21.9 |
|   125.0 |   -2.5 |    0.0 |    -2.5 |    -9.6 |
|   250.0 |   -2.0 |   -0.1 |    -2.0 |   -11.9 |
|   500.0 |   -2.0 |   -1.6 |    -0.4 |   -26.7 |
|  1000.0 |   -1.3 |   -5.7 |    +4.5 |    -7.9 |
|  2000.0 |   -2.6 |   -3.1 |    +0.5 |   -25.7 |
|  4000.0 |    0.0 |   -3.5 |    +3.5 |    -9.5 |
|  8000.0 |   -3.8 |   -4.2 |    +0.4 |   -27.3 |
| 16000.0 |  -23.4 |  -11.5 |   -11.9 |    +9.4 |

### vs Large Dark 18 (bed 1.787 s, polarity +)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -2.6 |   -4.0 |    +1.4 |   -16.8 |
|    63.0 |   -1.8 |    0.0 |    -1.8 |   -12.6 |
|   125.0 |   -2.5 |   -0.1 |    -2.3 |   -10.2 |
|   250.0 |   -2.0 |   -1.5 |    -0.5 |   -24.1 |
|   500.0 |   -2.0 |   -1.6 |    -0.4 |   -27.1 |
|  1000.0 |   -1.3 |   -2.7 |    +1.4 |   -16.4 |
|  2000.0 |   -2.6 |   -4.3 |    +1.7 |   -15.0 |
|  4000.0 |    0.0 |   -3.5 |    +3.5 |    -9.5 |
|  8000.0 |   -3.8 |   -5.1 |    +1.3 |   -16.9 |
| 16000.0 |  -23.4 |  -14.9 |    -8.4 |    +4.3 |

**What this suggests.** Mixed, not one-directional. Our Ambient tail is a touch
**hot in the 4–8 kHz shelf** (+5 to +6 dB vs Small Dark 11) and, more
consistently, **too dark at 16 kHz**: ours is −23.4 dB while every Ambience bed
keeps −9.8 to −18.7 dB (i.e. we are 5–14 dB short of the beds' top end — the
positive 16 kHz "null dB" confirms the beds are louder there). The beds retain
more air/16 kHz content than our mode. Signature: **our Ambient rolls off too
fast at the very top; a little more 16 kHz would close the gap** (and the 4–8 kHz
shelf is a minor secondary).

---

## Cathedral (mode 3) — PROXY vs Chamber beds

**Cathedral has no dedicated reference pack.** Per the brief, it is compared
against the two darkest/largest Chamber beds (*Large Dark Chamber 24*, *Old
Chamber 33*) as a proxy — **treat these as directional, not target matches.**

Our Cathedral tail peak band = **63 Hz** (0.0 dB, bass-heavy); 250–500 Hz dip
(−5.9 dB); 16 kHz −13.1 dB.

### vs Large Dark Chamber 24 (proxy, bed 2.438 s, polarity +)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -4.1 |   -3.9 |    -0.2 |   -33.7 |
|    63.0 |    0.0 |   -0.0 |    +0.0 |   -63.0 |
|   125.0 |   -1.0 |   -1.5 |    +0.4 |   -26.4 |
|   250.0 |   -5.9 |   -2.3 |    -3.6 |    -5.8 |
|   500.0 |   -5.9 |    0.0 |    -5.9 |    -0.3 |
|  1000.0 |   -3.6 |   -2.7 |    -0.9 |   -19.0 |
|  2000.0 |   -1.9 |   -2.8 |    +0.9 |   -20.2 |
|  4000.0 |   -2.9 |   -4.3 |    +1.4 |   -16.3 |
|  8000.0 |   -3.4 |   -4.2 |    +0.8 |   -20.8 |
| 16000.0 |  -13.1 |  -14.0 |    +0.9 |   -20.3 |

### vs Old Chamber 33 (proxy, bed 3.291 s, polarity −)

| band    | our dB | bed dB | diff dB | null dB |
|---------|-------:|-------:|--------:|--------:|
|    31.5 |   -4.1 |   -6.7 |    +2.6 |   -11.7 |
|    63.0 |    0.0 |   -2.9 |    +2.9 |   -10.9 |
|   125.0 |   -1.0 |   -4.5 |    +3.4 |    -9.7 |
|   250.0 |   -5.9 |   -2.4 |    -3.5 |    -6.2 |
|   500.0 |   -5.9 |    0.0 |    -5.9 |    -0.3 |
|  1000.0 |   -3.6 |   -4.0 |    +0.5 |   -25.5 |
|  2000.0 |   -1.9 |   -5.4 |    +3.5 |    -9.5 |
|  4000.0 |   -2.9 |   -8.5 |    +5.6 |    -6.4 |
|  8000.0 |   -3.4 |  -17.4 |   +14.1 |    -1.9 |
| 16000.0 |  -13.1 |  -30.5 |   +17.3 |    -1.3 |

**What this suggests (proxy only).** Our Cathedral tail is bass-heavy (63 Hz peak)
with a **250–500 Hz dip (−5.9 dB)**; the proxy beds peak in the 500–1000 Hz range,
so we read **~4–6 dB too dark in the low-mid** (250–500). Against the very dark
Old 33 we are also **+14 to +17 dB too bright above 4 kHz** (same bright-treble
signature as Chamber). Net: low-mid a touch dark + treble a touch bright, but this
is a proxy comparison so the magnitudes are not a real target distance.

---

## Bottom line — which mode is furthest from its targets

- **Chamber** shows the most **consistent and largest** residual: brighter than all
  four beds above ~4 kHz, in the *same direction* every time, growing to **+18.8 dB
  at 16 kHz** vs the darkest bed (Old 33). This is the clearest, most actionable
  signature: **insufficient treble rolloff (a too-bright upper-mid/treble tail).**
- **Ambient** is mixed: hot 4–8 kHz shelf (+5–6 dB) **and** too dark at 16 kHz
  (−5 to −14 dB). Two opposing residuals; the 16 kHz deficit is the more consistent
  one.
- **Cathedral** (proxy) is mixed (low-mid dark + treble bright) and is not a real
  target match.

**Furthest from target: Chamber — too bright above ~4 kHz.** (No tuning applied;
this is the measurement that a later tuning batch would act on.)
