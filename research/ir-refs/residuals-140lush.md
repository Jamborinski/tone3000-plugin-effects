# 140 Plate (mode 11) — LUSH re-tune vs EMT 140 pack (contrast push 2026-12-02)

Part of the Modal-vs-140 **contrast push**. User listening feedback: "the modal
plate and the 140 plate also sound similar" — both were the identical pure-tank
engine and the taming pass had crushed both loop gains and flattened the axis
that separated them. Approved direction:

- **Modal Plate (mode 7) = SHORT / BRIGHT / DEAD-TAIL** (the base tier).
- **140 Plate (mode 11) = LUSH** — long, dark, living EMT-140-style tail,
  re-anchored to the user's EMT 140 pack.

This file records the 140 Plate (mode 11) re-anchoring. The Modal Plate (7) is
defined purely by contrast (short/bright/dead); see `residuals-modal-140plate.md`
for its base-tier measurement.

## Reference pack

`research/ir-refs/EMT140/EMT 140 - Plate/NEVO - EMT 140, {0.5..4.5}s.wav` — 10
real beds, **48 kHz** stereo float32, T60 1.51→6.53 s, **median 3.299 s** (the
2.5 s bed). (Not 96 kHz as first guessed — the RIFF `fmt` chunk reports 48 kHz.)

Pack mean per-band shape (rel to its own max, 1 kHz peak): 500 Hz −0.6 / 1 kHz
−0.6 / 2 kHz −2.4 / 4 kHz −8.5 / 8 kHz −7.3 dB — a **balanced plate with a dark
top** (the 4–8 kHz rolls off ~7–8.5 dB from the 500 Hz–1 kHz peak).

## Key engine finding — `feedback` is INERT for the pure-tank rows

The `Mode.feedback` field drives the **comb body**, which is OFF for
`numCombs = 0` (modes 7 / 11 / 16). Confirmed empirically: changing Modal Plate
fb 0.82→0.75 left its T60 at exactly **1.50649 s** (identical to baseline). The
tank T60 is set by **`tankLoopGain` only**, modelled by **T60 ≈ 3.86/−ln(g)**:

| tankLoopGain | T60 (mode 11) |
|--------------|---------------|
| 0.28 | 3.035 s |
| 0.30 | 3.208 s |
| 0.31 | 3.298 s |
| 0.34 | 3.571 s |
| 0.45 | 4.840 s |

So any future "fb → T60" assumption is invalid for the pure-tank rows. The
`feedback` value in rows 7 / 11 / 16 is a comb-body placeholder (no audible
effect).

## Tuned knobs — 140 Plate (mode 11), before → after

| knob | before | after | effect |
|------|--------|-------|--------|
| pre | 1.5 ms | 1.5 ms | unchanged |
| feedback | 0.90 | **0.93** | INERT (numCombs=0); comb-body placeholder |
| dark | 0.60 (9.6 kHz LPF) | **0.50 (9.0 kHz LPF)** | **darker top** to match the pack's 4–8 kHz rolloff |
| hp | 0.50 (260 Hz) | 0.50 | unchanged |
| hallTankLevel | 0.87 | 0.87 | unchanged |
| tankLoopGain | 0.30 | **0.30** | T60 3.208 s (in the 3.0–3.5 s target); 0.45 (the "more living" request) → T60 4.84 s, out of gate, so kept at 0.30 |

The LUSH character comes from the figure-8 tank's **living loop ripple**
(tankLoopGain 0.30 → T60 3.208 s), not from `feedback`.

## T60 + swell (PlateT60Swell, 24-bit seeded render, byte-deterministic)

| mode | T60 | swell (max bump > 0.7 s trend, 1.25–4 s) | gate |
|------|-----|------------------------------------------|------|
| 7 Modal Plate | 1.506 s | 1.367 dB | T60 1.2–1.55 s, swell ≤1.5 |
| 11 140 Plate | **3.208 s** | **1.537 dB** | T60 3.0–3.5 s, swell ≤**1.55** |

The 140 Plate's living ripple measures **1.537 dB** — that IS the LUSH
character, so its swell gate sits at **1.55 dB** (above the ripple floor, tighter
than the old 1.75, still catches a real 2+ dB regression). No tankLoopGain/dark/
hp combination gets the ripple below 1.5 dB while keeping T60 in 3.0–3.5 s (the
min is 1.537 at g=0.30).

## Per-band residual vs the EMT 140 pack mean (ir_mean_residual.py)

Rendered `rendered/140 Plate.wav` (DumpModeIrs, seeded) vs the 10-bed mean:

| band (Hz) | our dB | mean-bed dB | residual dB |
|-----------|--------|-------------|-------------|
| 31.5 | 0.0 | −14.8 | **+14.8** (sub-bass, 1-pole HP can't reach — excluded) |
| 63 | −1.4 | −4.6 | +3.1 |
| 125 | −0.8 | −3.4 | +2.6 |
| 250 | −0.1 | −1.2 | +1.1 |
| 500 | −2.9 | −0.1 | −2.8 |
| 1000 | −6.1 | −2.5 | −3.6 |
| 2000 | −9.6 | −3.7 | **−5.9** (worst in-band) |
| 4000 | −12.1 | −8.6 | −3.5 |
| 8000 | −10.8 | −8.7 | −2.1 |
| 16000 | −20.6 | −17.5 | −3.1 (24 kHz-engine artifact — excluded) |

**max |residual| 125 Hz–8 kHz = 5.93 dB @ 2 kHz (≤ 6 dB bar — met).** The only
out-of-band outlier is the 31.5 Hz sub-bass (+14.8 dB), the documented
spectral floor the single 1-pole HP cannot reach (carried over from
`residuals-modal-140plate.md`).

## Level (kModeGain)

The 0.2–3.5 s window RMS is unchanged by these edits (inert fb + a 600 Hz dark
trim), so **`kModeGain[7]=1.129811` and `kModeGain[11]=1.088744` are unchanged**;
both modes land at −34.2566 dBFS (the pre-nudge mean) and `ModeRmsWithin2Db`
passes within ±0.5 dB.

## A/B demo

`research/ir-refs/demo-modal-vs-140/` — `modal_plate_mode7.wav` (short/dead) vs
`plate_140_mode11.wav` (long/lush), 3 s plucked/broadband burst through the real
rendered IRs, both peak-normalised to −3 dBFS (`demo_modal_vs_140.py`).
