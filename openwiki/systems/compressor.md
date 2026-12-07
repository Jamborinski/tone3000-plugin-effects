---
type: "Reference"
title: "Compressor (generic laws) & FetCompressor"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-bf96acd1df7b85a128b0bb8a
    resource: repo://plugin/include/effects/compressor/Compressor.h
  - id: openwiki-source-9cc7733c08f886173795e627
    resource: repo://plugin/include/effects/compressor/fet/Compressor_Fet.h
  - id: openwiki-source-df3e253b53c8b831e0c3e8f4
    resource: repo://plugin/include/effects/compressor/opto/Compressor_Opto.h
  - id: openwiki-source-20ccbc7b2e0e740ecdc75d17
    resource: repo://plugin/include/effects/studio_delay/StudioDelay.h
  - id: openwiki-source-a85441fdc4db6201f83d500c
    resource: repo://plugin/src/effects/fetcompressor/FetCompressor.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-9122ffeb8c7fc8e2457955ce
    resource: repo://test/src/effect_tests.cpp
  - id: openwiki-source-8e394cf3f5a70c9ed48b76f9
    resource: repo://test/src/fet_compressor_effect_tests.cpp
---

# Compressor (generic laws) & FetCompressor

Two things share the "compressor" name: the **generic five-law compressor
effect host** (`EffectKind::Compressor`) and the **standalone FET
compressor effect** (`FetCompressor`). The generic laws are also the DSP
source for Studio Delay's in-loop compressor voices.

## The five-law host

`plugin/include/effects/compressor/Compressor.h`:

- `kNumModes = 5`; `modeName(int)` labels by stored int: **0 VCA, 1 Tube,
  2 Opto, 3 FET, 4 Vari-Mu** (Compressor.h:103-112).
- An **11-field Params aggregate** (positional, like every engine).
- Per-mode laws live in `compressor/{vca,tube,opto,fet,varimu}/` and are
  included at the file end of the host header (the host-include pattern).
- `numTypes = 1` — the mode axis is an identity-wrapper type axis, not
  separate block types.

### The laws

- **VCA** — clean RMS detection, soft knee, plus the PUNCH 50/50 blend.
- **Tube** — third-dominant warmth; attack 50 ms / release 1000 ms feel.
- **Opto** — two-stage optical cell (program-dependent LED→cell stages,
  `optoSoftClip`, `tauVariMu`, `pVariMu`) operating **inside the feedback
  loop** — the downward-only stability contract applies.
- **FET** — fast-peak + slow-RMS detection, hard knee (JFET parabolic
  transfer shape).
- **Vari-Mu** — flux-core style, odd-only saturation, `compReleaseVariMu`
  release law.

Academic citations are kept by ruling: the optical-cell coloration is
"tuned to REAL-UNIT MEASUREMENTS (Moore, AAM…)" at Compressor.h:61 and
:517 — published-paper references, not product names.

## Studio Delay borrows these laws

Studio Delay's in-loop compressor voices are re-implementations of these
generic laws — never described by external product names:

- **Mode 4 (FET)** — the fast/slow dual-envelope + JFET-knee shape from
  `compressor/fet/Compressor_Fet.h` (`detectorFet`), in-loop downward-only
  with exact unity for small signals.
- **Modes 11 (Opto) and 18 (Opto Tape)** — share the optical cell from
  `compressor/opto/Compressor_Opto.h` verbatim (detector law, constants);
  mode 18 adds a wet-side-only tape transport on top, leaving loop gain
  ≤ 1.

## FetCompressor (standalone effect)

`plugin/src/effects/fetcompressor/FetCompressor.cpp` — a standalone FET
compressor. Its `fetSag` param was renamed from `fetTimeWarp` (2026-12-06,
naming-only) with a **dual-key persistence fallback**: save writes
`fetSag` (ProcessorState.cpp:536); load reads
`getProperty("fetSag", getProperty("fetTimeWarp", 0.0))`
(ProcessorState.cpp:1037-1040), so legacy projects load unchanged.

## Tests

- 18 TESTs in `test/src/fet_compressor_effect_tests.cpp` for the
  standalone effect.
- The generic laws are covered by the `CompressorTest` family in
  `test/src/effect_tests.cpp`.
