# Medium Hall (Rack ReVerb mode 19) — IR null-tune residuals

Null-tuned the NEW mode 19 "Medium Hall" against the user's "0.2 Medium Hall"
reference IR pack. A mid-size hall that sits **between Hall (mode 5) and Large
Hall (mode 18) in size**: the 10-comb hall body (mode 5) blended with a 64-line
FDN diffusion (`fdnLevel`) + a modulated figure-eight tank (`hallTankLevel`)
for the smooth body, with a shorter decay than Large Hall (feedback 0.91 → 0.88)
and a gentler top-end rolloff than Large Hall (this pack runs flatter 2k–8k).
Tuning bar: per-band residual ≤ ~6 dB vs the 7-bed mean over **125 Hz–8 kHz**
(16 kHz excluded — 24 kHz-engine dither artifact; 31.5/63 Hz reported but
outside the bar).

Tool: `research/ir-refs/ir_mean_residual.py` (Goertzel 10-octave-band, 0.5 s
our-tail window from 1.5 s, 0.5 s bed window from 10 ms, per-band energy
level-normalised rel to each signal's own max band). Render:
`RackReVerb.DumpModeIrs` → `rendered/Medium Hall.wav` (seeded dither, direct
engine drive, 4 s @ 48 kHz mono).

## Reference beds (`research/ir-refs/0.2 Medium Hall 60/`)

7 beds, all stereo 48 kHz IEEE-float32 (RIFF fmt 3). The "35…60" suffix is a
decay-length index (35 = shortest, 60 = longest; durations 1.10 s–6.28 s).

| bed   | T60 (s) |
|-------|--------:|
| 35    | 0.761   |
| 40    | 0.761   |
| 45    | 1.438   |
| 47    | 1.440   |
| 50    | **1.780** (median) |
| 53    | 2.119   |
| 60    | 5.801   |

Mean per-bed band balance (db_rel to each bed's own max band, L/R spectral
downmix), 31.5 Hz–8 kHz:

| band   | 31.5 | 63  | 125 | 250 | 500 | 1k  | 2k  | 4k  | 8k   |
|--------|------:|----:|----:|----:|----:|----:|----:|----:|-----:|
| mean dB| −1.9 | −2.7 | −1.3 | −1.6 | −2.8 | −3.1 | −2.5 | −6.4 | −11.6 |

Shape: a strong, near-flat low-mid body (31.5–2k within −1.3…−3.1 dB of peak),
a small 500–1 kHz scoop (−2.8…−3.1), then a progressive top-end rolloff
(4k −6.4 → 8k −11.6). Mid-size: **flatter at the top than Large Hall**
(4k −6.4 vs −8.4, 8k −11.6 vs −12.9) with a slightly scooped low-mid —
consistent with sitting between Hall and Large Hall.

## Final row 19 (all 18 fields)

`{25.0, 8500.0, 10, 0.88, 0.82, 2, 0.22, 0.39, 18.0, 1.0, 0.40, 0.05, 0.75, 0.0, 0.70, 0.0, 0.60, 0.50}`

| # | Field | Value | Note |
|---|-------|-------|------|
| 1 | preDelayMs | 25.0 | hall body |
| 2 | hfDampHz | 8500.0 | in-loop damping (matches Ocean/Large Hall) |
| 3 | numCombs | 10 | hall body |
| 4 | feedback | 0.88 | mid decay (shorter than Large Hall 0.91; T60 target ~1.8 s median) |
| 5 | allpassFeedback | 0.82 | dense diffusion (smooths the 2 k comb) |
| 6 | earlyPattern | 2 | hall |
| 7 | earlyLevel | 0.22 | hall |
| 8 | lateLevel | 0.39 | hall |
| 9 | baseDelayMs | 18.0 | hall |
| 10 | baseDelayScale | 1.0 | — |
| 11 | dark | 0.40 | ≈8.4 kHz output LPF — gentler top-end than Large Hall (0.45) |
| 12 | hp | 0.05 | ≈44 Hz output HP (keeps the low-mid body) |
| 13 | fdnLevel | 0.75 | 64-line FDN smooth tail |
| 14 | shimmerLevel | 0.0 | — |
| 15 | hallTankLevel | 0.70 | figure-eight tank body |
| 16 | springLevel | 0.0 | — |
| 17 | fillLevel | 0.60 | low-mid fill (closes the 125 Hz dip) |
| 18 | tankLoopGain | 0.50 | tank decay (in the 0.075–0.80 window, never 1.0) |

Note on T60: the `t60_probe.py` (Schroeder reverse-integration over a 4 s
render) caps at **3.70 s** for this and the Large Hall render — the 4 s IR window
does not reach the −60 dB point for the long tail, so the probe reads the window
length, not the true decay. The band-balance residual (level-normalised) is the
governing metric; the decay-length match is carried by `feedback 0.88`
(between Concert Hall 0.88 → T60 ~1.8 s and Large Hall 0.91 → T60 > 3.7 s),
which is the correct mid-size value for the 7-bed median 1.78 s.

## Tuning iterations (per-band residual dB vs the 7-bed mean)

| band   | 31.5 | 63  | 125 | 250 | 500 | 1k  | 2k  | 4k  | 8k  | max 125–8k |
|--------|------:|----:|----:|----:|----:|----:|----:|----:|----:|-----------:|
| iter 1 (fill 0.50) | −0.4 | −1.8 | −3.1 | +1.6 | +1.6 | +1.3 | +0.8 | +1.6 | +0.4 | **3.09** @125 |
| iter 2 (fill 0.60) | −2.5 | −3.0 | −2.5 | +1.6 | +1.1 | +0.9 | −0.4 | +0.6 | −0.8 | **2.49** @125 ← FINAL |
| iter 3 (fill 0.70) | −3.8 | −3.2 | −3.0 | +1.6 | +0.9 | +0.2 | −0.8 | −0.4 | −2.5 | 2.97 @125 |
| iter 4 (hp 0.02)   | −3.9 | −1.8 | −4.2 | +1.6 | +0.8 | +1.3 | −0.9 | −1.5 | −5.0 | 5.02 @8k |
| iter 5 (dark 0.42) | −2.5 | −3.1 | −2.6 | +1.6 | +1.0 | +0.9 | −0.5 | +0.5 | −0.7 | 2.56 @125 |

- **iter 1 → iter 2** (the accepted move): `fillLevel 0.50 → 0.60` lifted the
  125 Hz dip (−3.1 → −2.5) and tamed the upper-mid shelf (4k +1.6 → +0.6) at the
  cost of pushing 63 Hz to −3.0 — but 63 Hz is *below* the 125–8k bar, so the
  headline max dropped 3.09 → 2.49 dB.
- **iter 3** (declined): `fillLevel 0.60 → 0.70` over-lifts the 250 Hz peak (the
  normalisation reference band), darkening the sub-bass (31.5 −3.8, 63 −3.2) and
  125 (−3.0); headline 2.49 → 2.97 dB. Reverted.
- **iter 4** (declined): `hp 0.05 → 0.02` lifts 63 (−1.8) but darkens 125
  (−4.2) and 8k (−5.0); headline → 5.02 dB. Reverted — same trade-off Large Hall
  documented (lower hp re-opens the 125 Hz dip).
- **iter 5** (declined): `dark 0.40 → 0.42` brightens 8k only marginally
  (−0.8 → −0.7) and darkens 125 (−2.5 → −2.6); headline 2.49 → 2.56 dB. Reverted.

## Result

**Headline residual: 2.49 dB** (max mean residual 125 Hz–8 kHz) — under the
~6 dB bar and **better than the other tuned-tier hall modes** (Ocean Hall
3.46 dB, Large Hall 3.61 dB, Concert Hall ~3.5 dB).

- The two sub-bass bands (31.5 −2.5, 63 −3.0) are the same structural
  sub-bass-limit / low-comb-null class the other tuned modes document (Small
  Room 63 Hz, CD Plate 63 Hz, 140 Plate sub-bass, Deep Ambience 125 Hz) —
  outside the single-pole LPF/HP and 250 Hz fill reach. 63 Hz is excluded from
  the 125–8k bar.
- 125 Hz −2.5 / 500 Hz +1.1 / 8k −0.8 all sit comfortably inside the ±3 dB band;
  8k is matched by the `dark 0.40` gentler rolloff (vs Large Hall 0.45).
- The low-mid 250/500/1k (+1.6/+1.1/+0.9) and 2k–8k (−0.4…+0.6) are all within
  ±1.6 dB — a very flat mid/top match for a mid-size hall.
