---
type: "Reference"
title: "Effects DSP invariants"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-18T00:12:50.485Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T00:12:50.485Z
sources:
  - id: openwiki-source-8037e2358a2c4f9b2c722a11
    resource: repo://AGENTS.md
  - id: openwiki-source-7bffef5a8b4bf505c090b70d
    resource: repo://docs/agents/dsp-invariants.md
  - id: openwiki-source-bf96acd1df7b85a128b0bb8a
    resource: repo://plugin/include/effects/compressor/Compressor.h
  - id: openwiki-source-20ccbc7b2e0e740ecdc75d17
    resource: repo://plugin/include/effects/studio_delay/StudioDelay.h
  - id: openwiki-source-36e3d489c281c677dc096cf1
    resource: repo://plugin/include/effects/studiocompressor/dsp/SCCrossover.hpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-34942db957942a87aa1908e9
    resource: repo://test/src/chain_load_param_restore_tests.cpp
  - id: openwiki-source-f7314a6753252640f3c29f89
    resource: repo://test/src/studio_delay_tests.cpp
---

# Effects DSP invariants

The cross-effect contracts in
`docs/agents/dsp-invariants.md` that every change wave must preserve.
These are the repo's standing rules — violating one is a regression even
if the suite passes.

## Guard-pattern catalog

- **Bit-identity gating via constant selection**: off-states must render
  bit-identical to the bypassed chain (e.g. `rndamt == 0` skips every
  detune path; `grain = 0` → pure interpolated read). Proven by
  render-compare, not by reading code.
- **Amplitude-invariance + no-impulse guards**: laws must behave identically
  at all amplitudes where they claim unity, and impulse probes must not
  reveal hidden state.
- **Peak ceilings**: sustained feedback trains must stay under the house
  1.0 peak ceiling at max settings.
- **Every regression pin must be demonstrated to fail against pre-fix
  code** — a pin that never saw red is not evidence.

## Loop stability

Every feedback loop must stay **below unity at small signal** in every mode
of every effect: `kMaxFeedback` 0.9, allpass coefficients ≤ 0.98, and
in-loop compressors must measure rep5/rep1 < 0.8 at fb 0.9. Unity soft-clip
laws apply: no makeup gain inside a loop clip.

## Port-license two-lane rule

- **VERBATIM lane** — MIT/PD-licensed code is portable: structure AND
  constants, with attribution at the port site.
- **MEASURE-DON'T-COPY lane** — for other references: oracle-only fit,
  plain tolerances, naming no reference in shipping code, with the origin
  documented in `research/` (gitignored local material; BATCH-REPORT docs
  are tracked).

## Identifier state (post-scrub)

Shipping identifiers are generic: `SC*` headers (SCCrossover, SCFilters…),
`optoSoftClip`/`tauVariMu`/`pVariMu`/`compReleaseVariMu`/`isVariMu`,
`AmpHeadAmpCircuitsGen1.cpp`, `fetSag`. Effect naming follows the
de-branded conventions — the "140 plate" family, mode names by character
(Bloom, Drifter, Opto Tape…), knob names by function. **KEPT by ruling**:
academic citations (Moore, DAFX papers), `SRVERB2` (our own "Studio ReVerb
2" shorthand), Overdrive mode nicknames (defaults-table keys), and chip
part numbers in measurement contexts.

## The MEASURE rule

Probe/sweep measurements in the REAL engine, plus user A/B, before
shipping. `CONSIDERED & DECLINED` entries in the invariants doc are
user-eared contracts — never silently simplify a declined idea back in.

## Studio Delay fences (the strictest case)

- Dirt ladder: strict ×1.05 monotonicity across modes (measured realised
  dB).
- Distinctness: 190-pair musical matrix ≥ 0.05 (family floors ≥ 0.15).
- Makeup gain: exactly unity at rest.
- `peakCoefficients` realised dB is (f, Q)-dependent — ×0.22 (Q 0.9) to
  ×2.46 (Q 2.2) of nominal, and low-f/low-Q "boosts" can INVERT to cuts.
  **Always measure realised, never trust nominal.**

## Standing audio-path laws

Zero latency for all effects and ports regardless of license; the
restore-funnel law (`prepare()` idempotent, never resets engine state);
the wet-path one-pole smoothing tau is banned from feedback-loop feeds.

## Fresh-insert Mix law (2026-12-17)

**Every delay and reverb `EffectKind` seeds the block Mix at 50% (0.5)
on fresh insert** (user ruling 2026-12-17: "any delays or reverbs should
default their mix to 50%"). The per-kind seed lives in exactly ONE place —
the fully-wet ternary in `addEffectBlock` (ProcessorChain.cpp):
**RetroReverb, StudioReverb, and RackReverb were removed from it** (they
seeded 100% from their kind intros, `ce8fdbd5` / `bfdfa9ec`); the other
nine delay/reverb kinds were already balanced. **EchoBoost is deliberately
NOT covered** — it is a Drive-category clean boost, fully wet by design,
not a delay. Because the DSP applies a square taper (`m = mix²`,
Processor.cpp), the 50% knob lands at **25% wet** — the regime every delay
kind already ships in. Drift-proofing: `EveryDelayAndReverbKindSeeds-
FreshMixAtFiftyPercent` (chain_load_param_restore_tests.cpp) pins all 12
kinds' fresh serialized rows — the list cannot silently re-drift. Block-level
Mix is never carried on preset rows (the Default-preset-row law: fresh
insert == Default row; see presets-persistence). Non-delay/reverb fully-wet
kinds (AmpTremolo, compressors, cabs, …) are untouched by this law.
