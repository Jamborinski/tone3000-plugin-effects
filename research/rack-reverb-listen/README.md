# Rack Reverb — Wave E hi-fi AA listen pairs

User A/B renders for improvement-list item #9 (hi-fi anti-alias / reconstruct
upgrade). Wrapper-level (product-path) renders: `RackReverb::process` with the
mode's exact preset, default hi-fi params, dither seeded, 3 s pluck-train +
pink-ish noise stimulus (the demo-modalbeeps pattern), stereo 16-bit PCM at the
host rate.

## What changed (and where it does NOT)

Wave E replaces the single 6 dB/oct one-pole anti-alias + reconstruct filters
with a 24 dB/oct cascade (two RBJ Butterworth biquads, Q = 1/√2, corner
min(24 kHz, 0.475·fs)) **only** on the hi-fi branch (internal 48 kHz) when the
**host rate is above 48 kHz** — the only regime where the host↔internal
resampling folds ultrasonic content into the audible band. Everything else
(vintage 24k internal, any host ≤ 48 kHz incl. the 48 kHz default) keeps the
old one-pole path **bit-identically**.

Measured fold artifacts at a 96 kHz host (0.5-amp near-Nyquist tones, wrapper
output): −17…−21 dBFS before → −26…−134 dBFS after (6.9…115.1 dB suppression
across 88.2k/96k; full table in the Wave E commit message). In-band response
is unchanged at 1 kHz (−9.45 → −9.43 dB) and within ±1.1 dB at 19–20 kHz per
the filter bench; the cascade only lifts/ flattens the old one-pole droop
above ~15 kHz at >48 kHz hosts.

## Files

| File | Rate | Engine | Notes |
|---|---|---|---|
| `mode10_concert-hall_BEFORE_96k.wav` | 96 kHz | 639880dd (one-pole) | comb/hall-heavy mode |
| `mode10_concert-hall_AFTER_96k.wav`  | 96 kHz | Wave E (steep cascade) | |
| `mode11_lush-plate_BEFORE_96k.wav`   | 96 kHz | 639880dd (one-pole) | tank-dominated mode |
| `mode11_lush-plate_AFTER_96k.wav`    | 96 kHz | Wave E (steep cascade) | |
| `mode6_spring_BEFORE_96k.wav`        | 96 kHz | 639880dd (one-pole) | spring mode |
| `mode6_spring_AFTER_96k.wav`         | 96 kHz | Wave E (steep cascade) | |
| `mode10_concert-hall_48k.wav`        | 48 kHz | both — byte-identical | md5 8833caab7b686f24e3c7510a61d03086 before AND after: proof the default-rate render is untouched |

MD5s (AFTER files regenerate deterministically — see below):

```
8833caab7b686f24e3c7510a61d03086  mode10_concert-hall_48k.wav
03d7b8a7932beae2531c43d82b4531e8  mode10_concert-hall_AFTER_96k.wav
0d89751d289a75ffc6165e0fc3a1976b  mode10_concert-hall_BEFORE_96k.wav
65eb7a84622282d98b0ba400bea4825d  mode11_lush-plate_AFTER_96k.wav
b451af8d7f45f841400ebacd79fa0272  mode11_lush-plate_BEFORE_96k.wav
e5446aa5a7b6ce03240c117a4bbe94be  mode6_spring_AFTER_96k.wav
feb52d1ccd512bb15fd461f6dbca2969  mode6_spring_BEFORE_96k.wav
```

## Listening guide

- **The 96 kHz pairs are where the change lives.** The stimulus's pink-ish
  noise carries content up to the 48 kHz Nyquist; at a 96 kHz host the old
  one-pole let a good part of that ultrasonic energy through, where the
  resampler folded it back into the audible band as mirrored "fizz"/grain in
  the reverb tail. In the BEFORE files that folded garbage is present (and in
  the AFTER files it is gone — 26…134 dB lower). Focus on the noise-like tail
  after the pluck bursts, and on the top octave of the sustained wash.
- **The in-band character is deliberately near-identical** — the cascade was
  chosen to match the old response within ±1.1 dB at 19–20 kHz (and *lift*
  the old one-pole's mild droop at 10–15 kHz by ~1–2 dB at >48 kHz hosts,
  which reads as very slightly more air, not dulling). If the AFTER files
  sound noticeably different in-band, that is a bug — report it.
- **The 48 kHz file is the control**: identical bytes pre/post change. Any
  48 kHz DAW session renders exactly as before.

## Reproduce

```sh
cmake --build build --target DspTests -- -j12
./script/test-dsp.sh            # BENCHMARK tier includes the dumper
# or directly:
build/test/DspTests_artefacts/RelWithDebInfo/DspTests \
  --gtest_filter='RackReVerb.DumpHiFiAAListenPairs'
```

The dumper (`RackReVerb.DumpHiFiAAListenPairs`, BENCHMARK tier) rewrites the
`*_AFTER_96k` and `_48k` files byte-identically. The `*_BEFORE_96k` files are
committed snapshots of the 639880dd renders — they cannot be regenerated from
the current tree (that is the point).

Guards: `RackReverb.NearNyquistFoldSuppressedHiFi96k` (fold suppression),
`RackReverb.VintagePathDigestBitIdentity` (vintage path bit-exact),
`RackReverb.SteepAARearmsOnInternalRateFlip` (no stale-rate state on 24k↔48k
flips), `RackReverb.FreezeDefaultOffBitIdentity` (default-off render law —
unchanged, the gate keeps the 48 kHz default path bit-identical).
