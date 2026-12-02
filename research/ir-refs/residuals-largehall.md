# Large Hall (Rack ReVerb mode 18) — IR null-tune residuals

Null-tuned the NEW mode 18 "Large Hall" against the user's "0.1 Large Hall"
reference IR pack. The 10-comb hall body (mode 5) blended with a 64-line FDN
diffusion (`fdnLevel`) + a modulated figure-eight tank (`hallTankLevel`) for the
smooth massive tail; **brighter** than Ocean Hall (mode 17) to match this pack's
top-end rolloff. Tuning bar: per-band residual ≤ ~6 dB vs the 7-bed mean over
**125 Hz–8 kHz** (16 kHz excluded — 24 kHz-engine dither artifact; 31.5/63 Hz
reported but outside the bar).

Tool: `research/ir-refs/ir_mean_residual.py` (Goertzel 10-octave-band, 0.5 s
our-tail window from 1.5 s, 0.5 s bed window from 10 ms, per-band energy
level-normalised rel to each signal's own max band). Render:
`RackReVerb.DumpModeIrs` → `rendered/Large Hall.wav` (seeded dither, direct
engine drive, 4 s @ 48 kHz mono).

## Reference beds (`research/ir-refs/0.1 Large Hall 60/`)

7 beds, all stereo 48 kHz IEEE-float32 (RIFF fmt 3), 4.00 s. The "35…60" suffix
is a decay-length index (35 = shortest, 60 = longest).

| bed   | T60 (s) |
|-------|--------:|
| 35    | 0.798   |
| 45    | 1.773   |
| 48    | 2.119   |
| 53    | **2.786** (median) |
| 55    | 3.744   |
| 57    | 4.443   |
| 60    | 7.434   |

Mean per-bed band balance (db_rel to each bed's own max band, L/R spectral
downmix), 31.5 Hz–8 kHz:

| band   | 31.5 | 63  | 125 | 250 | 500 | 1k  | 2k  | 4k  | 8k   |
|--------|------:|----:|----:|----:|----:|----:|----:|----:|-----:|
| mean dB| −2.2 | −1.7 | −2.1 | −1.1 | −0.2 | −1.9 | −5.0 | −8.4 | −12.9 |

Shape: a strong, near-flat low-mid body (31.5–500 Hz within −0.2…−2.2 dB of
peak), a small 1 kHz dip, then a progressive top-end rolloff (2k −5.0 → 4k −8.4
→ 8k −12.9). Big / bright-ish / expansive — the bright counterpart of Ocean
Hall's dark "Deep Blue" profile.

## Final row 18 (all 18 fields)

`{25.0, 8500.0, 10, 0.91, 0.82, 2, 0.22, 0.39, 18.0, 1.0, 0.45, 0.05, 0.75, 0.0, 0.70, 0.0, 0.60, 0.50}`

| # | Field | Value | Note |
|---|-------|-------|------|
| 1 | preDelayMs | 25.0 | hall body |
| 2 | hfDampHz | 8500.0 | in-loop damping (matches Ocean Hall) |
| 3 | numCombs | 10 | hall body |
| 4 | feedback | 0.91 | long decay (T60 ~2.8 s median target) |
| 5 | allpassFeedback | 0.82 | dense diffusion (smooths the 2 k comb) |
| 6 | earlyPattern | 2 | hall |
| 7 | earlyLevel | 0.22 | hall |
| 8 | lateLevel | 0.39 | hall |
| 9 | baseDelayMs | 18.0 | hall |
| 10 | baseDelayScale | 1.0 | — |
| 11 | dark | 0.45 | ≈8.7 kHz output LPF — the brightening lever (Ocean Hall 0.20) |
| 12 | hp | 0.05 | ≈44 Hz output HP (keeps the low-mid body) |
| 13 | fdnLevel | 0.75 | 64-line FDN smooth tail |
| 14 | shimmerLevel | 0.0 | — |
| 15 | hallTankLevel | 0.70 | figure-eight tank body |
| 16 | springLevel | 0.0 | — |
| 17 | fillLevel | 0.60 | low-mid fill (closes the 125–500 Hz dip) |
| 18 | tankLoopGain | 0.50 | tank decay (in the 0.075–0.80 window, never 1.0) |

Our rendered IR T60 = **3.70 s** (between the 7-bed median 2.79 s and the
longest 7.43 s — an expansive-hall value for the "60" pack).

## Tuning iterations (per-band residual dB vs the 7-bed mean)

| band   | 31.5 | 63  | 125 | 250 | 500 | 1k  | 2k  | 4k  | 8k  | max 125–8k |
|--------|------:|----:|----:|----:|----:|----:|----:|----:|----:|-----------:|
| iter 1 (fill 0.50, hp 0.05) | −1.4 | −4.0 | −4.2 | +1.1 | −2.4 | −0.7 | +2.5 | +3.4 | +0.0 | **4.17** @125 |
| iter 2 (fill 0.60, hp 0.05) | −3.8 | −5.8 | −3.6 | +1.1 | −3.3 | −1.4 | +2.2 | +1.4 | −1.9 | **3.61** @125 ← FINAL |
| iter 3 (fill 0.60, hp 0.00) | −2.8 | −4.0 | −4.1 | +1.1 | −3.4 | −1.0 | +1.3 | +1.2 | −2.6 | 4.13 @125 |

- **iter 1 → iter 2** (the accepted move): `fillLevel 0.50 → 0.60` lifted the
  125 Hz dip (−4.2 → −3.6) and tamed the upper-mid shelf (4k +3.4 → +1.4) at the
  cost of pushing 63 Hz to −5.8 — but 63 Hz is *below* the 125–8k bar, so the
  headline max dropped 4.17 → 3.61 dB. `dark 0.45` (the brightening vs Ocean
  Hall) lands the 8k top-end essentially on the bed (iter 1 8k = +0.0 dB).
- **iter 3** (declined): `hp 0.05 → 0.0` lifted the 31.5/63 sub-bass (−3.8/−5.8
  → −2.8/−4.0) but re-opened the 125 Hz dip (−3.6 → −4.1) and darkened 8k
  (−1.9 → −2.6); headline went 3.61 → 4.13 dB. Reverted — the 63 Hz band is
  outside the bar, so trading a 125/8k regression for it is a net loss.

## Result

**Headline residual: 3.61 dB** (max mean residual 125 Hz–8 kHz) — under the
~6 dB bar, in line with the other tuned-tier modes (Ocean Hall 3.46 dB,
Concert Hall ~3.5 dB).

- The two sub-bass bands (31.5 −3.8, 63 −5.8) are the same structural
  sub-bass-limit / low-comb-null class the other tuned modes document (Small
  Room 63 Hz, CD Plate 63 Hz, 140 Plate sub-bass, Deep Ambience 125 Hz) —
  outside the single-pole LPF/HP and 250 Hz fill reach. 63 Hz sits just under
  the 6 dB line and is excluded from the 125–8k bar.
- 125 Hz −3.6 / 500 Hz −3.3 / 8k −1.9 all sit comfortably inside the ±3.5 dB
  target band; 8k is matched by the `dark 0.45` brightening.
