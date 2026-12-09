---
type: "Reference"
title: "Studio Compressor (multi-character)"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-09T22:11:11.926Z
sources:
  - id: openwiki-source-936cc4fa637d2380d48fbca3
    resource: repo://plugin/include/effects/studiocompressor/dsp/SCFilters.hpp
  - id: openwiki-source-d7453f8d409b0c39705afc9a
    resource: repo://plugin/include/effects/studiocompressor/StudioCompressor.h
  - id: openwiki-source-a8540157acb6ebd19a0b793f
    resource: repo://plugin/src/effects/studiocompressor/StudioCompressor.cpp
  - id: openwiki-source-8989d36d5c041a51b5fe50d9
    resource: repo://test/src/studio_compressor_tests.cpp
---

# Studio Compressor (multi-character)

`EffectKind::StudioCompressor` — the eight-character studio compressor
core and its wrapper. **"MC" = multi-character** (StudioCompressor.h:13)
— NOT a vendor product name; the de-branding pass documented this
reading and zero residual vendor tokens remain in the tree.

## The SC DSP headers

All engine headers are genericized `SC*.hpp` under
`plugin/include/effects/studiocompressor/dsp/`: `SCFilters`,
`SCCrossover`, `SCFastMath`, `SCOversampler`, `SCDenormals`,
`SCSmoothed` — with macros/constants `SC_HAS_SSE`, `kSCTwoPi`,
`kSCPi`. The engine core lives in
`plugin/include/effects/studiocompressor/engine/MultiCompDSP.hpp`.

## The Sag law

```
droopDb = kSagMaxDb(3.0) · sag · clamp(grDb / kSagOnsetGrDb(12.0), 0, 1)
```

Applied **post-trim, pre-postEq**; GR comes from in/out followers with
`inLevel` captured **BEFORE** the in-place `processBlock`. **Sag
replaces Drive in the UI.** (The param was renamed from "TimeWarp" to
"fetSag"/Sag with the dual-key persistence fallback — see Presets.)

## Sidechain & post-EQ

- Sidechain **HP 20-500 Hz, detector-only** (never in the audio path).
- **3-band post-EQ**: shelf 30-400 / peak 200 Hz-5 kHz Q 0.5-4 /
  shelf 2-16 kHz, all **±12 dB**, with a **noon bypass** (flat at
  centre).

## Mode trims (output normalization)

`kModeTrimDb` per mode — **post-engine, pre-postEq, smoothed**; the
post-trim spread across modes is < 0.2 dB:

| Mode | Trim dB |
|---|---|
| OPTO | −11.80 |
| FET BLACK | +23.80 |
| VCA | +6.64 |
| BUS | −5.16 |
| FET BLUE | +11.69 |
| STUDIO VCA | +3.05 |
| DIGITAL | +9.75 |
| MULTIBAND | +6.38 |

## Tests

**45 TESTs** in `test/src/studio_compressor_tests.cpp` (33 + 11 + 1).
