// Shared per-mode mapping table for the Studio Compressor: the ONE source of
// truth for how a stored 0..1 knob face maps to each mode's real units. Two
// consumers read it (the FET attack/release-constants pattern in
// engine/MultiCompParams.hpp, widened from one law to the whole face):
//   - the wrapper (StudioCompressor.cpp setParams) drives the engine with it;
//   - the UI's mode-aware readout scales (KnobScale.h scThreshold/scRatio/
//     scAttack/scRelease) display it.
// Before this table the two sides hard-coded the same endpoints twice and had
// already drifted (the OPTO additive trio's inverted face was missing from the
// readouts); the engine's domains below are the truth of record.
//
// Header-only and framework-free on purpose: NO engine headers are included
// (the UI must not pull engine internals), and no JUCE types. StudioCompressor.cpp
// static_asserts the engine-owned constants (vcaLaw threshold bounds, the FET
// attack/release legacy domains) against these rows so the table cannot drift
// away from the engine.
#pragma once

namespace scmode {

// How a stored 0..1 face maps to the mode's real units (the repo's enum
// style: one enumerator per line, no trailing comma, no explicit underlying
// type -- MultiCompDSP.hpp's Parameter/MultibandParameter pattern).
enum class ScMapKind
{
    Percent,  // clamp01(face) * 100 (OPTO peak-reduction/Gain faces; the VCA
              // ratio's measured compress-law position 0..100)
    Linear,   // lo + (hi - lo) * face, UNCLAMPED (the lerp() the wrapper used)
    Log,      // lo * (hi/lo)^clamp01(face)
    Detent    // lround(clamp01(face) * detents), positions 0..detents
};

// One knob face's mapping row. Plain aggregate (no default member
// initializers, engine POD style): every kScModeRanges row below initializes
// all five fields explicitly, so the defaults would be documentation only.
struct ScParamRange {
  ScMapKind kind;            // how face -> real units maps
  float lo;                  // real-unit endpoint at face 0 (Linear/Log;
                             // Percent/Detent keep 0/hi for documentation)
  float hi;                  // real-unit endpoint at face 1
  int detents;               // Detent: steps above position 0
  bool faceInverted;         // the engine reads the 1 - face (OPTO's additive
                             // ratio/attack/release trio: the right end of the
                             // face is the original behaviour)
};

// The five mode-aware knob faces (threshold/ratio/attack/release/makeup).
// Params the table deliberately does NOT cover: drive/headroom (no mode-aware
// UI scale exists -- the face shows Sag instead) and the wrapper-derived
// scale laws (VcaAttackScale/ReleaseScale, StudioVcaReleaseScale -- pow(2,..)
// laws, not ranges; they live in setParams).
struct ScModeRanges {
  ScParamRange threshold;
  ScParamRange ratio;
  ScParamRange attack;
  ScParamRange release;
  ScParamRange makeup;
};

inline constexpr int kScNumModes = 8;

// Engine truth of record (StudioCompressor.cpp setParams, pre-table):
//   0 OPTO       peak reduction 0..100 %; additive ratio log 1..20 / attack
//                log 0.01..500 ms / release log 1..5000 ms, all on the
//                INVERTED face; Gain 0..100 %.
//   1 FET BLUE   thr lerp(-60,0) dB; ratio 5-position detent (0..4);
//                attack log 0.02..80 ms; release the legacy 50..1100 domain
//                (50 = the SLOW stop, not a time); output lerp(-20,20) dB.
//   2 VCA        thr lerp(-55,0) dB (vcaLaw bounds); ratio = law position
//                clamp01*100 (1:1..INF); attack log 0.1..50 ms; release log
//                10..5000 ms; output lerp(-20,20) dB.
//   3 BUS        thr lerp(-30,15) dB; console detents: ratio 3-position,
//                attack 6-position, release 5-position; makeup lerp(0,20) dB.
//   4 FET BLACK  shares the FET rows; ratio 11-position detent (0..10).
//   5 STUDIO VCA thr lerp(-50,20) dB; ratio log 1..50; attack log
//                0.1805..75 ms; release log 100..4000 ms; output lerp(-20,40).
//   6 DIGITAL    thr lerp(-60,0) dB; ratio log 1..100; attack log 0.01..500;
//                release log 1..5000; output lerp(-24,24).
//   7 PARALLEL   thr lerp(-60,0) dB; ratio log 1..20; attack log 0.1..100;
//                release log 10..1000; makeup lerp(-12,12) (all four bands,
//                hardwired identical).
inline constexpr ScModeRanges kScModeRanges[kScNumModes] = {
    // 0 OPTO
    {{scmode::ScMapKind::Percent, 0.0f, 100.0f, 0, false},   // threshold: % peak reduction
     {scmode::ScMapKind::Log, 1.0f, 20.0f, 0, true},         // ratio: additive, inverted face
     {scmode::ScMapKind::Log, 0.01f, 500.0f, 0, true},       // attack: ms, inverted face
     {scmode::ScMapKind::Log, 1.0f, 5000.0f, 0, true},       // release: ms, inverted face
     {scmode::ScMapKind::Percent, 0.0f, 100.0f, 0, false}},  // makeup: Gain %
    // 1 FET BLUE
    {{scmode::ScMapKind::Linear, -60.0f, 0.0f, 0, false},
     {scmode::ScMapKind::Detent, 0.0f, 4.0f, 4, false},
     {scmode::ScMapKind::Log, 0.02f, 80.0f, 0, false},
     {scmode::ScMapKind::Linear, 50.0f, 1100.0f, 0, false},
     {scmode::ScMapKind::Linear, -20.0f, 20.0f, 0, false}},
    // 2 VCA
    {{scmode::ScMapKind::Linear, -55.0f, 0.0f, 0, false},
     {scmode::ScMapKind::Percent, 0.0f, 100.0f, 0, false},  // law position 0..100
     {scmode::ScMapKind::Log, 0.1f, 50.0f, 0, false},
     {scmode::ScMapKind::Log, 10.0f, 5000.0f, 0, false},
     {scmode::ScMapKind::Linear, -20.0f, 20.0f, 0, false}},
    // 3 BUS
    {{scmode::ScMapKind::Linear, -30.0f, 15.0f, 0, false},
     {scmode::ScMapKind::Detent, 0.0f, 2.0f, 2, false},
     {scmode::ScMapKind::Detent, 0.0f, 5.0f, 5, false},
     {scmode::ScMapKind::Detent, 0.0f, 4.0f, 4, false},
     {scmode::ScMapKind::Linear, 0.0f, 20.0f, 0, false}},
    // 4 FET BLACK
    {{scmode::ScMapKind::Linear, -60.0f, 0.0f, 0, false},
     {scmode::ScMapKind::Detent, 0.0f, 10.0f, 10, false},
     {scmode::ScMapKind::Log, 0.02f, 80.0f, 0, false},
     {scmode::ScMapKind::Linear, 50.0f, 1100.0f, 0, false},
     {scmode::ScMapKind::Linear, -20.0f, 20.0f, 0, false}},
    // 5 STUDIO VCA
    {{scmode::ScMapKind::Linear, -50.0f, 20.0f, 0, false},
     {scmode::ScMapKind::Log, 1.0f, 50.0f, 0, false},
     {scmode::ScMapKind::Log, 0.1805f, 75.0f, 0, false},
     {scmode::ScMapKind::Log, 100.0f, 4000.0f, 0, false},
     {scmode::ScMapKind::Linear, -20.0f, 40.0f, 0, false}},
    // 6 DIGITAL
    {{scmode::ScMapKind::Linear, -60.0f, 0.0f, 0, false},
     {scmode::ScMapKind::Log, 1.0f, 100.0f, 0, false},
     {scmode::ScMapKind::Log, 0.01f, 500.0f, 0, false},
     {scmode::ScMapKind::Log, 1.0f, 5000.0f, 0, false},
     {scmode::ScMapKind::Linear, -24.0f, 24.0f, 0, false}},
    // 7 PARALLEL
    {{scmode::ScMapKind::Linear, -60.0f, 0.0f, 0, false},
     {scmode::ScMapKind::Log, 1.0f, 20.0f, 0, false},
     {scmode::ScMapKind::Log, 0.1f, 100.0f, 0, false},
     {scmode::ScMapKind::Log, 10.0f, 1000.0f, 0, false},
     {scmode::ScMapKind::Linear, -12.0f, 12.0f, 0, false}},
};

}  // namespace scmode
