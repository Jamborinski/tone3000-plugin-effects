# Rack Reverb audit C4 — handoff artifacts

Evidence preserved from the C3-era wave (Wave C worker, 2026-12-10) so the
C0 headroom finding survives /tmp cleanup. Everything here is historical
evidence — commit as-is, do not "refresh" the numbers.

## The finding (C0, quoted from the Wave C task handoff)

> HEADROOM VERDICT — already reported to supervisor; a separate C4 item will
> fix it later. 8 of 21 modes exceed the ±1.5 wet-ceiling convention at 100%
> wet hot input because kModeGain (up to ×7.65) is applied after the engine's
> saturateWet with no post-gain bound, and the chain has no master clamp.
> Leave this EXACTLY as-is.

Baseline violating-mode table (old stimulus, unrecovered; linear-peak reading,
ordering only): Room 6.21, Concert Hall 3.23, Small Room 3.06, Chamber 3.01,
Rich Plate 2.74, Medium Hall 1.73, Plate 1.63, Rich Chamber 1.51.

## Files

- `c3-peak-base.txt` — post-gain peak table at 2962a5a9 (pre-Wave-C engine),
  raw harness output: sustained stereo (L=R) Kellet pink, RMS levels
  0.25/0.5/1.0 (−12/−6/0 dBFS RMS), 2.0 s, wrapper level, exact per-mode
  presets. 21 modes × 3 levels.
- `c3-peak-head.txt` — the same table at 58c333d4 (post-C1/C2/C3). The
  permanent harness `RackReVerb.DumpC4PostGainPeaks` (test/src/
  rack_reverb_tests.cpp) reproduces this file exactly at 58c333d4.
- `c4-handoff-table.md` — the 8 bound-violating modes, base vs head, per
  level, with the old-stimulus table quoted for ordering.
- `wip-full.patch` — the dead Wave C worker's original uncommitted C1 WIP
  (per-channel comb feed + per-channel shimmer + TMP harnesses), preserved
  verbatim; superseded by commit 2d18439b.

## Key C3-era measurements (from the same session)

- Post-gain peak deltas base→head: ≤ +1.18 dB, mechanism = the sanctioned
  kModeGain re-flatten (RMS-contract restoration) passing through unbounded;
  gain deltas track peak deltas almost exactly (Room gain Δ +0.78 dB vs peak
  Δ +0.79 dB).
- Engine-level (pre-trim) peaks did NOT worsen on any of the 8 violating
  modes (Room +0.01, Chamber +0.02, Concert Hall −0.15, Small Room 0.00,
  Rich Plate 0.00, Medium Hall −1.11, Plate −0.14, Rich Chamber +0.03 dB).
- Springs (6, 14) exceed linear-1.5 at ≥ −6 dBFS stimulus (1.55/1.74 at base,
  gains unchanged by Wave C) — the violation set is stimulus-dependent.
- Old-stimulus reconstruction: the −6 dBFS RMS sustained level reproduces the
  old table's ordering and magnitudes within ±25% (Room 7.72 vs 6.21),
  suggesting the original C0 stimulus was ≈ −6..−7 dBFS RMS sustained pink.
