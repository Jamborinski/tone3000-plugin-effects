// Display scales for knobs (port of knobScale.ts). Every knob's value is
// normalised 0..1 (APVTS / chain params); a KnobScale maps that to real
// units for the drag readout and the double-click text entry, and back
// again when the user types a value.
#pragma once

#include <juce_core/juce_core.h>

#include <cmath>
#include <functional>
#include <optional>
#include <unordered_map>

#include "Labels.h"
// The Studio Compressor's shared per-mode mapping table: the ONE source of
// truth its wrapper (setParams) AND these mode-aware readouts read (see
// ScModeRanges.h; framework-free, no engine internals).
#include "ScModeRanges.h"
// Stress8Ranges.h; same framework-free contract, feeds the Stress-8 choice-axis
// readouts so the knob labels and the engine share ONE spelling.
#include "Stress8Ranges.h"
// AmpSpringRanges.h; same framework-free contract again, feeds the Amp Spring
// knob readouts (and the detent names) so the faces and the engine share ONE
// spelling of every law.
#include "AmpSpringRanges.h"
// EpTapeRanges.h; same framework-free contract again, feeds the EP Tape knob
// readouts so the faces and the engine share ONE spelling of every law.
#include "EpTapeRanges.h"

namespace t3k::ui {

struct KnobScale {
  // Normalised -> real units (dB, %, ms, ...).
  std::function<double(double)> toDisplay;
  // Real units -> normalised. Caller clamps to the knob's min/max.
  std::function<double(double)> fromDisplay;
  // ---- STORAGE contract: what actually goes into / comes out of the block
  // param, separate from the DISPLAY unit above. A knob can store one unit
  // and show another (tape Heads stores a 0..1 fraction but shows 1..4).
  // Leave these empty --
  // the common case -- and the storage domain IS the display domain, which is
  // correct for every real-unit-stored param (ms/Hz/BPM/ratio/dB) and the
  // identity-stored fraction params. The tile must route its write/read
  // through knobToStored()/knobFromStored(), never toDisplay/fromDisplay.
  std::function<double(double)> toStored;
  std::function<double(double)> fromStored;
  // Full readout string, units included (e.g. "-3.2 dB").
  std::function<juce::String(double)> format;
  // Text-entry prefill (number only, no unit, which is easier to retype).
  std::function<juce::String(double)> editText;
  // Optional number of evenly spaced detents across the knob's 0..1 travel.
  // When set (>=2) the knob clicks between these positions (Knob::Options::steps).
  std::optional<int> steps;
};

// Storage-contract accessors: the value that actually goes into the block
// param (knobToStored) / back out of it (knobFromStored). They fall back to
// the DISPLAY mapping when a scale declares no explicit storage pair, i.e.
// exactly the legacy behaviour (stored unit == shown unit) -- so every knob
// that never needed the split stays bit-identical. The tile's write (onChange)
// and resync (setValue) route through these and must NOT call toDisplay/
// fromDisplay directly: that is the recurring "knob changes sound then snaps
// back" glitch, where a knob with a normalised store but a human-scale display
// (Heads) wrote its display unit (1..4) straight into the 0..1
// param, got it clamped to 1.0, and the next resync snapped the knob to max.
inline double knobToStored(const KnobScale& s, double normalised) {
  return s.toStored ? s.toStored(normalised) : s.toDisplay(normalised);
}
inline double knobFromStored(const KnobScale& s, double stored) {
  return s.fromStored ? s.fromStored(stored) : s.fromDisplay(stored);
}

namespace scales {

inline KnobScale make(std::function<double(double)> toDisplay,
                      std::function<double(double)> fromDisplay, juce::String unit, int decimals) {
  KnobScale s;
  s.toDisplay = toDisplay;
  s.fromDisplay = std::move(fromDisplay);
  s.format = [toDisplay, unit, decimals](double n) {
    return labels::toFixed(toDisplay(n), decimals) + (unit.isNotEmpty() ? " " + unit : juce::String());
  };
  s.editText = [toDisplay, decimals](double n) { return labels::toFixed(toDisplay(n), decimals); };
  return s;
}

// Straight-line map from normalised 0..1 to [min..max] display units.
inline KnobScale linear(double min, double max, juce::String unit = {}, int decimals = 1) {
  return make([=](double n) { return min + n * (max - min); },
              [=](double d) { return (d - min) / (max - min); }, std::move(unit), decimals);
}

// 0..1 -> 0..100 %. Default for knobs that don't declare a scale.
inline const KnobScale& percent() {
  static const KnobScale s = make([](double n) { return n * 100; }, [](double d) { return d / 100; },
                                  "%", 0);
  return s;
}

// Main / per-block gain: normalised 0.5 = unity, full range ±24 dB.
// The STORAGE is the 0..1 normalised value (the display is the ±24 dB
// window); the identity storage contract keeps knobFromStored from falling
// back to fromDisplay (which would map any stored value to ≈0.51 — the
// noon-snap the Volume knob hit, m08349).
inline const KnobScale& gainDb() {
  static const KnobScale s = [] {
    KnobScale k = linear(-24, 24, "dB", 1);
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// A 2-detent on/off toggle (the StudioDelay Taps A-D): the stored value is
// 0/1 (a bool), the knob clicks between Off (0) and On (1), and the readout
// says so (user m02210: the taps are off/on, not a percentage).
inline const KnobScale& onOff() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return n; }, [](double d) { return d; }, "", 0);
    k.toStored = [](double n) { return n >= 0.5 ? 1.0 : 0.0; };
    k.fromStored = [](double d) { return d; };
    k.format = [](double n) { return n >= 0.5 ? "On" : "Off"; };
    k.editText = [](double n) { return n >= 0.5 ? "1" : "0"; };
    k.steps = 2;
    return k;
  }();
  return s;
}

// The Studio Compressor latency-mode cycle: 3 detents (None / Stan / HQ),
// stored 0..2 (LatencyMode). None = the zero-latency path, Stan = the
// near-zero-AA default (Opto output-stage local AA + distortion Local2xStage),
// HQ = the classic oversampled path. Same detent law as imperatorClipMode.
inline const KnobScale& scLatencyMode() {
  static const KnobScale s = [] {
    const int n = 2;
    auto idx = [n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? 0 : (i > n ? n : i);
    };
    const char* names[3] = {"None", "Stan", "HQ"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };
    c.fromStored = [n](double d) { return d / n; };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > n ? names[n] : names[i]);
    };
    c.editText = c.format;
    c.steps = 3;
    return c;
  }();
  return s;
}

// ---- Stress-8 stereo compressor -------------------------------------------
// The continuous faces (input drive, attack, release) store the normalised
// 0..1 face and display the real unit; the storage contract is the identity
// face (same class as gainDb), so the block param and the knob agree exactly.
// The three choice axes are detent cycles whose stored value is the plain int
// index the engine reads; the readout names the choice from the shared
// Stress8Ranges tables so the labels can never drift from the DSP.

// Builds a detent cycle over `count` positions: toStored/fromStored carry the
// stored int (0 .. count-1), the display map is 0 .. count-1, and the readout
// calls nameOf(i). Mirrors the scLatencyMode / studioDelayStyle detent law.
inline KnobScale s8DetentScale(int count, const char* (*nameOf)(int)) {
  const int n = count - 1;
  auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
  KnobScale c;
  c.toDisplay = [n](double v) { return std::lround(v * n); };
  c.fromDisplay = [n](double d) { return d / n; };
  c.toStored = [idx](double v) { return (double)idx(v); };
  c.fromStored = [n](double d) { return d / n; };
  c.format = [nameOf, n](double v) {
    int i = (int)std::lround(v * n);
    return juce::String(nameOf(i < 0 ? 0 : (i > n ? n : i)));
  };
  c.editText = c.format;
  c.steps = count;
  return c;
}

// Gain drive: normalised 0..1, displayed 0 .. +30 dB (identity storage). The
// factory default face is +14 dB (stress8::kS8GainDefaultFace -- the 2026-12
// input redesign; the drive is a normalized operating point -- the engine
// divides the drive's small-signal gain out of the audio path, so the
// defaults render unity). The In (input TRIM) knob (the other input-side
// control) reuses gainDb(): the same -24..+24 dB identity law with 0 dB at
// the centre face.
inline const KnobScale& stress8InputGain() {
  static const KnobScale s = [] {
    KnobScale k = linear(0, 30, "dB", 1);
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Threshold: normalised 0..1, displayed -40 .. 0 dBFS (identity storage;
// 0.55 = the -18 dBFS reference).
inline const KnobScale& stress8Threshold() {
  static const KnobScale s = [] {
    KnobScale k = linear(-40, 0, "dB", 1);
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Attack: normalised 0..1, displayed on the log law 0.05 .. 30 ms.
inline const KnobScale& stress8Attack() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return stress8::s8AttackMs(n); },
                       [](double d) { return d <= 0.05 ? 0.0 : std::log(d / 0.05) / std::log(30.0 / 0.05); },
                       "ms", 2);
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Release: normalised 0..1, displayed on the log law 50 .. 3500 ms.
inline const KnobScale& stress8Release() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return stress8::s8ReleaseMs(n); },
                       [](double d) { return d <= 50.0 ? 0.0 : std::log(d / 50.0) / std::log(3500.0 / 50.0); },
                       "ms", 1);
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Ratio: 8 detents (1:1 .. NUKE), stored as the 0..7 int the engine reads.
inline const KnobScale& stress8Ratio() {
  static const KnobScale s = s8DetentScale(stress8::kS8NumRatios, stress8::s8RatioName);
  return s;
}

// Detector mode: 4 detents (Clean / SC HPF / Band Emph / Both).
inline const KnobScale& stress8DetectorMode() {
  static const KnobScale s = s8DetentScale(stress8::kS8NumDetectorModes, stress8::s8DetectorModeName);
  return s;
}

// Audio-path HPF: the bottom face is Off; any face above it reads the log
// 20..500 Hz law (the Rack Delay "HP 80 Hz" readout style).
inline const KnobScale& stress8Hpf() {
  static const KnobScale s = [] {
    KnobScale k;
    k.toDisplay = [](double n) { return stress8::s8HpfHz(n); };
    k.fromDisplay = [](double d) { return stress8::s8HpfFace(d); };
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    k.format = [](double n) {
      const double hz = stress8::s8HpfHz(n);
      return hz <= 0.0 ? juce::String("Off")
                       : juce::String(hz, 0) + " Hz";
    };
    k.editText = [](double n) {
      const double hz = stress8::s8HpfHz(n);
      return hz <= 0.0 ? juce::String("0") : juce::String(hz, 0);
    };
    return k;
  }();
  return s;
}
// The COLOR and DYNAMICS axes are no longer knob scales: they ride the
// header's two-axis mode selector (the Color column names the 6 colors, the
// Dynamics column the 5 gain-computer laws). The output makeup reuses
// gainDb() (-24..+24 dB, identity storage); the post-EQ knobs reuse the
// Studio Compressor scales (eqGainDb / eqLowFreqHz / eqMidFreqHz /
// eqMidQ / eqHighFreqHz -- the same laws the engine's Stress8Ranges rows
// pin). The stereo Link control left the product (the engine links the
// stereo detector by default).

// ---- Amp Spring (the stereo spring reverb) -------------------------------
// Every continuous face is stored as the normalised 0..1 face (the identity
// storage contract -- the block param IS the face the engine maps through
// AmpSpringRanges.h), so each scale sets an explicit identity storage pair:
// knobToStored/knobFromStored must NOT fall back to the display mapping (the
// recurring "knob changes sound then snaps back" glitch). The display laws
// are the ampspring:: table evaluators themselves -- ONE spelling per concept
// -- and the kind/endpoint asserts below pin the rows these scales assume
// (AmpSpringRanges.h pins the table to the engine; these pin the table to the
// readouts: a kind or endpoint flip that slipped past the engine-side pins
// would silently mis-display here).
static_assert(ampspring::kASDrive.kind == ampspring::ASMapKind::Linear
                  && ampspring::kASDrive.lo == -24.0 && ampspring::kASDrive.hi == 24.0,
              "Amp Spring In law moved (bipolar house convention) -- the In scale reads it");
static_assert(ampspring::kASPredelay.kind == ampspring::ASMapKind::Linear
                  && ampspring::kASPredelay.lo == 0.0 && ampspring::kASPredelay.hi == 40.0,
              "Amp Spring pre-delay law moved -- the Pre scale reads it");
static_assert(ampspring::kASTension.kind == ampspring::ASMapKind::Linear
                  && ampspring::kASDecay.kind == ampspring::ASMapKind::Linear
                  && ampspring::kASExcitation.kind == ampspring::ASMapKind::Linear
                  && ampspring::kASWidth.kind == ampspring::ASMapKind::Linear,
              "Amp Spring 0..10 laws moved -- the unit scales read them");
static_assert(ampspring::kASDucking.kind == ampspring::ASMapKind::Percent
                  && ampspring::kASDucking.lo == 0.0 && ampspring::kASDucking.hi == 100.0,
              "Amp Spring ducking law moved -- the Duck scale reads it");
static_assert(ampspring::kASMid.kind == ampspring::ASMapKind::Linear
                  && ampspring::kASMid.lo == -12.0 && ampspring::kASMid.hi == 12.0,
              "Amp Spring mid law moved -- the Mid scale reads it");
static_assert(ampspring::kASPresence.kind == ampspring::ASMapKind::Linear
                  && ampspring::kASPresence.lo == 0.0 && ampspring::kASPresence.hi == 6.0,
              "Amp Spring presence law moved -- the Pres scale reads it");
static_assert(ampspring::kASVolume.kind == ampspring::ASMapKind::Linear
                  && ampspring::kASVolume.lo == -12.0 && ampspring::kASVolume.hi == 12.0,
              "Amp Spring volume law moved -- the Vol scale reads it");
static_assert(ampspring::kASModRateMaxHz == 8.0 && ampspring::kASModDepthMaxMs == 2.0,
              "Amp Spring modulator laws moved -- the Mod scales read them");

// A face-stored scale whose display is one ampspring:: table law: the block
// param carries the 0..1 face (identity storage), the readout shows real
// units via the table evaluator, and the inverse is the law's analytic
// [lo..hi] inverse.
inline KnobScale ampspringTableScale(double (*toUnit)(double), double lo, double hi,
                                     juce::String unit, int decimals) {
  KnobScale k = make(toUnit, [lo, hi](double d) {
    return d <= lo ? 0.0 : (d - lo) / (hi - lo);
  }, std::move(unit), decimals);
  k.toStored = [](double n) { return n; };
  k.fromStored = [](double d) { return d; };
  return k;
}

// Dwell: -24..+24 dB wet input gain (the house bipolar In convention -- the
// centre face IS 0 dB clean; the factory default). Display name "Dwell"; the
// stored face / key ampSpringDrive never moved.
inline const KnobScale& asDriveDb() {
  static const KnobScale s = ampspringTableScale(&ampspring::asDriveDb, -24.0, 24.0, "dB", 1);
  return s;
}
// Pre-delay: 0..40 ms before the tank engages.
inline const KnobScale& asPredelayMs() {
  static const KnobScale s = ampspringTableScale(&ampspring::asPredelayMs, 0.0, 40.0, "ms", 0);
  return s;
}
// Tension / decay / excitation / width: the four unitless 0..10 faces.
inline const KnobScale& asTension() {
  static const KnobScale s = ampspringTableScale(&ampspring::asTension, 0.0, 10.0, "", 1);
  return s;
}
inline const KnobScale& asDecay() {
  static const KnobScale s = ampspringTableScale(&ampspring::asDecay, 0.0, 10.0, "", 1);
  return s;
}
inline const KnobScale& asExcitation() {
  static const KnobScale s = ampspringTableScale(&ampspring::asExcitation, 0.0, 10.0, "", 1);
  return s;
}
inline const KnobScale& asWidth() {
  static const KnobScale s = ampspringTableScale(&ampspring::asWidth, 0.0, 10.0, "", 1);
  return s;
}
// Ducking depth: 0..100 % (the Duck mix mode's envelope ducking).
inline const KnobScale& asDucking() {
  static const KnobScale s = ampspringTableScale(&ampspring::asDuckingPercent, 0.0, 100.0, "%", 0);
  return s;
}
// Mid: -12..+12 dB midrange bell (800 Hz) on the reverb return; the centre
// face IS 0 dB (the factory-neutral position).
inline const KnobScale& asMidDb() {
  static const KnobScale s = ampspringTableScale(&ampspring::asMidDb, -12.0, 12.0, "dB", 1);
  return s;
}
// Presence: 0..6 dB upper-mid lift on the reverb return.
inline const KnobScale& asPresenceDb() {
  static const KnobScale s = ampspringTableScale(&ampspring::asPresenceDb, 0.0, 6.0, "dB", 1);
  return s;
}
// Volume: -12..+12 dB reverb output, the centre face IS unity.
inline const KnobScale& asVolumeDb() {
  static const KnobScale s = ampspringTableScale(&ampspring::asVolumeDb, -12.0, 12.0, "dB", 1);
  return s;
}
// Mod Rate: the drift/warble LFO rate -- the square-skewed 0..8 Hz law
// (face^2 * kASModRateMaxHz; the SpringReverb spring-drift idiom). The
// bottom face reads "Off" (the LFO is frozen -- no drift).
inline const KnobScale& asModRateHz() {
  static const KnobScale s = [] {
    KnobScale k;
    k.toDisplay = [](double n) { return ampspring::asModRateHz(n); };
    k.fromDisplay = [](double d) {
      if (d <= 0.0) return 0.0;
      const double f = std::sqrt(d / ampspring::kASModRateMaxHz);
      return f > 1.0 ? 1.0 : f;
    };
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    k.format = [](double n) {
      const double hz = ampspring::asModRateHz(n);
      return hz <= 0.0 ? juce::String("Off") : juce::String(hz, 2) + " Hz";
    };
    k.editText = [](double n) {
      const double hz = ampspring::asModRateHz(n);
      return hz <= 0.0 ? juce::String("0") : juce::String(hz, 2);
    };
    return k;
  }();
  return s;
}
// Mod Depth: the drift travel -- the linear 0..2 ms law (face *
// kASModDepthMaxMs; the house few-ms spring range). 0 = no mod.
inline const KnobScale& asModDepthMs() {
  static const KnobScale s = ampspringTableScale(&ampspring::asModDepthMs, 0.0,
                                                 ampspring::kASModDepthMaxMs, "ms", 2);
  return s;
}

// ---- EP Tape (the stereo tape echo) ---------------------------------------
// The same identity-storage contract as Amp Spring: every continuous face is
// stored as the normalised 0..1 face (the block param IS the face the engine
// maps through EpTapeRanges.h), so each scale sets an explicit identity
// storage pair -- knobToStored/knobFromStored must NOT fall back to the
// display mapping. The display laws are the eptape:: table evaluators
// themselves -- ONE spelling per concept -- and the kind/endpoint asserts
// below pin the rows these scales assume (EpTapeRanges.h pins the table to
// the engine; these pin the table to the readouts: a kind or endpoint flip
// that slipped past the engine-side pins would silently mis-display here).
static_assert(eptape::kEpDelay.kind == eptape::EpMapKind::Linear
                  && eptape::kEpDelay.lo == 10.0 && eptape::kEpDelay.hi == 1500.0,
              "EP Tape delay law moved -- the Time scale reads it");
static_assert(eptape::kEpSustain.kind == eptape::EpMapKind::Linear
                  && eptape::kEpSustain.lo == 0.0 && eptape::kEpSustain.hi == 10.0,
              "EP Tape sustain law moved -- the Sust scale reads it");
static_assert(eptape::kEpRecord.kind == eptape::EpMapKind::Linear
                  && eptape::kEpRecord.lo == 0.0 && eptape::kEpRecord.hi == 1.0,
              "EP Tape record law moved -- the Rec scale reads it");
static_assert(eptape::kEpVolume.kind == eptape::EpMapKind::Linear
                  && eptape::kEpVolume.lo == 0.0 && eptape::kEpVolume.hi == 1.0,
              "EP Tape echo-volume law moved -- the Vol scale reads it");
static_assert(eptape::kEpBass.kind == eptape::EpMapKind::Linear
                  && eptape::kEpBass.lo == -15.0 && eptape::kEpBass.hi == 15.0,
              "EP Tape bass law moved -- the Bass scale reads it");
static_assert(eptape::kEpTreble.kind == eptape::EpMapKind::Linear
                  && eptape::kEpTreble.lo == -15.0 && eptape::kEpTreble.hi == 15.0,
              "EP Tape treble law moved -- the Treb scale reads it");
static_assert(eptape::kEpVarispeed.kind == eptape::EpMapKind::Linear
                  && eptape::kEpVarispeed.lo == 3.0 && eptape::kEpVarispeed.hi == 15.0,
              "EP Tape varispeed law moved -- the Speed scale reads it");
static_assert(eptape::kEpNoise.kind == eptape::EpMapKind::Percent
                  && eptape::kEpNoise.lo == 0.0 && eptape::kEpNoise.hi == 100.0,
              "EP Tape noise law moved -- the Noise scale reads it");
static_assert(eptape::kEpDucking.kind == eptape::EpMapKind::Percent
                  && eptape::kEpDucking.lo == 0.0 && eptape::kEpDucking.hi == 100.0,
              "EP Tape ducking law moved -- the Duck scale reads it");
static_assert(eptape::kEpAge.kind == eptape::EpMapKind::Percent
                  && eptape::kEpAge.lo == 0.0 && eptape::kEpAge.hi == 100.0,
              "EP Tape age law moved -- the Age scale reads it");
static_assert(eptape::kEpIn.kind == eptape::EpMapKind::Linear
                  && eptape::kEpIn.lo == -48.0 && eptape::kEpIn.hi == 48.0,
              "EP Tape In law moved (bipolar house convention) -- the In scale reads it");
static_assert(eptape::kEpOut.kind == eptape::EpMapKind::Linear
                  && eptape::kEpOut.lo == -48.0 && eptape::kEpOut.hi == 48.0,
              "EP Tape Out law moved (bipolar house convention) -- the Out Trim scale reads it");
static_assert(eptape::kEpMix.kind == eptape::EpMapKind::Percent
                  && eptape::kEpMix.lo == 0.0 && eptape::kEpMix.hi == 100.0,
              "EP Tape mix law moved -- the Int Mix scale reads it");
static_assert(eptape::kEpMid.kind == eptape::EpMapKind::Linear
                  && eptape::kEpMid.lo == -12.0 && eptape::kEpMid.hi == 12.0,
              "EP Tape mid law moved -- the Mid scale reads it");
static_assert(eptape::kEpWow.kind == eptape::EpMapKind::Percent
                  && eptape::kEpWow.lo == 0.0 && eptape::kEpWow.hi == 100.0,
              "EP Tape wow law moved -- the Wow scale reads it");
static_assert(eptape::kEpFlutter.kind == eptape::EpMapKind::Percent
                  && eptape::kEpFlutter.lo == 0.0 && eptape::kEpFlutter.hi == 100.0,
              "EP Tape flutter law moved -- the Flutter scale reads it");
static_assert(eptape::kEpNumModes == 10 && eptape::kEpNumPreampTypes == 9,
              "EP Tape mode axes moved -- the tile header + the strip's mode menu read them");

// A face-stored scale whose display is one eptape:: table law: the block
// param carries the 0..1 face (identity storage), the readout shows real
// units via the table evaluator, and the inverse is the law's analytic
// [lo..hi] inverse. The ampspringTableScale twin (same shape, same contract).
inline KnobScale eptapeTableScale(double (*toUnit)(double), double lo, double hi,
                                   juce::String unit, int decimals) {
  KnobScale k = make(toUnit, [lo, hi](double d) {
    return d <= lo ? 0.0 : (d - lo) / (hi - lo);
  }, std::move(unit), decimals);
  k.toStored = [](double n) { return n; };
  k.fromStored = [](double d) { return d; };
  return k;
}

// A face-stored scale for the 0..1 laws that read as percentages (the record
// level + the echo volume): the display multiplies the law by 100, the
// inverse divides; storage stays the 0..1 face.
inline KnobScale eptapePercentScale(double (*toUnit)(double)) {
  KnobScale k = make([toUnit](double n) { return toUnit(n) * 100.0; },
                     [](double d) { return d / 100.0; }, "%", 0);
  k.toStored = [](double n) { return n; };
  k.fromStored = [](double d) { return d; };
  return k;
}

// Time: the echo delay, 10..1500 ms (the RackDelay time-span precedent; the
// factory 270 ms sits at face 260/1490).
inline const KnobScale& epDelayMs() {
  static const KnobScale s = eptapeTableScale(&eptape::epDelayMs, 10.0, 1500.0, "ms", 0);
  return s;
}
// Feedback: the tape-echo feedback control. STORES the 0..1 face (identity --
// the engine law eptape::epSustain maps the face to 0..10 units, self-
// oscillation near 5), DISPLAYS 0-100 % like the other effects' feedback
// controls (the bbdDelayFeedback convention: the block param IS the face, the
// readout is the percentage). The 2026-12 UI tweak wave renamed the knob
// Sustain -> Feedback (display-only; the epTapeSustain param key and the
// 0..10 engine law never move).
inline const KnobScale& epSustain() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// EP Tape mode DISPLAY name (the UI layer only -- the engine's epModeName and
// the persisted mode ints are the save contract and never move): mode 1 renders
// as "Preamp" (the display rename of the engine's "Off" slot). SoundOnSound is
// hidden from the mode selectors (tile combo + strip menu), but a legacy project
// saved in it still loads -- the mode line shows its stored name honestly.
inline juce::String epTapeModeDisplayName(int m) {
  if (m == 1) return juce::String("Preamp");
  return juce::String(eptape::epModeName(m));
}
// Rec: the record level 0..100 % (100 % = unity record gain; the factory
// -3 dB point sits at face 0.707).
inline const KnobScale& epRecord() {
  static const KnobScale s = eptapePercentScale(&eptape::epRecordLevel);
  return s;
}
// Vol: the echo volume (the wet-return scalar), 0..100 %.
inline const KnobScale& epEchoVolume() {
  static const KnobScale s = eptapePercentScale(&eptape::epEchoVolume);
  return s;
}
// Bass / Treb: the echo tone bank, -15..+15 dB shelves; the centre face IS
// 0 dB (the factory-neutral position).
inline const KnobScale& epBassDb() {
  static const KnobScale s = eptapeTableScale(&eptape::epBassDb, -15.0, 15.0, "dB", 1);
  return s;
}
inline const KnobScale& epTrebleDb() {
  static const KnobScale s = eptapeTableScale(&eptape::epTrebleDb, -15.0, 15.0, "dB", 1);
  return s;
}
// Mid: the tone bank's midrange peaking bell, -12..+12 dB; the centre face
// IS 0 dB = flat/transparent (the 2026-12 8+8 wave added it between the
// shelves).
inline const KnobScale& epMidDb() {
  static const KnobScale s = eptapeTableScale(&eptape::epMidDb, -12.0, 12.0, "dB", 1);
  return s;
}
// Wow / Flutter: the two 0..100 % transport-depth faces (the WOW knob scales
// the wear wobble law's depth; the FLUTTER knob drives the fast irregular
// read-path shimmer -- 0 % = off).
inline const KnobScale& epWow() {
  static const KnobScale s = eptapeTableScale(&eptape::epWowPercent, 0.0, 100.0, "%", 0);
  return s;
}
inline const KnobScale& epFlutter() {
  static const KnobScale s = eptapeTableScale(&eptape::epFlutterPercent, 0.0, 100.0, "%", 0);
  return s;
}
// Speed: the tape speed, 3..15 IPS (the factory 6.2 IPS sits at face
// 0.2667; the read-rate offset is measured against the same reference).
inline const KnobScale& epVarispeedIps() {
  static const KnobScale s = eptapeTableScale(&eptape::epVarispeedIps, 3.0, 15.0, "ips", 1);
  return s;
}
// Noise / Duck / Age: the three 0..100 % faces (the noise/hum bed, the
// ducking depth, the tape age -- 100 % = freshly aligned, 0 % = worn).
inline const KnobScale& epNoise() {
  static const KnobScale s = eptapeTableScale(&eptape::epNoisePercent, 0.0, 100.0, "%", 0);
  return s;
}
inline const KnobScale& epDucking() {
  static const KnobScale s = eptapeTableScale(&eptape::epDuckingPercent, 0.0, 100.0, "%", 0);
  return s;
}
inline const KnobScale& epAge() {
  static const KnobScale s = eptapeTableScale(&eptape::epAgePercent, 0.0, 100.0, "%", 0);
  return s;
}
// In / Out Trim: the engine's own trims, -48..+48 dB; the centre face IS
// 0 dB. (The tile face carries the generic Out rail instead -- these two
// ride the node strip; see EffectParams' eptape arm.)
inline const KnobScale& epInDb() {
  static const KnobScale s = eptapeTableScale(&eptape::epInDb, -48.0, 48.0, "dB", 1);
  return s;
}
inline const KnobScale& epOutDb() {
  static const KnobScale s = eptapeTableScale(&eptape::epOutDb, -48.0, 48.0, "dB", 1);
  return s;
}
// Int Mix: the engine's internal wet/dry balance, 0..100 % (the block-level
// Mix is separate surrounding machinery -- the two never replace each other).
inline const KnobScale& epMix() {
  static const KnobScale s = eptapeTableScale(&eptape::epMixPercent, 0.0, 100.0, "%", 0);
  return s;
}
// Preamp HPF: the bottom face is Off; any face above it reads the log
// 20..800 Hz law (the stress-8 HPF readout style).
inline const KnobScale& asHpf() {
  static const KnobScale s = [] {
    KnobScale k;
    k.toDisplay = [](double n) { return ampspring::asHpfHz(n); };
    k.fromDisplay = [](double d) { return ampspring::asHpfFace(d); };
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    k.format = [](double n) {
      const double hz = ampspring::asHpfHz(n);
      return hz <= 0.0 ? juce::String("Off") : juce::String(hz, 0) + " Hz";
    };
    k.editText = [](double n) {
      const double hz = ampspring::asHpfHz(n);
      return hz <= 0.0 ? juce::String("0") : juce::String(hz, 0);
    };
    return k;
  }();
  return s;
}
// Preamp LPF: the TOP face is Off; any face below it reads the log
// 300..18000 Hz law (kHz readout above 1 kHz, the lowCutHz style).
inline const KnobScale& asLpf() {
  static const KnobScale s = [] {
    KnobScale k;
    k.toDisplay = [](double n) { return ampspring::asLpfHz(n); };
    k.fromDisplay = [](double d) { return ampspring::asLpfFace(d); };
    k.toStored = [](double n) { return n; };
    k.fromStored = [](double d) { return d; };
    k.format = [](double n) {
      const double hz = ampspring::asLpfHz(n);
      if (hz <= 0.0) return juce::String("Off");
      return hz >= 1000.0 ? juce::String(hz / 1000.0, 1) + " kHz"
                          : juce::String(hz, 0) + " Hz";
    };
    k.editText = [](double n) {
      const double hz = ampspring::asLpfHz(n);
      return hz <= 0.0 ? juce::String("0") : juce::String(hz, 0);
    };
    return k;
  }();
  return s;
}
// The TANK (six tank models) and MIX (Pre / Verb / Duck) axes are not
// knob scales: they ride the header's two-axis mode selector (the Tank column
// names the 6 models, the Mix column the 3 wet-path topologies), read from
// the same ampspring::asModelName / asMixModeName tables.

// The StudioDelay STYLE: 3 detents (Single / Stereo / MS), stored as the
// 0/1/2 int the engine reads. The knob clicks between the three + the readout
// says the name (user m02421: snap to the 3 styles + show the name, not a %).
inline const KnobScale& studioDelayStyle() {
  static const KnobScale s = [] {
    // The FIVE reference delay styles (user m02502: not just Single/Stereo):
    // Single (same L/R + Spread), Dual (separate DELAY L/R), Ratio (R = L *
    // ratio), PingPong (L->R->L cross feedback), Quad (multi-head tape, Taps).
    const int n = 4;  // 5 detents -> normalised 0, .25, .5, .75, 1
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    const char* names[5] = {"Single", "Dual", "Ratio", "PingPong", "Quad"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };  // 0..4
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };  // 0..4 (the stored int)
    c.fromStored = [n](double d) { return d / n; };  // 0..4 -> knob 0..1
    // v here is the KNOB position (0..1), not the stored int -- map it to the
    // 0..4 detent first (user m02654: only Single/Dual ever showed because
    // lround(0..1) is only 0/1).
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > 4 ? names[4] : names[i]);
    };
    c.editText = c.format;
    c.steps = 5;  // the knob clicks between the five
    return c;
  }();
  return s;
}

// NAM Amp tone-stack pots (Bass/Mid/Treb): the selected circuit's control
// positions, stored 0..10 (mapped to 0..1 in the DSP). Stored domain ==
// display domain, so the plain linear map is the whole contract.
inline const KnobScale& tonePot() {
  static const KnobScale s = linear(0, 10, "", 1);
  return s;
}

// NAM Amp Low Cut (high-pass, user m01989/m02417): 0..1 knob position.
// Deadzone 0..2% snaps to "Off" + bypasses the filter. Active sweep 2..100%
// maps log to 20..300 Hz (~107 Hz at 12 o'clock). The storage is the 0..1 knob
// position (the DSP maps it to Hz); the identity storage contract keeps
// knobFromStored from falling back to the Hz display.
inline const KnobScale& lowCutHz() {
  static const KnobScale s = [] {
    const double lo = 20.0, ratio = 300.0 / 20.0;  // 15
    const double dz = 0.02;  // deadzone: 0..2% -> Off
    auto toFreq = [lo, ratio, dz](double n) {
      const double t = juce::jlimit(0.0, 1.0, (n - dz) / (1.0 - dz));
      return lo * std::pow(ratio, t);
    };
    auto fromFreq = [lo, ratio, dz](double f) {
      const double t = std::log(f / lo) / std::log(ratio);
      return dz + t * (1.0 - dz);
    };
    KnobScale k;
    k.toDisplay = toFreq;
    k.fromDisplay = fromFreq;
    k.toStored = [](double n) { return n; };  // store the 0..1 knob position
    k.fromStored = [](double d) { return d; };
    k.format = [toFreq, dz](double n) -> juce::String {
      if (n <= dz) return juce::String("Off");
      const double f = toFreq(n);
      return f < 1000.0 ? (juce::String(f, 0) + " Hz")
                        : (juce::String(f / 1000.0, 2) + " kHz");
    };
    k.editText = [toFreq, dz](double n) {
      if (n <= dz) return juce::String("0");
      return juce::String(toFreq(n), 0);
    };
    return k;
  }();
  return s;
}

// NAM Amp High Cut (low-pass, user m01989/m02417): 0..1 knob position.
// Active sweep 0..98% maps log to 2k..20k Hz (~6.5 kHz at 12 o'clock),
// oriented so turning clockwise raises the cutoff (brighter). Deadzone
// 98..100% snaps to "Off" + bypasses the filter. Same identity storage
// contract as lowCutHz().
inline const KnobScale& highCutHz() {
  static const KnobScale s = [] {
    const double lo = 2000.0, ratio = 20000.0 / 2000.0;  // 10
    const double dz = 0.98;  // deadzone: 98..100% -> Off
    auto toFreq = [lo, ratio, dz](double n) {
      const double t = juce::jlimit(0.0, 1.0, n / dz);
      return lo * std::pow(ratio, t);
    };
    auto fromFreq = [lo, ratio, dz](double f) {
      const double t = std::log(f / lo) / std::log(ratio);
      return t * dz;
    };
    KnobScale k;
    k.toDisplay = toFreq;
    k.fromDisplay = fromFreq;
    k.toStored = [](double n) { return n; };  // store the 0..1 knob position
    k.fromStored = [](double d) { return d; };
    k.format = [toFreq, dz](double n) -> juce::String {
      if (n >= dz) return juce::String("Off");
      const double f = toFreq(n);
      return f < 1000.0 ? (juce::String(f, 0) + " Hz")
                        : (juce::String(f / 1000.0, 2) + " kHz");
    };
    k.editText = [toFreq](double n) { return juce::String(toFreq(n), 0); };
    return k;
  }();
  return s;
}

// Stereo balance trim: 0.5 = centred, ±12 dB per channel at the ends.
inline const KnobScale& balanceDb() {
  static const KnobScale s = linear(-12, 12, "dB", 1);
  return s;
}

// Gate threshold: normalised spans -100..0 dB.
inline const KnobScale& gateDb() {
  static const KnobScale s = linear(-100, 0, "dB", 0);
  return s;
}

// Gate deck. These mirror the APVTS ranges in Processor.cpp (the parameters
// are stored in real units): release is a log map over 5-500 ms so the
// tight end has resolution, hold and range are linear.
inline const KnobScale& gateReleaseMs() {
  static const KnobScale s = make([](double n) { return 5.0 * std::pow(100.0, n); },
                                  [](double d) { return std::log(d / 5.0) / std::log(100.0); },
                                  "ms", 0);
  return s;
}
inline const KnobScale& gateHoldMs() {
  static const KnobScale s = linear(0, 200, "ms", 0);
  return s;
}
// Depth of the closed gate as positive attenuation, so clockwise gates
// harder (80 dB is effectively silence, and the default).
inline const KnobScale& gateRangeDb() {
  static const KnobScale s = linear(20, 80, "dB", 0);
  return s;
}

// Pitch shift: bipolar semitones, centre = 0, ±24. The parameter is
// continuous; with the deck's STEP on the knob detents to whole semitones
// and the readout shows them whole ("+3 st"), with STEP off it sweeps and
// reads to a tenth ("+2.5 st"). The sign is spelled out so "+3 st" and
// "-3 st" can't be confused at a glance.
inline const KnobScale& semitones() {
  static const KnobScale s = [] {
    KnobScale c;
    const auto st = [](double n) { return -24 + n * 48; };
    const auto text = [st](double n) {
      const double v = st(n);
      const double whole = std::round(v);
      const bool isWhole = std::abs(v - whole) < 0.05;
      const juce::String digits = isWhole ? juce::String(static_cast<int>(whole)) : labels::toFixed(v, 1);
      return ((isWhole ? whole : v) > 0 ? "+" : "") + digits;
    };
    c.toDisplay = st;
    c.fromDisplay = [](double d) { return (d + 24) / 48; };
    c.format = [text](double n) { return text(n) + " st"; };
    c.editText = [text](double n) { return text(n).trimCharactersAtStart("+"); };
    return c;
  }();
  return s;
}

// Pitch deck. The tonality limit rides a log map whose top end reads
// "Off" (a pure shift; the processor treats the end value the same way);
// the buffer is the four detents in PitchShift.h (20 / 30 / 40 / 60 ms),
// read out as the buffer size itself. (The latency each reports to the
// host, 11 / 16 / 21 / 31 ms, is the help text's business.)
inline const KnobScale& tonalityHz() {
  static const KnobScale s = [] {
    KnobScale c;
    const auto hz = [](double n) { return 1000.0 * std::pow(20.0, n); };
    c.toDisplay = hz;
    c.fromDisplay = [](double d) { return std::log(d / 1000.0) / std::log(20.0); };
    c.format = [hz](double n) {
      if (n >= 1.0 - 1e-6) return juce::String("Off");
      return labels::toFixed(hz(n) / 1000.0, 1) + " kHz";
    };
    c.editText = [hz](double n) { return juce::String(juce::roundToInt(hz(n))); };
    return c;
  }();
  return s;
}
inline const KnobScale& bufferMs() {
  static const KnobScale s = [] {
    KnobScale c;
    static constexpr int kMs[] = {20, 30, 40, 60};  // static: the lambdas index it without a capture
    const auto index = [](double n) { return juce::jlimit(0, 3, juce::roundToInt(n * 3)); };
    c.toDisplay = [index](double n) { return kMs[index(n)]; };
    // Snaps typed values to the nearest detent.
    c.fromDisplay = [](double d) { return d < 25 ? 0.0 : d < 35 ? 1.0 / 3 : d < 50 ? 2.0 / 3 : 1.0; };
    c.format = [index](double n) { return juce::String(kMs[index(n)]) + " ms"; };
    c.editText = [index](double n) { return juce::String(kMs[index(n)]); };
    return c;
  }();
  return s;
}

// Faceplate tone stack knobs: 0..10, 5 = flat.
inline const KnobScale& tone() {
  static const KnobScale s = linear(0, 10, {}, 1);
  return s;
}

// Bipolar one-sided delay: centre = 0 ms, ends reach ±maxMs. Display shows
// the magnitude plus the delayed side ("15.0 ms R").
inline KnobScale sidedMs(double maxMs) {
  const double span = 2 * maxMs;
  KnobScale s;
  s.toDisplay = [span](double n) { return (n - 0.5) * span; };
  s.fromDisplay = [span](double d) { return 0.5 + d / span; };
  s.format = [span](double n) {
    const double ms = (n - 0.5) * span;
    if (std::abs(ms) < 0.05) return juce::String("0 ms");
    return labels::toFixed(std::abs(ms), 1) + " ms " + (ms < 0 ? "L" : "R");
  };
  s.editText = [span](double n) { return labels::toFixed((n - 0.5) * span, 1); };
  return s;
}

// Offset (bipolar), shared by the mono-mode Spread lag and the stereo-mode
// Align delay: centre = 0 ms, ends reach 24 ms toward L or R.
inline const KnobScale& offsetMs() {
  static const KnobScale s = sidedMs(24);
  return s;
}

// Deck crossover cutoff: log map over 32.5-520 Hz, centre = 130 Hz.
inline const KnobScale& crossoverHz() {
  static const KnobScale s = [] {
    KnobScale c;
    const auto hz = [](double n) { return 32.5 * std::pow(16.0, n); };
    c.toDisplay = hz;
    c.fromDisplay = [](double d) { return std::log(d / 32.5) / std::log(16.0); };
    c.format = [hz](double n) { return juce::String(juce::roundToInt(hz(n))) + " Hz"; };
    c.editText = [hz](double n) { return juce::String(juce::roundToInt(hz(n))); };
    return c;
  }();
  return s;
}

// Chain pan halves. The left knob covers normalised 0..0.5 (hard left ..
// centre), the right 0.5..1 (centre .. hard right). Display is the pan
// amount toward the side, 100 = hard, 0 = centre.
inline const KnobScale& pan(bool left) {
  static const auto make = [](bool l) {
    KnobScale s;
    const auto toDisplay = [l](double n) { return l ? (0.5 - n) * 200 : (n - 0.5) * 200; };
    s.toDisplay = toDisplay;
    s.fromDisplay = [l](double d) { return l ? 0.5 - d / 200 : 0.5 + d / 200; };
    s.format = [toDisplay, l](double n) {
      const int amount = juce::roundToInt(toDisplay(n));
      return amount == 0 ? juce::String("C") : juce::String(amount) + (l ? "L" : "R");
    };
    s.editText = [toDisplay](double n) { return juce::String(juce::roundToInt(toDisplay(n))); };
    return s;
  };
  static const KnobScale leftScale = make(true), rightScale = make(false);
  return left ? leftScale : rightScale;
}

// Built-in effect knobs (Delay / Chorus). The chain stores each in real units
// (ms / Hz / fraction); toDisplay() maps the knob's normalised 0..1 onto those
// stored units (the tile writes toDisplay(v) straight to the param) and
// format()/editText() render the same numbers for the readout / type-in.
inline const KnobScale& delayTimeMs() {
  static const KnobScale s = linear(5.0, 1000.0, "ms", 0);
  return s;
}
inline const KnobScale& chorusRateHz() {
  static const KnobScale s = linear(0.05, 5.0, "Hz", 2);
  return s;
}
inline const KnobScale& chorusDepthMs() {
  static const KnobScale s = linear(0.0, 5.0, "ms", 2);
  return s;
}
// Mod mode's unique RATE (delayRateHz): the wobble SPEED, stored real Hz
// (0.5 = super-slow drift .. 30 = fast flutter). Log face so the classic
// 5 Hz (Delay::kModWobbleHz / kRateDefaultHz) sits just right of centre;
// the display domain IS the stored domain (a real-unit store, the
// delayTimeMs/chorusRateHz class), so no toStored/fromStored override is
// needed and the 5 Hz default keeps Mod mode bit-identical to the pre-Rate
// law.
inline const KnobScale& modRateHz() {
  static const KnobScale s = make(
      [](double n) { return 0.5 * std::pow(60.0, juce::jlimit(0.0, 1.0, n)); },
      [](double d) { return std::log(std::max(d, 0.5) / 0.5) / std::log(60.0); }, "Hz", 1);
  return s;
}
// Delay feedback: stored as a 0..0.9 fraction, shown as a 0..90% percentage.
inline const KnobScale& delayFeedback() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n * 0.9; };
    c.fromDisplay = [](double d) { return d / 0.9; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 90.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 90.0)); };
    return c;
  }();
  return s;
}
// Studio Delay density: stored 0..4 (the engine's continuous wide/mod-depth
// axis), shown 0..100% like the original's Density knob. The engine scales the
// diffusion + mod depth continuously -- it is NOT a 5-step discrete select.
inline const KnobScale& studioDelayDensity() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return 4.0 * juce::jlimit(0.0, 1.0, n); };
    c.fromDisplay = [](double d) { return juce::jlimit(0.0, 1.0, d / 4.0); };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// Delay damping: stored as a 0..1 fraction (0 = bright, 1 = dark), shown 0..100%.
inline const KnobScale& delayDamping() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// Chorus tone: stored as REAL dB under the storage contract (-18 dark ..
// 0 flat .. +18 bright, like the Compressor's own tone); shown on the
// uniform +-18 dB face. Left half is a low-pass on the wet copy (1.2 kHz
// corner -> transparent at noon); right half a high shelf up to +12 dB.
inline const KnobScale& chorusTone() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return (juce::jlimit(0.0, 1.0, n) - 0.5) * 36.0; };  // -18..+18 uniform
    c.fromDisplay = [](double d) { return 0.5 + juce::jlimit(-18.0, 18.0, d) / 36.0; };
    c.format = [](double n) {
      const int d = juce::roundToInt((n - 0.5) * 36.0);
      return (d > 0 ? juce::String("+") : juce::String()) + juce::String(d) + " dB";
    };
    c.editText = [](double n) {
      const int d = juce::roundToInt((n - 0.5) * 36.0);
      return (d > 0 ? juce::String("+") : juce::String()) + juce::String(d);
    };
    return c;
  }();
  return s;
}
// Chorus spread: stored as a 0..1 fraction (0 = mono, 1 = wide), shown 0..100%.
inline const KnobScale& chorusSpread() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// Chorus LFO shape: the same 5 detents / waveform set as the tremolo LFO,
// so "Shape" means the same thing on both tiles.
inline const KnobScale& chorusWave() {
  static const char* const names[5] = {"Sine", "Triangle", "Saw", "Saw (Down)", "Square"};
  static const KnobScale s = [] {
    const int n = 4;  // 5 detents -> normalised 0, 1/4, 1/2, 3/4, 1
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::round(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = n + 1;  // 5 detents -> the knob clicks between them
    return c;
  }();
  return s;
}

// Sync-mode tempo: 60..240 BPM (a quarter note at 60 BPM lands on the 1000 ms
// max, so every subdivision fits at every tempo).
inline const KnobScale& delayBpm() {
  static const KnobScale s = linear(60.0, 240.0, "BPM", 0);
  return s;
}
// Sync-mode Time knob: nine fixed note values, fastest -> slowest (16th
// Triplet .. Whole). The knob detents to the 9 steps and the readout shows
// the note name; the index maps to Delay::noteDurationMs() on the chain side.
inline const KnobScale& subdivision() {
  static const char* const names[9] = {"1/16T", "1/16", "1/8T", "D8", "1/8", "1/4T", "1/4", "1/2", "1/1"};
  static const KnobScale s = [] {
    const int n = 8;  // 9 detents -> normalised positions 0, 1/8 .. 8/8
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::round(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = n + 1;  // 9 detents -> the knob clicks between them
    return c;
  }();
  return s;
}


// Tremolo: LFO rate (Hz), modulation depth (0..1), and the LFO shape
// (Sine/Triangle, a 2-step detented knob).
inline const KnobScale& tremoloRate() {
  static const KnobScale s = linear(0.1, 10.0, "Hz", 2);
  return s;
}
inline const KnobScale& tremoloDepth() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double d) { return juce::String(juce::roundToInt(d * 100.0)); };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
inline const KnobScale& tremoloLfo() {
  static const char* const names[5] = {"Sine", "Triangle", "Saw", "Saw (Down)", "Square"};
  static const KnobScale s = [] {
    const int n = 4;  // 5 detents -> normalised 0, 1/4, 1/2, 3/4, 1
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::round(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = n + 1;  // 5 detents -> the knob clicks between them
    return c;
  }();
  return s;
}

// Amp Tremolo (see effects/amptremolo/AmpTremolo.h). All faces store REAL
// units (style int, Hz, 0..1, dB) -- the same real-unit-store class as
// modRateHz()/chorusTone(), so no toStored/fromStored overrides are needed.
// ampTremoloStyle no longer rides a knob face (Style left paramsFor for the
// node strip's mode line + menu, the bbdChorus pattern); the scale survives
// as the single source of the three style NAMES -- NodeView's modeTable entry
// and modeLine format through it (the imperatorClipMode precedent: a detent
// face consumed by the strip header, not a knob).
inline const KnobScale& ampTremoloStyle() {
  // Display names are the tremolo TYPE names (optical bulb/LDR, bias-vary,
  // harmonic dual-band); the stored indices keep the historical amp-era order
  // (0 = Blackface/optical, 1 = Tweed/bias, 2 = Brownface/harmonic).
  static const char* const names[3] = {"Optical", "Bias", "Harmonic"};
  static const KnobScale s = [] {
    const int n = 2;  // 3 detents -> normalised 0, 1/2, 1
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::round(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = n + 1;  // 3 detents -> the knob clicks between them
    return c;
  }();
  return s;
}
// Rate: log map over 0.5..12 Hz (ratio 24) so the slow end keeps resolution;
// stored real Hz, like modRateHz().
inline const KnobScale& ampTremoloRate() {
  static const KnobScale s = make(
      [](double n) { return 0.5 * std::pow(24.0, juce::jlimit(0.0, 1.0, n)); },
      [](double d) { return std::log(std::max(d, 0.5) / 0.5) / std::log(24.0); }, "Hz", 1);
  return s;
}
inline const KnobScale& ampTremoloDepth() {
  // Same percent face as tremoloDepth(): stored 0..1, shown as %.
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double d) { return juce::String(juce::roundToInt(d * 100.0)); };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// Makeup gain: the knob face is the NORMALISED 0..1 position (Knob.h law);
// the stored unit is REAL dB -24..+24 -- the same window as In/Out
// (AmpTremolo::kMinGainDb/kMaxGainDb), chorusTone() class: 0 dB at centre,
// signed display. (The old -12/12 face mapping treated the 0..1 knob as a
// bipolar -1..+1 face -- the readout was squashed to "+0/+1 dB" and could
// never go negative.)
inline const KnobScale& ampTremoloGain() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return (juce::jlimit(0.0, 1.0, n) - 0.5) * 48.0; };  // -24..+24 dB
    c.fromDisplay = [](double d) { return 0.5 + juce::jlimit(-24.0, 24.0, d) / 48.0; };
    c.format = [](double n) {
      const int d = juce::roundToInt((juce::jlimit(0.0, 1.0, n) - 0.5) * 48.0);
      return (d > 0 ? juce::String("+") : juce::String()) + juce::String(d) + " dB";
    };
    c.editText = [](double n) {
      const int d = juce::roundToInt((juce::jlimit(0.0, 1.0, n) - 0.5) * 48.0);
      return (d > 0 ? juce::String("+") : juce::String()) + juce::String(d);
    };
    return c;
  }();
  return s;
}

// Compressor (see Compressor.h). In/Out/Mix are the block-level gains (the
// existing gainDb()/percent() scales); these are the compressor-specific knobs.

// Ratio: detented to the classic compression ratios, shown as "x:1".
inline const KnobScale& compRatio() {
  static const double steps[9] = {1.0, 2.0, 4.0, 6.0, 8.0, 10.0, 12.0, 16.0, 20.0};
  static const KnobScale s = [] {
    const int n = 8;  // 9 detents -> normalised positions 0, 1/8 .. 8/8
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [idx](double v) { return steps[idx(v)]; };
    c.fromDisplay = [n](double d) {
      int best = 0; double bestDiff = 1e9;
      for (int i = 0; i < 9; ++i) {
        const double diff = std::fabs(steps[i] - d);
        if (diff < bestDiff) { bestDiff = diff; best = i; }
      }
      return best / (double)n;
    };
    c.format = [idx](double v) { return juce::String(juce::roundToInt(steps[idx(v)])) + ":1"; };
    c.editText = [idx](double v) { return juce::String(juce::roundToInt(steps[idx(v)])); };
    c.steps = n + 1;  // 9 detents -> the knob clicks between them
    return c;
  }();
  return s;
}
// Attack: log over 0.1..500 ms so the fast end has resolution.
inline const KnobScale& compAttack() {
  static const KnobScale s = make([](double n) { return 0.1 * std::pow(5000.0, n); },
                                  [](double d) { return std::log(d / 0.1) / std::log(5000.0); }, "ms", 1);
  return s;
}
// Release: log over 20..2000 ms.
inline const KnobScale& compRelease() {
  static const KnobScale s = make([](double n) { return 20.0 * std::pow(100.0, n); },
                                  [](double d) { return std::log(d / 20.0) / std::log(100.0); }, "ms", 0);
  return s;
}
// Vari-Mu release: the SAME knob geometry and chain value as compRelease
// (the 20-2000 ms "position"), but the readout/text-entry speak the vari-mu release
// ladder that Compressor::recalc() applies in Vari-Mu mode -- full travel maps
// to 0.04 -> 25 s (tau = 0.04*(25/0.04)^p, p = (ms/1000 - 0.02)/1.98, the
// knob halfway maps to exactly 1.0 s). The second
// half of the knob additionally engages the slow, program-dependent hold (the
// ladder's "multiple-peak" / "sustained" positions). Display-only: the chain still
// stores the 20-2000 position.
inline const KnobScale& compReleaseVariMu() {
  static const KnobScale s = [ ] {
    auto tauSec = [](double n) {
      const double pVariMu = juce::jlimit(0.0, 1.0, (20.0 * std::pow(100.0, n) * 0.001 - 0.02) / 1.98);
      return 0.04 * std::pow(25.0 / 0.04, pVariMu);
    };
    return make(tauSec,
                [](double sec) {
                  const double pVariMu = std::log(std::max(sec, 0.04) / 0.04) / std::log(25.0 / 0.04);
                  return std::log(1.0 + 99.0 * pVariMu) / std::log(100.0);
                }, "s", 2);
  }();
  return s;
}
// Tone: treble shelf, -12..+12 dB (0 = flat; + adds treble, - cuts it).
inline const KnobScale& compTone() {
  static const KnobScale s = linear(-12.0, 12.0, "dB", 1);
  return s;
}
// Side-chain high-pass: log over 20..8000 Hz.
inline const KnobScale& compScHp() {
  static const KnobScale s = make([](double n) { return 20.0 * std::pow(400.0, n); },
                                  [](double d) { return std::log(d / 20.0) / std::log(400.0); }, "Hz", 0);
  return s;
}

// ── StudioCompressor SC HP + 3-band post-EQ (see StudioCompressor.h) ──────
// All five scales store the 0..1 knob position (identity storage): the chain
// param is normalised and the engine maps it to real units internally, so
// knobFromStored must NOT fall back to the Hz/dB display (the snap-back the
// gainDb()/lowCutHz() comments describe).

// SC HP: detector high-pass, 0 = Off, (0..1] log over 20..500 Hz. Same
// geometry + 2% "Off" deadzone as the NAM lowCutHz(); only the top end differs.
inline const KnobScale& scHpHz() {
  static const KnobScale s = [] {
    const double lo = 20.0, ratio = 500.0 / 20.0;  // 25
    const double dz = 0.02;  // deadzone: 0..2% -> Off
    auto toFreq = [lo, ratio, dz](double n) {
      const double t = juce::jlimit(0.0, 1.0, (n - dz) / (1.0 - dz));
      return lo * std::pow(ratio, t);
    };
    auto fromFreq = [lo, ratio, dz](double f) {
      const double t = std::log(f / lo) / std::log(ratio);
      return dz + t * (1.0 - dz);
    };
    KnobScale k;
    k.toDisplay = toFreq;
    k.fromDisplay = fromFreq;
    k.toStored = [](double n) { return n; };  // store the 0..1 knob position
    k.fromStored = [](double d) { return d; };
    k.format = [toFreq, dz](double n) -> juce::String {
      if (n <= dz) return juce::String("Off");
      const double f = toFreq(n);
      return f < 1000.0 ? (juce::String(f, 0) + " Hz")
                        : (juce::String(f / 1000.0, 2) + " kHz");
    };
    k.editText = [toFreq, dz](double n) {
      if (n <= dz) return juce::String("0");
      return juce::String(toFreq(n), 0);
    };
    return k;
  }();
  return s;
}

// EQ Low Freq: 30..400 Hz log (0.465 ~= 100 Hz).
inline const KnobScale& eqLowFreqHz() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return 30.0 * std::pow(400.0 / 30.0, n); },
                       [](double d) { return std::log(d / 30.0) / std::log(400.0 / 30.0); },
                       "Hz", 0);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// EQ Mid Freq: 200..5000 Hz log (0.5 = 1 kHz).
inline const KnobScale& eqMidFreqHz() {
  static const KnobScale s = [] {
    const double lo = 200.0, ratio = 5000.0 / 200.0;  // 25
    auto toFreq = [lo, ratio](double n) { return lo * std::pow(ratio, n); };
    KnobScale k;
    k.toDisplay = toFreq;
    k.fromDisplay = [lo, ratio](double d) { return std::log(d / lo) / std::log(ratio); };
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    k.format = [toFreq](double n) -> juce::String {
      const double f = toFreq(n);
      return f < 1000.0 ? (juce::String(f, 0) + " Hz")
                        : (juce::String(f / 1000.0, 2) + " kHz");
    };
    k.editText = [toFreq](double n) { return juce::String(toFreq(n), 0); };
    return k;
  }();
  return s;
}

// EQ High Freq: 2000..16000 Hz log (0.667 ~= 8 kHz).
inline const KnobScale& eqHighFreqHz() {
  static const KnobScale s = [] {
    const double lo = 2000.0, ratio = 16000.0 / 2000.0;  // 8
    auto toFreq = [lo, ratio](double n) { return lo * std::pow(ratio, n); };
    KnobScale k;
    k.toDisplay = toFreq;
    k.fromDisplay = [lo, ratio](double d) { return std::log(d / lo) / std::log(ratio); };
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    k.format = [toFreq](double n) {
      const double f = toFreq(n);
      return f < 1000.0 ? (juce::String(f, 0) + " Hz")
                        : (juce::String(f / 1000.0, 2) + " kHz");
    };
    k.editText = [toFreq](double n) { return juce::String(toFreq(n), 0); };
    return k;
  }();
  return s;
}

// EQ Mid Q: 0.5..4.0 linear (0.143 ~= 1.0), read out as "Q x.x".
inline const KnobScale& eqMidQ() {
  static const KnobScale s = [] {
    KnobScale k = linear(0.5, 4.0, "", 1);
    k.format = [](double n) { return juce::String("Q ") + labels::toFixed(0.5 + n * 3.5, 1); };
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// EQ band gains (all three): the compTone() law (-12..+12 dB, 0.5 = 0 dB) with
// the identity storage contract the 0..1-stored chain params need — plain
// compTone() would write the dB reading into a 0..1 param and snap back.
inline const KnobScale& eqGainDb() {
  static const KnobScale s = [] {
    KnobScale k = compTone();
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// ── StudioCompressor mode-aware readout scales ──────────────────────────
// The Studio Compressor's Thr/Ratio/Atk/Rel knobs are stored 0..1 (identity
// storage — the engine maps to real units internally per mode). The readout
// must show the CURRENT mode's native domain, not a generic %. These factory
// functions return a static KnobScale per mode; all carry identity toStored/
// fromStored (same class as scHpHz/eqGainDb above).

namespace detail {

// Helper: build a log-map scale with identity storage. `inverted` mirrors
// ScParamRange::faceInverted: the engine reads the 1 - face (OPTO's additive
// ratio/attack/release trio), so the readout must show the engine's value AT
// the stored position.
inline KnobScale makeLogScale(double lo, double hi, juce::String unit, int decimals,
                              bool inverted = false) {
  const double ratio = hi / lo;
  KnobScale k;
  k.toDisplay = [lo, ratio, inverted](double n) {
    return lo * std::pow(ratio, inverted ? 1.0 - n : n);
  };
  k.fromDisplay = [lo, ratio, inverted](double d) {
    const double x = std::log(std::max(d, lo) / lo) / std::log(ratio);
    return inverted ? 1.0 - x : x;
  };
  k.toStored = [](double n) { return n; };
  k.fromStored = [](double d) { return d; };
  k.format = [lo, ratio, unit, decimals, inverted](double n) {
    const double v = lo * std::pow(ratio, inverted ? 1.0 - n : n);
    return labels::toFixed(v, decimals) + (unit.isNotEmpty() ? " " + unit : juce::String());
  };
  k.editText = [lo, ratio, decimals, inverted](double n) {
    return labels::toFixed(lo * std::pow(ratio, inverted ? 1.0 - n : n), decimals);
  };
  return k;
}

// Helper: build a linear dB scale with identity storage.
inline KnobScale makeDbScale(double loDb, double hiDb) {
  KnobScale k;
  k.toDisplay = [loDb, hiDb](double n) { return loDb + n * (hiDb - loDb); };
  k.fromDisplay = [loDb, hiDb](double d) { return (d - loDb) / (hiDb - loDb); };
  k.toStored = [](double n) { return n; };
  k.fromStored = [](double d) { return d; };
  k.format = [loDb, hiDb](double n) {
    const double v = loDb + n * (hiDb - loDb);
    return labels::toFixed(v, 1) + " dB";
  };
  k.editText = [loDb, hiDb](double n) { return labels::toFixed(loDb + n * (hiDb - loDb), 1); };
  return k;
}

// Helper: fixed-value scale (the knob is inert; the readout shows a constant).
inline KnobScale makeFixedScale(juce::String text) {
  KnobScale k;
  k.toDisplay = [](double n) { return n; };
  k.fromDisplay = [](double d) { return d; };
  k.toStored = [](double n) { return n; };
  k.fromStored = [](double d) { return d; };
  k.format = [text](double) { return text; };
  k.editText = [text](double) { return text; };
  return k;
}

// Detent face math for N positions (0..N, displayed as index + Offset, e.g.
// FET BLACK's 11 positions read 1..11). N and Offset are template arguments so
// every lambda below is capture-free; the sc* builders pass the counts straight
// out of the shared ScModeRanges table (constexpr), so the quantisation cannot
// drift from the wrapper.
template <int N, int Offset = 0>
struct Detent {
  static int index(double v) {
    int i = (int)std::lround(v * N);
    return i < 0 ? 0 : (i > N ? N : i);
  }
  static double snap(double v) { return std::lround(v * N) / static_cast<double>(N); }
  static double displayFromIndex(int i) { return i + Offset; }
  static double faceFromDisplay(double d) { return (d - Offset) / N; }
  static constexpr int kSteps = N + 1;
};

template <int N, int Offset = 0>
KnobScale makeDetentScale() {
  using D = Detent<N, Offset>;
  KnobScale k;
  k.toDisplay = [](double v) { return D::displayFromIndex(D::index(v)); };
  k.fromDisplay = [](double d) { return D::faceFromDisplay(d); };
  k.toStored = [](double v) { return D::snap(v); };
  k.fromStored = [](double d) { return d; };
  k.steps = D::kSteps;
  return k;
}

// Helper: the VCA ratio's compress-law-position face (0..Span, Span = INF).
template <double Span>
KnobScale makeLawPositionScale() {
  KnobScale k;
  k.toDisplay = [](double n) { return n * Span; };
  k.fromDisplay = [](double d) { return d / Span; };
  k.toStored = [](double n) { return n; };
  k.fromStored = [](double d) { return d; };
  k.format = [](double n) {
    const int v = juce::roundToInt(n * Span);
    if (v >= juce::roundToInt(Span)) return juce::String("INF");
    return juce::String(v) + ":1";
  };
  k.editText = [](double n) { return juce::String(juce::roundToInt(n * Span)); };
  return k;
}

// Helper: the FET release's legacy linear 50..1100 domain read out with an
// explicit time unit (ms, or s past 1000). Lo/Hi come from the table.
template <double Lo, double Hi>
KnobScale makeLinearTimeScale() {
  constexpr double kSpan = Hi - Lo;
  KnobScale k;
  k.toDisplay = [](double n) { return Lo + n * kSpan; };
  k.fromDisplay = [](double d) { return (d - Lo) / kSpan; };
  k.toStored = [](double n) { return n; };
  k.fromStored = [](double d) { return d; };
  k.format = [](double n) {
    const double v = Lo + n * kSpan;
    return v >= 1000.0 ? (juce::String(v / 1000.0, 1) + " s")
                       : (juce::String(juce::roundToInt(v)) + " ms");
  };
  k.editText = [](double n) { return juce::String(juce::roundToInt(Lo + n * kSpan)); };
  return k;
}

} // namespace detail

// Threshold: per-mode domain (dB for most; OPTO is a 0..100% leveler). The
// dB endpoints come from the shared ScModeRanges table (the wrapper's engine
// feed reads the same row), so the readout cannot drift from setParams.
inline const KnobScale& scThreshold(int mode) {
  static const KnobScale t0 = [] {
    KnobScale c = percent();
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    return c;
  }();
  static const KnobScale t1 = detail::makeDbScale(scmode::kScModeRanges[1].threshold.lo,
                                                  scmode::kScModeRanges[1].threshold.hi);
  static const KnobScale t2 = detail::makeDbScale(scmode::kScModeRanges[2].threshold.lo,
                                                  scmode::kScModeRanges[2].threshold.hi);
  static const KnobScale t3 = detail::makeDbScale(scmode::kScModeRanges[3].threshold.lo,
                                                  scmode::kScModeRanges[3].threshold.hi);
  // FET BLACK (mode 4): live threshold, -60..0 dB (the old fixed "-10 dB"
  // placeholder was the hardwired-threshold era; the engine reads it live).
  static const KnobScale t4 = detail::makeDbScale(scmode::kScModeRanges[4].threshold.lo,
                                                  scmode::kScModeRanges[4].threshold.hi);
  static const KnobScale t5 = detail::makeDbScale(scmode::kScModeRanges[5].threshold.lo,
                                                  scmode::kScModeRanges[5].threshold.hi);
  static const KnobScale t6 = detail::makeDbScale(scmode::kScModeRanges[6].threshold.lo,
                                                  scmode::kScModeRanges[6].threshold.hi);
  static const KnobScale t7 = detail::makeDbScale(scmode::kScModeRanges[7].threshold.lo,
                                                  scmode::kScModeRanges[7].threshold.hi);
  static const KnobScale* const table[8] = {&t0, &t1, &t2, &t3, &t4, &t5, &t6, &t7};
  return *table[juce::jlimit(0, 7, mode)];
}

// Ratio: per-mode domain (detent names, log, or law-position). Endpoints and
// detent counts come from the shared ScModeRanges table; the detent NAMES are
// display-only and stay here. OPTO (mode 0) is the table's inverted-face log
// row (the readout shows the engine's additive ratio AT the stored position).
inline const KnobScale& scRatio(int mode) {
  // FET BLUE's 5-position detent names; the readout-only labels stay here
  // (the table carries the COUNT, not the names).
  static const char* const kFetBlueRatioNames[5] = {"4:1", "8:1", "12:1", "20:1", "All"};
  static const char* const kBusRatioNames[3] = {"2:1", "4:1", "10:1"};
  // OPTO (mode 0): LIVE additive ratio, log 1..20, inverted face (table row 0).
  static const KnobScale t0 = detail::makeLogScale(
      scmode::kScModeRanges[0].ratio.lo, scmode::kScModeRanges[0].ratio.hi, ":1", 0,
      scmode::kScModeRanges[0].ratio.faceInverted);
  static const KnobScale t1 = [] {
    constexpr int kN = scmode::kScModeRanges[1].ratio.detents;
    KnobScale c = detail::makeDetentScale<kN>();
    c.format = [](double v) {
      return juce::String(kFetBlueRatioNames[detail::Detent<kN>::index(v)]);
    };
    c.editText = [](double v) {
      return juce::String(kFetBlueRatioNames[detail::Detent<kN>::index(v)]);
    };
    return c;
  }();
  static const KnobScale t2 = [] {
    // The VCA law-position face: the table's Percent row (0..100, 100 = INF).
    constexpr double kSpan = scmode::kScModeRanges[2].ratio.hi;
    return detail::makeLawPositionScale<kSpan>();
  }();
  static const KnobScale t3 = [] {
    constexpr int kN = scmode::kScModeRanges[3].ratio.detents;
    KnobScale c = detail::makeDetentScale<kN>();
    c.format = [](double v) {
      return juce::String(kBusRatioNames[detail::Detent<kN>::index(v)]);
    };
    c.editText = [](double v) {
      return juce::String(kBusRatioNames[detail::Detent<kN>::index(v)]);
    };
    return c;
  }();
  static const KnobScale t4 = [] {
    constexpr int kN = scmode::kScModeRanges[4].ratio.detents;
    using D = detail::Detent<kN, 1>;  // displays 1..11 : 1
    KnobScale c = detail::makeDetentScale<kN, 1>();
    c.format = [](double v) { return juce::String(D::index(v) + 1) + ":1"; };
    c.editText = [](double v) { return juce::String(D::index(v) + 1); };
    return c;
  }();
  static const KnobScale t5 = detail::makeLogScale(scmode::kScModeRanges[5].ratio.lo,
                                                   scmode::kScModeRanges[5].ratio.hi, ":1", 0);
  static const KnobScale t6 = detail::makeLogScale(scmode::kScModeRanges[6].ratio.lo,
                                                   scmode::kScModeRanges[6].ratio.hi, ":1", 0);
  static const KnobScale t7 = detail::makeLogScale(scmode::kScModeRanges[7].ratio.lo,
                                                   scmode::kScModeRanges[7].ratio.hi, ":1", 0);
  static const KnobScale* const table[8] = {&t0, &t1, &t2, &t3, &t4, &t5, &t6, &t7};
  return *table[juce::jlimit(0, 7, mode)];
}

// Attack: per-mode domain (log ms or detents).
inline const KnobScale& scAttack(int mode) {
  static const double kBusAttackMs[6] = {0.53, 1.45, 3.15, 13.1, 38.6, 124.1};
  // OPTO (mode 0): LIVE additive attack, log 0.01..500 ms, inverted face
  // (table row 0 -- the right end of the face is the original behaviour).
  static const KnobScale t0 = detail::makeLogScale(
      scmode::kScModeRanges[0].attack.lo, scmode::kScModeRanges[0].attack.hi, "ms", 2,
      scmode::kScModeRanges[0].attack.faceInverted);
  static const KnobScale t1 = detail::makeLogScale(scmode::kScModeRanges[1].attack.lo,
                                                   scmode::kScModeRanges[1].attack.hi, "ms", 2);
  static const KnobScale t2 = detail::makeLogScale(scmode::kScModeRanges[2].attack.lo,
                                                   scmode::kScModeRanges[2].attack.hi, "ms", 1);
  static const KnobScale t3 = [] {
    constexpr int kN = scmode::kScModeRanges[3].attack.detents;
    KnobScale c = detail::makeDetentScale<kN>();
    c.toDisplay = [](double v) { return kBusAttackMs[detail::Detent<kN>::index(v)]; };
    c.format = [](double v) {
      const double ms = kBusAttackMs[detail::Detent<kN>::index(v)];
      return labels::toFixed(ms, ms < 10 ? 2 : 1) + " ms";
    };
    c.editText = [](double v) {
      return labels::toFixed(kBusAttackMs[detail::Detent<kN>::index(v)], 1);
    };
    return c;
  }();
  static const KnobScale t4 = detail::makeLogScale(scmode::kScModeRanges[4].attack.lo,
                                                   scmode::kScModeRanges[4].attack.hi, "ms", 2);
  static const KnobScale t5 = detail::makeLogScale(scmode::kScModeRanges[5].attack.lo,
                                                   scmode::kScModeRanges[5].attack.hi, "ms", 2);
  static const KnobScale t6 = detail::makeLogScale(scmode::kScModeRanges[6].attack.lo,
                                                   scmode::kScModeRanges[6].attack.hi, "ms", 2);
  static const KnobScale t7 = detail::makeLogScale(scmode::kScModeRanges[7].attack.lo,
                                                   scmode::kScModeRanges[7].attack.hi, "ms", 1);
  static const KnobScale* const table[8] = {&t0, &t1, &t2, &t3, &t4, &t5, &t6, &t7};
  return *table[juce::jlimit(0, 7, mode)];
}

// Release: per-mode domain (log ms, legacy unit, or detents).
inline const KnobScale& scRelease(int mode) {
  static const char* const kBusReleaseNames[5] = {"100", "300", "600", "1200", "Auto"};
  // OPTO (mode 0): LIVE additive release, log 1..5000 ms, inverted face
  // (table row 0).
  static const KnobScale t0 = detail::makeLogScale(
      scmode::kScModeRanges[0].release.lo, scmode::kScModeRanges[0].release.hi, "ms", 0,
      scmode::kScModeRanges[0].release.faceInverted);
  // FET release: the engine's legacy 50..1100 domain (table rows 1/4), read
  // out with an explicit time unit (ms, or s past 1000).
  static const KnobScale t1 = [] {
    constexpr double kLo = scmode::kScModeRanges[1].release.lo;
    constexpr double kHi = scmode::kScModeRanges[1].release.hi;
    return detail::makeLinearTimeScale<kLo, kHi>();
  }();
  static const KnobScale t2 = detail::makeLogScale(scmode::kScModeRanges[2].release.lo,
                                                   scmode::kScModeRanges[2].release.hi, "ms", 0);
  static const KnobScale t3 = [] {
    constexpr int kN = scmode::kScModeRanges[3].release.detents;
    KnobScale c = detail::makeDetentScale<kN>();
    c.format = [](double v) {
      const int i = detail::Detent<kN>::index(v);
      return i < 4 ? (juce::String(kBusReleaseNames[i]) + " ms") : juce::String("Auto");
    };
    c.editText = [](double v) {
      return juce::String(kBusReleaseNames[detail::Detent<kN>::index(v)]);
    };
    return c;
  }();
  static const KnobScale t4 = t1;  // FET BLACK shares the FET release law (t1)
  static const KnobScale t5 = detail::makeLogScale(scmode::kScModeRanges[5].release.lo,
                                                   scmode::kScModeRanges[5].release.hi, "ms", 0);
  static const KnobScale t6 = detail::makeLogScale(scmode::kScModeRanges[6].release.lo,
                                                   scmode::kScModeRanges[6].release.hi, "ms", 0);
  static const KnobScale t7 = detail::makeLogScale(scmode::kScModeRanges[7].release.lo,
                                                   scmode::kScModeRanges[7].release.hi, "ms", 0);
  static const KnobScale* const table[8] = {&t0, &t1, &t2, &t3, &t4, &t5, &t6, &t7};
  return *table[juce::jlimit(0, 7, mode)];
}

// ── FET Compressor (see FetCompressor.h) ─────────────────────────────────
// A FET feedback compressor: the RATIO button
// (4:1/8:1/12:1/20:1/All) ties the threshold, the Attack/Release are 7
// detents each, and Sag delays the DETECTOR only (zero host latency).
// Every knob is stored 0..1 (identity storage — the engine quantises the
// detents and derives real units internally), so the ChainRoundTrip sweep
// contract holds with the plain identity storage.

// Ratio: 6 detents (1:1, 4:1, 8:1, 12:1, 20:1, All). "All" = flat + FET drive.
// Storage snaps to the nearest detent on WRITE (toStored) so every set path
// (node-strip drag, preset, host, resync) stores the same value the readout
// claims; the gallery tile's steps=6 already snaps the drag position, and the
// engine quantises with the same lround.
inline const KnobScale& fetRatio() {
  static const char* const names[6] = {"1:1", "4:1", "8:1", "12:1", "20:1",
                                       "All"};
  static const KnobScale s = [] {
    const int n = 5;  // 6 detents -> normalised 0, 1/5 .. 1
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [idx](double v) { return idx(v); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = c.format;
    c.steps = n + 1;  // 6 detents
    c.toStored = [n](double v) { return std::lround(v * n) / static_cast<double>(n); };  // snap to nearest detent
    c.fromStored = [](double d) { return d; };
    return c;
  }();
  return s;
}

// Detect: 5 detents -- the detector topology (the engine's detectModeName
// order: 0 Linked, 1 Dual, 2 Reversed, 3 Mid, 4 Side). The face carries short
// labels (the 32-px strip face cannot fit "Reversed"); the readout maps
// 1:1 onto the engine order, and the storage snaps to k/4 -- EXACTLY the
// quantiser the engine's detectIndexFromNorm reads (lround(n*4)).
inline const KnobScale& fetDetect() {
  static const char* const names[5] = {"Lnk", "Dual", "Rev", "Mid", "Side"};
  static const KnobScale s = [] {
    const int n = 4;  // 5 detents -> normalised 0, 1/4 .. 1
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [idx](double v) { return idx(v); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = c.format;
    c.steps = n + 1;  // 5 detents
    c.toStored = [n](double v) { return std::lround(v * n) / static_cast<double>(n); };  // snap to nearest detent
    c.fromStored = [](double d) { return d; };
    return c;
  }();
  return s;
}

// Threshold: linear -48..+6 dB face (54 dB span covers every ratio baseline
// with fine-tune headroom). A ratio change re-bases the stored value to the
// button's internal threshold (ProcessorChain's "fetRatio" branch); the
// user's adjustments then persist until the next ratio change.
inline const KnobScale& fetThreshold() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return -48.0 + 54.0 * n; },
                       [](double d) { return (d + 48.0) / 54.0; }, "dB", 1);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Attack: 7 detents (positions 1..7; the classic FET face has no ms readout — the
// number IS the knob position). Storage 0..1 identity.
inline const KnobScale& fetAttack() {
  static const KnobScale s = [] {
    const int n = 6;  // 7 detents -> normalised 0, 1/6 .. 1
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [idx](double v) { return idx(v) + 1; };  // 1..7
    c.fromDisplay = [n](double d) { return (d - 1.0) / n; };
    c.format = [idx](double v) { return juce::String(idx(v) + 1); };
    c.editText = c.format;
    c.steps = n + 1;  // 7 detents
    c.toStored = [n](double v) { return std::lround(v * n) / static_cast<double>(n); };  // snap to nearest detent
    c.fromStored = [](double d) { return d; };
    return c;
  }();
  return s;
}

// Release: 7 detents (positions 1..7).
inline const KnobScale& fetRelease() {
  static const KnobScale s = [] {
    const int n = 6;
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [idx](double v) { return idx(v) + 1; };  // 1..7
    c.fromDisplay = [n](double d) { return (d - 1.0) / n; };
    c.format = [idx](double v) { return juce::String(idx(v) + 1); };
    c.editText = c.format;
    c.steps = n + 1;
    c.toStored = [n](double v) { return std::lround(v * n) / static_cast<double>(n); };  // snap to nearest detent
    c.fromStored = [](double d) { return d; };
    return c;
  }();
  return s;
}

// Sag: 0..+10 ms detector delay (the lookahead half is
// dropped — zero host latency; 0 = direct, no smoothing).
inline const KnobScale& fetSag() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return 10.0 * n; },
                       [](double d) { return d / 10.0; }, "ms", 1);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Side-chain HPF: log over 20..1200 Hz (the detection high-pass face).
inline const KnobScale& fetScHp() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return 20.0 * std::pow(60.0, n); },
                       [](double d) { return std::log(d / 20.0) / std::log(60.0); }, "Hz", 0);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Side-chain LPF: log over 3000..20000 Hz (−12 dB/oct on the detection path).
inline const KnobScale& fetScLp() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return 3000.0 * std::pow(20000.0 / 3000.0, n); },
                       [](double d) { return std::log(d / 3000.0) / std::log(20000.0 / 3000.0); }, "Hz", 0);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Tilt: post-compression tilt EQ, -6..+6 dB (0 = flat at noon). The engine
// applies a matched low-shelf/high-shelf pair pivoting at 800 Hz.
inline const KnobScale& fetBody() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return -8.0 + 16.0 * n; },
                       [](double d) { return (d + 8.0) / 16.0; }, "dB", 1);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

inline const KnobScale& fetPresence() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return -8.0 + 16.0 * n; },
                       [](double d) { return (d + 8.0) / 16.0; }, "dB", 1);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Mid: broad amp-like peaking bell @850 Hz, -8..+8 dB (0 = 0 dB / true
// bypass). Punch / solo definition, or scoop the mids for rhythm guitars.
inline const KnobScale& fetMid() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return -8.0 + 16.0 * n; },
                       [](double d) { return (d + 8.0) / 16.0; }, "dB", 1);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

// Sat: headroom / saturation trim, -12..+12 dB drive (0 = the normal value at
// noon). Drives the non-compression stage harder for FET harmonics.
inline const KnobScale& fetSat() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return -12.0 + 24.0 * n; },
                       [](double d) { return (d + 12.0) / 24.0; }, "dB", 1);
    k.toStored = [](double n) { return n; };    // identity storage (0..1)
    k.fromStored = [](double d) { return d; };
    return k;
  }();
  return s;
}

  // PUNCH: two detents (compMbc is a bool) -- the knob clicks between OFF and
  // ON and the stored value is exactly 0 or 1, the way the chain expects.
  inline const KnobScale& compPunch() {
    static const KnobScale s = [] {
      KnobScale c;
      c.toDisplay = [](double v) { return v > 0.5 ? 1.0 : 0.0; };
      c.fromDisplay = [](double d) { return d > 0.0 ? 1.0 : 0.0; };
      c.format = [](double v) { return v > 0.5 ? "ON" : "OFF"; };
      c.editText = [](double v) { return v > 0.5 ? "on" : "off"; };
      c.steps = 2;  // the knob clicks between the two
      return c;
    }();
    return s;
  }

// Cabinet Phase (m03712): 3 detents -180 / 0 / +180, LIVE. The STORAGE is the
// int detent (-1 / 0 / +1) the engine's phaseDetent_ reads; the display is the
// degrees. (±180 = a sign flip — a true half-sample shift would add latency the
// house zero-latency rule forbids, so both ±180 detents flip polarity.)
inline const KnobScale& phase3() {
  static const KnobScale s = [] {
    const int n = 2;  // 3 detents -> normalised 0, 1/2, 1
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };  // 0 / 1 / 2
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)(idx(v) - 1); };  // 0->-1, 1->0, 2->+1
    c.fromStored = [](double d) { return (d + 1.0) / 2.0; };  // -1->0, 0->0.5, +1->1
    c.format = [](double v) { return juce::String(((int)std::lround(v * 2.0) - 1) * 180); };  // "-180"/"0"/"180"
    c.editText = c.format;
    c.steps = 3;  // the knob clicks between the three
    return c;
  }();
  return s;
}

// PHASE TIME (cabinet per-IR slot, the reference's "Phase Time", user-approved
// latency exception m04652): 0..1 knob -> 0..3 ms delay. STORAGE is the ms
// value the engine's phaseTimeMs_ reads (0 = true bypass = zero added latency,
// 3 ms = 144 samples at 48k). The display is the ms value.
inline const KnobScale& phaseMs() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double v) { return v * 3.0; };  // knob 0..1 -> 0..3 ms
    c.fromDisplay = [](double d) { return d / 3.0; };  // ms display -> knob
    c.toStored = [](double v) { return v * 3.0; };  // knob 0..1 -> 0..3 ms (stored)
    c.fromStored = [](double d) { return d / 3.0; };  // ms stored -> knob
    c.format = [](double v) {
      const double ms = v * 3.0;
      if (ms < 0.05)
        return juce::String("0 ms");
      return juce::String(ms, 1) + " ms";
    };
    c.editText = c.format;
    return c;
  }();
  return s;
}

// CLIP (stage-coloration depth, compressor modes 1-4): STORAGE is the raw
// 0..2 depth the engine clamps to (1.0 = noon = that mode's normal breakup;
// 0 = clean, >1 = hotter) -- NOT the 0..200 % face. Same split class as
// Heads: without toStored the tile writes the display unit into a 0..2
// param, it clamps, and the knob snaps back.
inline const KnobScale& compClip() {
  static const KnobScale s = [] {
    KnobScale c = make([](double n) { return n * 200.0; },   // knob 0..1 -> 0..200 %
                       [](double d) { return d / 200.0; },   // % display -> knob
                       "%", 0);
    c.toStored = [](double n) { return n * 2.0; };           // knob -> raw 0..2
    c.fromStored = [](double d) { return d / 2.0; };         // raw -> knob
    return c;
  }();
  return s;
}

// KNEE (VCA soft-knee width, dB): 1..11; noon 6 = the classic 6 dB transition.
inline const KnobScale& compKnee() {
  static const KnobScale s = linear(1.0, 11.0, "dB", 1);
  return s;
}

// Threshold: where gain reduction starts (dBFS, -48..+6; default -18 for all modes).
inline const KnobScale& compThreshold() {
  static const KnobScale s = linear(-48.0, 6.0, "dB", 1);
  return s;
}

// ---- Reverb (see Reverb.h) ----
// Decay: tail length, 50..5000 ms (extended; [50,3000] bit-identical, the 3000..5000
// top segment extends the tail a touch -- decayFb caps fb at 0.999 so it stays stable).
inline const KnobScale& reverbDecay() {
  static const KnobScale s = linear(50.0, 5000.0, "ms", 0);
  return s;
}
// Pre-delay: 0..60 ms.
inline const KnobScale& reverbPre() {
  static const KnobScale s = linear(0.0, 60.0, "ms", 0);
  return s;
}
// Tone: 0..1 (0 bright, 1 dark), shown 0..100%.
inline const KnobScale& reverbTone() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }
();
  return s;
}
// Size: 0..1 (scales all delay times), shown 0..100%.
inline const KnobScale& reverbSize() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// Width: 0..1 (stereo width, 0 mono, 1 wide), shown 0..100%.
inline const KnobScale& reverbWidth() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// Springs (Spring mode Sig A): stepped 1..6 line count, stored normalised 0..1
// so `toStored` is the identity (the tile writes the stored fraction straight
// into the block param). Noon (knob 0.5) = Springs 3 (index 2). Mirrors the
// delay `Heads` split without toStored.
inline const KnobScale& springs() {
  static const KnobScale s = [] {
    // 6 detents: stored 0..1 snapped to 0, 1/5 .. 1 -> spring count 1..6.
    const auto index = [](double n) {
      return juce::jlimit(0, 5, juce::roundToInt(juce::jlimit(0.0, 1.0, n) * 5.0));
    };
    KnobScale c;
    c.toDisplay = [index](double n) { return 1.0 + (double)index(n); };
    // Snap typed values to the nearest detent (count -> stored 0..1).
    c.fromDisplay = [](double d) {
      return (d <= 1.5 ? 0.0 : d <= 2.5 ? 0.2 : d <= 3.5 ? 0.4 : d <= 4.5 ? 0.6 : d <= 5.5 ? 0.8 : 1.0);
    };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [index](double n) {
      const int v = 1 + index(n);
      return juce::String(v) + (v == 1 ? " spring" : " springs");
    };
    c.editText = [index](double n) { return juce::String(1 + index(n)); };
    c.steps = 6;  // the knob clicks between the six counts
    return c;
  }();
  return s;
}

// ---- Convolution reverb (see ConvolutionReverb.h) --------------------------
// The gain + pitch laws below are single-sourced from that header's
// gainToDb/dbToGain and pitchToScale/scaleToPitch (±24 dB span; 0.25x..4x
// log-uniform length). Re-derive from the constants here, don't hardcode, so
// the knob readout and the DSP name the same number.

// GAIN: stored 0..1 (0.5 = 0 dB), shown as ±dB. toStored FROM the knob is the
// identity (knob 0..1 == stored 0..1); the DISPLAY is dB. Without the
// toStored/fromStored split the tile would write the dB reading into a 0..1
// param and clamp -> the classic snap-back.
inline const KnobScale& convGain() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return juce::jmap(n, 0.0, 1.0, -24.0, 24.0); };
    c.fromDisplay = [](double d) { return juce::jmap(d, -24.0, 24.0, 0.0, 1.0); };
    c.toStored = [](double n) { return n; };          // knob 0..1 == stored 0..1
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) {
      const double db = juce::jmap(n, 0.0, 1.0, -24.0, 24.0);
      return juce::String(db, std::abs(db - std::trunc(db)) < 0.05 ? 0 : 1) + " dB";
    };
    c.editText = [](double n) { return juce::String(juce::jmap(n, 0.0, 1.0, -24.0, 24.0), 1); };
    return c;
  }();
  return s;
}

// DWELL: the convolver's wet-input level. Stored 0..1 (0.5 = 0 dB) shared
// with every block's input-gain law; the knob DISPLAY is a +-18 dB window
// (the reverb's Dwell readout) -- values stored outside the window (e.g. from
// an older preset) clamp at the ends instead of reading +-24.
inline const KnobScale& convDwell() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return juce::jmap(n, 0.0, 1.0, -18.0, 18.0); };
    c.fromDisplay = [](double d) { return juce::jmap(d, -18.0, 18.0, 0.0, 1.0); };
    c.toStored = [](double n) { return n; };          // knob 0..1 == stored 0..1
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) {
      const double db = juce::jmap(n, 0.0, 1.0, -18.0, 18.0);
      // Integer check on the value itself (abs - trunc is 2|db| for negative
      // db, so "-18 dB" would read "-18.0 dB").
      return juce::String(db, std::abs(db - std::trunc(db)) < 0.05 ? 0 : 1) + " dB";
    };
    c.editText = [](double n) { return juce::String(juce::jmap(n, 0.0, 1.0, -18.0, 18.0), 1); };
    return c;
  }();
  return s;
}

// WIDTH: stored 0..1 (0 mono, 1 full stereo), shown 0..100%.
inline const KnobScale& convWidth() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}

// TRIM (START / END): seconds of the raw IR; the stored domain IS
// seconds (a knob whose stored unit == the display unit, so no toStored
// split -- mirror the delay/chorus time knobs). The FACE cap is per-IR:
// the raw length, rounded UP to whole seconds (a sub-second IR gets a 1 s
// face, not a 0 face). The old fixed 10 s faces let the user trim PAST
// the tail of a short IR, which silently kept the old kernel (m04334 item 5;
// the on-load defaults land here too -- ProcessorChain::loadConvIr).
inline const KnobScale& convTrimScale(double capSeconds) {
  const int cap = juce::jlimit(1, 999, (int)std::ceil(capSeconds));
  static std::unordered_map<int, KnobScale> cache;
  auto it = cache.find(cap);
  if (it == cache.end())
    it = cache.emplace(cap, linear(0.0, (double)cap, "s", 2)).first;
  return it->second;
}
// PRE: wet pre-delay in ms (0..100). Stored domain == display domain.
inline const KnobScale& convPre() {
  static const KnobScale s = linear(0.0, 100.0, "ms", 0);
  return s;
}

// FADE / CURVE family: all four stored 0..1; shown as 0..100 % (a single
// scale serves F In / F Out and InCrv / OutCrv).
inline const KnobScale& convFade() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}

// Dry (reverb block, ALL modes): a DRY-path level on the reverb block,
// stored 0..1 (0.5 = 0 dB), shown ±24 dB. Same law as convGain (the conv
// block's Dry knob) — the two knobs are siblings in meaning (each scales
// only its own block's dry term of the Mix crossfade), so the readout
// shape matches; kept as a separate scale so the tile can name them
// independently.
inline const KnobScale& reverbDry() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return juce::jmap(n, 0.0, 1.0, -24.0, 24.0); };
    c.fromDisplay = [](double d) { return juce::jmap(d, -24.0, 24.0, 0.0, 1.0); };
    c.toStored = [](double n) { return n; };          // knob 0..1 == stored 0..1
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) {
      const double db = juce::jmap(n, 0.0, 1.0, -24.0, 24.0);
      return juce::String(db, std::abs(db - std::trunc(db)) < 0.05 ? 0 : 1) + " dB";
    };
    c.editText = [](double n) { return juce::String(juce::jmap(n, 0.0, 1.0, -24.0, 24.0), 1); };
    return c;
  }();
  return s;
}
// Shared Mod (R2, all six reverb modes): depth 0..1, 0 = off (bit-identical
// to today), 1 = full. A slow post-mix LFO swell (Reverb::processSharedModSmear);
// distinct from each mode's always-on signature (swirl) and from Digital's
// own Sig B "Mod" read-tap waver. Shown 0..100%.
inline const KnobScale& reverbSharedMod() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// Digital Sig B: Shape — the read-tap waver's LFO shape (Reverb::Params::wave),
// the same 5-detent set as the chorus/tremolo "Shape" knobs.
inline const KnobScale& reverbWave() {
  static const char* const names[5] = {"Sine", "Triangle", "Saw", "Saw (Down)", "Square"};
  static const KnobScale s = [] {
    const int n = 4;  // 5 detents -> normalised 0, 1/4, 1/2, 3/4, 1
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::round(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = n + 1;  // 5 detents -> the knob clicks between them
    return c;
  }();
  return s;
}

// Wave (test-tone generator): output level 0..1 (plain percent readout)
// and the tone shape (same 5-detent set as the chorus/tremolo Shape knobs).
inline const KnobScale& waveLevel() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double d) { return juce::String(juce::roundToInt(d * 100.0)); };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
inline const KnobScale& waveShape() {
  static const char* const names[5] = {"Sine", "Triangle", "Saw", "Saw (Down)", "Square"};
  static const KnobScale s = [] {
    const int n = 4;  // 5 detents -> normalised 0, 1/4, 1/2, 3/4, 1
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::round(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = n + 1;  // 5 detents -> the knob clicks between them
    return c;
  }();
  return s;
}
// Wave burst mode: 2 detents (Constant / Burst).
inline const KnobScale& waveMode() {
  static const char* const names[2] = {"Constant", "Burst"};
  static const KnobScale s = [] {
    auto idx = [](double v) { int i = (int)std::round(v); return i < 0 ? 0 : (i > 1 ? 1 : i); };
    KnobScale c;
    c.toDisplay = [](double v) { return std::round(v); };
    c.fromDisplay = [](double d) { return d; };
    c.format = [idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = 2;  // 2 detents
    return c;
  }();
  return s;
}
// Wave burst rate: how often a burst fires (0.5..10 Hz, log).
inline const KnobScale& waveBurstRate() {
  static const KnobScale s = [] {
    const double min = 0.5, max = 10.0;
    KnobScale c;
    c.toDisplay = [min, max](double n) { return min * std::pow(max / min, n); };
    c.fromDisplay = [min, max](double d) { return std::log(d / min) / std::log(max / min); };
    c.format = [](double v) { return juce::String(v, 1) + " Hz"; };
    c.steps = 0;
    return c;
  }();
  return s;
}
// Wave burst length: how long each burst lasts (50..1000 ms, log).
inline const KnobScale& waveBurstMs() {
  static const KnobScale s = [] {
    const double min = 50.0, max = 1000.0;
    KnobScale c;
    c.toDisplay = [min, max](double n) { return min * std::pow(max / min, n); };
    c.fromDisplay = [min, max](double d) { return std::log(d / min) / std::log(max / min); };
    c.format = [](double v) { return juce::String((int)v) + " ms"; };
    c.steps = 0;
    return c;
  }();
  return s;
}

// MOD: wet-tail modulation depth, stored 0..1 (0 = off/flat), shown 0..100 %.
// The engine gates on mod > 0 per pass: an off dial is bit-identical to an
// unmodulated build, so the knob's zero IS the bypass, like the reverb Mod.
inline const KnobScale& convMod() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}

// PITCH: stored 0..1 (0.5 = unity), shown as a length scale 0.25x..4x
// (log-uniform, same law as the engine). toStored is the identity (knob 0..1
// == stored 0..1); the display is the scale factor.
inline const KnobScale& convPitch() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) {
      const double t = juce::jlimit(0.0, 1.0, n);
      return 0.25 * std::pow(4.0 / 0.25, t);
    };
    c.fromDisplay = [](double sc) {
      sc = juce::jlimit(0.25, 4.0, sc);
      return std::log(sc / 0.25) / std::log(4.0 / 0.25);
    };
    c.toStored = [](double n) { return n; };          // knob 0..1 == stored 0..1
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) {
      const double t = juce::jlimit(0.0, 1.0, n);
      const double sc = 0.25 * std::pow(4.0 / 0.25, t);
      return juce::String(sc, 2) + "x";
    };
    c.editText = [](double n) {
      const double t = juce::jlimit(0.0, 1.0, n);
      return juce::String(0.25 * std::pow(4.0 / 0.25, t), 2);
    };
    return c;
  }();
  return s;
}
// T-DAT-001 (reverb LoCut, mode 0 / DAT plate): the 45 Hz HPF blend fraction.
// The engine blends the HPF in proportion to this stored value, where 0 =
// completely off (bit-pass, matches the engine's loCut==0 branch) and 1 = the
// full cut. toStored shapes how the KNOB feels: stored = n^3, so the first
// half of knob travel only reaches 12.5% of the max cut (subtle), and the
// top of the sweep does the heavy lifting (stored(0.75) = 42%,
// stored(0.9) = 73%, stored(1) = 100%) — "gentle over most of the sweep,
// ramps up near the top" (user 2026-10-17, spc-1791932246923-61119).
// Display/readout stays in plain percent of the STORED (post-curve) value, so
// what the number says is exactly what the engine does.
inline const KnobScale& loCutTaper() {
  static const KnobScale s = [] {
    // T-DAT-001 LoCut taper v3 (user m03131): "up to 80% its pretty good so
    // be a little less subtle for its sweep to 80% but also have it just not
    // kill the sound, because the reverb starts to get cut heavily after than".
    //
    // MEASURED 2026-10-17 (absolute 40-120 Hz band level vs loCut=0 base):
    //   stored 0.5  -> -6.0 dB
    //   stored 0.70 -> -12.0 dB  (the "pretty good" point at ~70% of the engine)
    //   stored 0.85 -> -16.5 dB  (measured: 0.855 -> -16.5 dB)
    //   stored 0.90 -> -19.5 dB
    //   stored 1.0  -> -39.6 dB  (the "sound completely disappears" cliff)
    //
    // v2 (n^3) mapped knob 100% -> stored 1.0 -> -40 dB: the "disappears" problem.
    // v3 law: stored(n) = 0.85 * n^0.7  (sub-linear, gentle at the bottom,
    // steeper mid-range, capped at 0.85 = the "-16 dB heavy-but-present" level):
    //   knob 0.50 -> stored 0.52  -> ~-6 dB   (more present than v2's -2.5 dB)
    //   knob 0.75 -> stored 0.68  -> ~-10 dB  (user-approved "pretty good" zone)
    //   knob 1.00 -> stored 0.85  -> ~-16 dB  CAPPED (no -40 dB cliff)
    KnobScale c;
    c.toStored = [](double n) -> double {
      n = std::clamp(n, 0.0, 1.0);
      return 0.85 * std::pow(n, 0.7);
    };
    c.fromStored = [](double d) -> double {
      d = std::clamp(d, 0.0, 0.85);
      if (d < 1e-9) return 0.0;
      return std::pow(d / 0.85, 1.0 / 0.7);
    };
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format   = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// Stored 0..1 fraction (width/spread, or an effect signature amount), shown
// 0..100%. toDisplay MUST stay the identity: the tile writes toDisplay(v)
// straight into the block param, and these params are stored 0..1 and clamped
// there -- percent() would write x100 (knob at 50% -> 50 -> clamped to 1.0),
// i.e. the "Width changes sound then resets" snap-back (2026-10-06: the
// tremolo/delay Width knobs were on percent() until fixed).
// Imperator (single-channel overdrive) faces. The block stores the AUDIO
// TAPER gain for volume, not the knob position: toStored maps the 0..1
// position through pow(10, 1.8 * (pos - 1)) (noon ~= -18 dB, ends ~= -36 dB
// / unity), and fromStored is its exact inverse, so an existing stored gain
// snaps back to its position bit-for-bit.
inline const KnobScale& imperatorVolume() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double v) { return juce::jlimit(0.0, 1.0, v) * 10.0; };
    c.fromDisplay = [](double d) { return juce::jlimit(0.0, 10.0, d) / 10.0; };
    c.toStored = [](double v) {
      const double pos = juce::jlimit(0.0, 1.0, v);
      return std::pow(10.0, 1.8 * (pos - 1.0));  // audio-taper gain, 0..1
    };
    c.fromStored = [](double g) {
      return 1.0 + std::log10(juce::jlimit(1.0e-4, 1.0, g)) / 1.8;
    };
    c.format = [](double v) {
      return juce::String(juce::roundToInt(juce::jlimit(0.0, 1.0, v) * 10.0));
    };
    c.editText = c.format;
    return c;
  }();
  return s;
}
// Imperator Drive/Tone/Presence: 0..10 dial face over the stored 0..1
// position (identity storage; the readout just scales by 10).
inline const KnobScale& imperatorPot() {
  static const KnobScale s = [] {
    KnobScale c = linear(0, 10, {}, 1);
    c.toStored = [](double n) { return n; };    // identity storage (0..1)
    c.fromStored = [](double d) { return d; };
    return c;
  }();
  return s;
}
// Imperator clip-mode select: 3 detents (Open/Soft/Hard), stored 0..2.
inline const KnobScale& imperatorClipMode() {
  static const KnobScale s = [] {
    const int n = 2;
    auto idx = [n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? 0 : (i > n ? n : i);
    };
    const char* names[3] = {"Open", "Soft", "Hard"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };
    c.fromStored = [n](double d) { return d / n; };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > n ? names[n] : names[i]);
    };
    c.editText = c.format;
    c.steps = 3;
    return c;
  }();
  return s;
}
// Imperator supply-voltage select: 3 detents (9/12/18 V), stored 0..2.
inline const KnobScale& imperatorSupply() {
  static const KnobScale s = [] {
    const int n = 2;
    auto idx = [n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? 0 : (i > n ? n : i);
    };
    const char* names[3] = {"9V", "12V", "18V"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };
    c.fromStored = [n](double d) { return d / n; };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > n ? names[n] : names[i]);
    };
    c.editText = c.format;
    c.steps = 3;
    return c;
  }();
  return s;
}
// Timotheos (transparent overdrive) faces. Drive/Bass/Tone/Level are a 0..10
// dial face over the stored 0..1 position (identity storage; the engine owns
// the taper/cut laws internally, so no toStored conversion is needed).
inline const KnobScale& timotheosPot() {
  static const KnobScale s = [] {
    KnobScale c = linear(0, 10, {}, 1);
    c.toStored = [](double n) { return n; };    // identity storage (0..1)
    c.fromStored = [](double d) { return d; };
    return c;
  }();
  return s;
}
// Timotheos clip select: 3 detents (Hard/Open/Soft), stored 0..2. The names
// are STORAGE-indexed (format(0) = "Hard"); the UI display order Open/Soft/
// Hard lives in the strip labels + the kTimotheosClipStored swap tables.
inline const KnobScale& timotheosClip() {
  static const KnobScale s = [] {
    const int n = 2;
    auto idx = [n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? 0 : (i > n ? n : i);
    };
    const char* names[3] = {"Hard", "Open", "Soft"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };
    c.fromStored = [n](double d) { return d / n; };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > n ? names[n] : names[i]);
    };
    c.editText = c.format;
    c.steps = 3;
    return c;
  }();
  return s;
}
// Timotheos supply-voltage select: 3 detents (9/12/18 V), stored 0..2.
// Identity storage, same shape as the imperator supply face.
inline const KnobScale& timotheosSupply() {
  static const KnobScale s = [] {
    const int n = 2;
    auto idx = [n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? 0 : (i > n ? n : i);
    };
    const char* names[3] = {"9V", "12V", "18V"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };
    c.fromStored = [n](double d) { return d / n; };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > n ? names[n] : names[i]);
    };
    c.editText = c.format;
    c.steps = 3;
    return c;
  }();
  return s;
}
// Echo Boost (single-JFET clean boost) faces. The block stores the KNOB
// POSITION for volume (the engine owns the non-monotonic bridged-pot law
// internally), so the volume/trim faces are identity-storage dials; only the
// trim face shows human units (+/- dB), which is why it declares an explicit
// identity toStored/fromStored pair per the display!=storage law.
inline const KnobScale& echoBoostVolume() {
  // STATIC like every other face: returning a reference to a local dangles
  // the moment the tile binds the pointer into its knobs (the standalone
  // "enable Echo Boost" crash).
  static const KnobScale s = [] {
    KnobScale c = linear(0, 10, {}, 1);
    c.toStored = [](double n) { return n; };  // identity storage (knob position)
    c.fromStored = [](double d) { return d; };
    return c;
  }();
  return s;
}
// Echo Boost trim faces: +/-12 dB over the stored 0..1 position (0.5 = 0 dB).
inline const KnobScale& echoBoostTrim() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double v) { return (juce::jlimit(0.0, 1.0, v) - 0.5) * 24.0; };
    c.fromDisplay = [](double d) { return 0.5 + juce::jlimit(-12.0, 12.0, d) / 24.0; };
    c.toStored = [](double n) { return n; };  // identity storage (0..1 position)
    c.fromStored = [](double d) { return d; };
    c.format = [](double v) {
      const double db = (juce::jlimit(0.0, 1.0, v) - 0.5) * 24.0;
      if (std::fabs(db) < 0.05) return juce::String("0 dB");
      return juce::String(db > 0 ? "+" : "") + juce::String(db, 1) + " dB";
    };
    c.editText = c.format;
    return c;
  }();
  return s;
}
// Echo Boost tone-mode select: 3 detents read left-to-right Dark / Mid /
// Brt. The ENGINE stores 0 = Bright, 1 = Mid, 2 = Dark (EchoBoost.h
// kNumToneModes); the gallery's Tone control is a Dark|Mid|Brt cycle strip
// (EffectTile.cpp). This face carries the UI-side swap so the strip and any
// knob share one order: display detent 0 (Dark) -> stored 2, detent 1 (Mid) ->
// stored 1, detent 2 (Brt) -> stored 0. The STORED values are unchanged, so
// saved projects keep sounding identical (no DSP change).
inline const KnobScale& echoBoostMode() {
  static const KnobScale s = [] {
    const int n = 2;
    auto idx = [n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? 0 : (i > n ? n : i);
    };
    const char* names[3] = {"Dark", "Mid", "Brt"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    // UI-side swap: display detent (Dark=0 .. Brt=2) -> engine stored
    // (Bright=0 .. Dark=2). Storage itself is untouched.
    c.toStored = [idx](double v) { return (double)(2 - idx(v)); };
    c.fromStored = [n](double d) {
      int st = (int)std::lround(d);
      if (st < 0) st = 0;
      if (st > 2) st = 2;
      return (2 - st) / (double)n;
    };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > n ? names[n] : names[i]);
    };
    c.editText = c.format;
    c.steps = 3;
    return c;
  }();
  return s;
}
// Echo Boost output-load Style select: 3 detents Vint / Mod / Hifi, stored
// 0..2. The engine stores 0 = 68k (the pedal's own loading, "Vint"), 1 = 1M
// ("Mod"), 2 = none / open ("Hifi") -- EchoBoost.h kNumLoads. DIRECT mapping
// (no swap): display detent == stored value. A pure relabel of the old
// 68k/1M/None selector; the DSP is unchanged.
inline const KnobScale& echoBoostOutputLoad() {
  static const KnobScale s = [] {
    const int n = 2;
    auto idx = [n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? 0 : (i > n ? n : i);
    };
    const char* names[3] = {"Vint", "Mod", "Hifi"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };
    c.fromStored = [n](double d) { return d / n; };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > n ? names[n] : names[i]);
    };
    c.editText = c.format;
    c.steps = 3;
    return c;
  }();
  return s;
}
// Echo Boost trim-link: 2 stops (Off/Link), stored 0/1. The gallery control
// is now a 0/1 toggle BUTTON in the tile header (the tapeTog* pattern,
// EffectTile.cpp), not a detent knob; this face stays as the stored-semantics
// reference (Off=0, Link=1) and the readout label source.
inline const KnobScale& echoBoostTrimLink() {
  static const KnobScale s = [] {
    const char* names[2] = {"Off", "Link"};
    KnobScale c;
    c.toDisplay = [](double v) { return std::lround(juce::jlimit(0.0, 1.0, v)); };
    c.fromDisplay = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    c.toStored = [](double v) { return v >= 0.5 ? 1.0 : 0.0; };
    c.fromStored = [](double d) { return d >= 0.5 ? 1.0 : 0.0; };
    c.format = [names](double v) { return juce::String(v >= 0.5 ? names[1] : names[0]); };
    c.editText = c.format;
    c.steps = 2;
    return c;
  }();
  return s;
}

inline const KnobScale& fraction01() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// BBD Delay Time face: STORES the engine's 0..1 normalised fraction (the
// engine clamps to [0,1] and maps it to samples internally), DISPLAYS the
// delay in ms over 0..2000 (ms = t·2000) -- the engine's 2 s delay line
// (BbdDelay.cpp setParams: delaySamples = t·2·sampleRate, so t=1 is 2.0 s).
// The storage pair stays identity 0..1 so a resync never snaps.
inline const KnobScale& bbdDelayTimeMs() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n * 2000.0; };
    c.fromDisplay = [](double d) { return d / 2000.0; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 2000.0)) + " ms"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 2000.0)); };
    return c;
  }();
  return s;
}
// BBD Delay Fb face: 0..100% knob mapped LINEARLY to loop gain 0..0.99
// (BbdDelay.cpp setParams: feedbackGain = min(0.99, f·0.99)). The top is
// 0.99, NOT 1.0 -- a gain-1.0 loop is marginally stable and rings forever;
// 0.99 keeps the loop strictly decaying while giving a long tail
// (0.99^n -> ~100+ audible repeats). The storage pair stays identity 0..1
// so a resync never snaps.
inline const KnobScale& bbdDelayFeedback() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}
// BBD Chorus Stages face: 5 detents (512/1024/2048/4096/8192) stored as the
// 0..1 normalised fraction (stagesFromParam: 512 << lround(v*4)). The knob
// clicks between the five + the readout shows the stage count (not a %).
inline const KnobScale& bbdStages() {
  static const KnobScale s = [] {
    const int n = 4;  // 5 detents -> normalised 0, .25, .5, .75, 1
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    const int stages[5] = {512, 1024, 2048, 4096, 8192};
    KnobScale c;
    c.toStored = [idx](double v) { return (double)idx(v) / n; };
    c.fromStored = [](double d) { return d; };
    c.format = [stages, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? "512" : (i > 4 ? "8192" : std::to_string(stages[i]));
    };
    c.editText = c.format;
    c.steps = 5;  // the knob clicks between the five
    return c;
  }();
  return s;
}
// BBD Chorus Wave face: 5 detents (Sine/Square/Saw/Ramp/Triangle) stored as the
// 0..1 normalised fraction (applyParams: lround(wave*4) -> 0..4 index). The
// knob clicks between the five + the readout shows the wave name (not a %).
inline const KnobScale& bbdWave() {
  static const KnobScale s = [] {
    const int n = 4;  // 5 detents -> normalised 0, .25, .5, .75, 1
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    const char* names[5] = {"Sine", "Square", "Saw", "Ramp", "Tri"};
    KnobScale c;
    c.toStored = [idx, n](double v) { return (double)idx(v) / n; };
    c.fromStored = [](double d) { return d; };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > 4 ? names[4] : names[i]);
    };
    c.editText = c.format;
    c.steps = 5;
    return c;
  }();
  return s;
}
// C-1 Chorus Vibrato Rate face: STORES the engine's 0..1 normalised fraction
// (the engine maps it to 0.5..8 Hz internally, C1Chorus.h), DISPLAYS the rate
// in Hz (Hz = 0.5 + n*7.5, one decimal). The storage pair stays identity 0..1
// so a resync never snaps (the bbdDelayTimeMs pattern).
inline const KnobScale& c1VibRateHz() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return 0.5 + juce::jlimit(0.0, 1.0, n) * 7.5; };
    c.fromDisplay = [](double d) { return (juce::jlimit(0.5, 8.0, d) - 0.5) / 7.5; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) {
      return juce::String(0.5 + juce::jlimit(0.0, 1.0, n) * 7.5, 1) + " Hz";
    };
    c.editText = [](double n) {
      return juce::String(0.5 + juce::jlimit(0.0, 1.0, n) * 7.5, 1);
    };
    return c;
  }();
  return s;
}

// C-1 Chorus Stereo Spread face: identity 0..1 storage (the engine smooths
// it dip-free -- C1Chorus.cpp spreadSmooth_) with the fraction01 "%" readout
// (the sibling spread/width convention: uniModSpread, juneChorusWidth).
// 0 = summed dry+wet (mono-safe), 1 = hard-panned dry-left/wet-right (the
// factory default). Continuous since the spc-1797562717247 wave replaced the
// tapA On/Off toggle with this knob.
inline const KnobScale& c1Spread() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return n; };
    c.fromDisplay = [](double d) { return d; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) { return juce::String(juce::roundToInt(n * 100.0)) + "%"; };
    c.editText = [](double n) { return juce::String(juce::roundToInt(n * 100.0)); };
    return c;
  }();
  return s;
}

// Tape Echo Age face: 3 detents (New / Used / Old) stored as the 0/1/2 int
// the engine reads (the 0..2 scale the other knobs don't have); the knob
// clicks between the three and the readout says the name.
inline const KnobScale& tapeEchoAge() {
  static const KnobScale s = [] {
    const int n = 2;
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    const char* names[3] = {"New", "Used", "Old"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };
    c.fromStored = [n](double d) { return d / n; };
    c.format = [names, n](double v) {
      int i = (int)std::lround(v * n);
      return i < 0 ? names[0] : (i > n ? names[n] : names[i]);
    };
    c.editText = c.format;
    c.steps = 3;
    return c;
  }();
  return s;
}
// Tape Echo Detune face: 0..1 -> -3.0..+3.0 % tape speed offset, centre
// (0.5) = 0 % = true speed. The readout is signed with one decimal ("-2.4 %",
// "+0.0 %", "+3.0 %").
inline const KnobScale& tapeEchoDetune() {
  static const KnobScale s = [] {
    KnobScale c;
    const auto pct = [](double n) { return (n - 0.5) * 6.0; };
    c.toDisplay = pct;
    c.fromDisplay = [](double d) { return 0.5 + juce::jlimit(-3.0, 3.0, d) / 6.0; };
    c.toStored = [](double n) { return n; };    // identity storage (0..1)
    c.fromStored = [](double d) { return d; };
    c.format = [pct](double n) {
      const double v = pct(n);
      return (v >= 0.0 ? juce::String("+") : juce::String()) +
             labels::toFixed(v, 1) + " %";
    };
    c.editText = [pct](double n) { return labels::toFixed(pct(n), 1); };
    return c;
  }();
  return s;
}
// Tape Echo Time face: the engine stores 0..1 tape speed with SLOW at 0
// (rate=0 -> 500 ms) and FAST at 1 (rate=1 -> 40 ms), but the knob is
// REVERSED: LEFT = fast (40 ms), RIGHT = slow (500 ms). The display is linear
// over 40..500 ms; the storage pair flips the position (toStored =
// 1.0 - (ms - 40.0) / (500.0 - 40.0)) so the stored param keeps its existing
// meaning bit-for-bit.
inline const KnobScale& tapeEchoRateMs() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return 40.0 + juce::jlimit(0.0, 1.0, n) * 460.0; };
    c.fromDisplay = [](double d) { return (juce::jlimit(40.0, 500.0, d) - 40.0) / 460.0; };
    c.toStored = [](double n) {
      const double ms = 40.0 + juce::jlimit(0.0, 1.0, n) * 460.0;
      return 1.0 - (ms - 40.0) / (500.0 - 40.0);
    };
    c.fromStored = [](double d) { return 1.0 - juce::jlimit(0.0, 1.0, d); };
    c.format = [](double n) {
      return juce::String(juce::roundToInt(40.0 + juce::jlimit(0.0, 1.0, n) * 460.0)) + " ms";
    };
    c.editText = [](double n) {
      return juce::String(juce::roundToInt(40.0 + juce::jlimit(0.0, 1.0, n) * 460.0));
    };
    return c;
  }();
  return s;
}
// Studio Chorus Rate face: the chorus LFO rate, a log map over 0.01..20 Hz
// (the 0..1 stored value the engine reads); the readout says the Hz.
inline const KnobScale& studioChorusRate() {
  static const KnobScale s = detail::makeLogScale(0.01, 20.0, "Hz", 2);
  return s;
}
// Studio Chorus Tone face: the chorus input high-pass, a log map over
// 80..8000 Hz (the 0..1 stored value the engine reads); the readout says the
// Hz.
inline const KnobScale& studioChorusTone() {
  static const KnobScale s = detail::makeLogScale(80.0, 8000.0, "Hz", 0);
  return s;
}
// Studio Chorus Delay face: the base/centre delay, a log map over 2..35 ms
// (the 0..1 stored value the engine reads: 2*17.5^u ms); the readout says the
// ms. 0.5 lands on ~8 ms (the natural chorus centre).
inline const KnobScale& studioChorusDelay() {
  static const KnobScale s = detail::makeLogScale(2.0, 35.0, "ms", 0);
  return s;
}
// Studio Chorus HPF face: the wet low-cut, a log map over 20..500 Hz (the 0..1
// stored value the engine reads); 0 = 20 Hz = bypass. The readout says the Hz.
inline const KnobScale& studioChorusHpf() {
  static const KnobScale s = detail::makeLogScale(20.0, 500.0, "Hz", 0);
  return s;
}
// Uni-Mod Speed face: the lamp LFO rate on the engine's speed law
// (UniMod.h kSpeedFloorHz = 0.05, kSpeedCeilHz = 7.6, kSpeedCurve = 0.746 --
// rateHz = floor * (ceil/floor)^(n^curve), noon ~1 Hz). The constants are
// duplicated here because this header stays engine-free; uni_mod_tests pins
// the two laws together. STORAGE is the 0..1 normalised value (identity):
// the engine reads the normalised knob, not Hz.
inline const KnobScale& uniModSpeed() {
  static const KnobScale s = [] {
    constexpr double kFloor = 0.05, kCeil = 7.6, kCurve = 0.746;
    KnobScale c = make(
        [](double n) {
          const double u = juce::jlimit(0.0, 1.0, n);
          return kFloor * std::pow(kCeil / kFloor, std::pow(u, kCurve));
        },
        [](double d) {
          const double hz = juce::jlimit(kFloor, kCeil, d);
          return std::pow(std::log(hz / kFloor) / std::log(kCeil / kFloor), 1.0 / kCurve);
        },
        "Hz", 2);
    c.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    c.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    return c;
  }();
  return s;
}
// Vibrato Rate face: the engine's TWO-SEGMENT log law (Vibrato.cpp
// rateHzFrom01): 0..0.5 -> 0.1..1.6 Hz, 0.5..1 -> 1.6..10 Hz (noon = 1.6 Hz).
// The display must mirror the engine curve exactly or the readout lies; the
// storage pair stays identity 0..1.
inline const KnobScale& vibratoRate() {
  static const KnobScale s = [] {
    KnobScale c = make(
        [](double n) {
          const double u = juce::jlimit(0.0, 1.0, n);
          return u <= 0.5 ? 0.1 * std::pow(16.0, 2.0 * u)
                          : 1.6 * std::pow(6.25, 2.0 * (u - 0.5));
        },
        [](double d) {
          const double hz = juce::jlimit(0.1, 10.0, d);
          return hz <= 1.6 ? std::log(hz / 0.1) / (2.0 * std::log(16.0))
                           : 0.5 + std::log(hz / 1.6) / (2.0 * std::log(6.25));
        },
        "Hz", 2);
    c.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    c.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    return c;
  }();
  return s;
}
// Vibrato Time face: STORES the engine's 0..1 normalised fraction (the engine
// clamps and maps to 2..14 ms internally, Vibrato.cpp prepare), DISPLAYS the
// base delay in ms. The storage pair stays identity 0..1 so a resync never
// snaps (the bbdDelayTimeMs pattern).
inline const KnobScale& vibratoTime() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double n) { return 2.0 + juce::jlimit(0.0, 1.0, n) * 12.0; };
    c.fromDisplay = [](double d) { return (juce::jlimit(2.0, 14.0, d) - 2.0) / 12.0; };
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [](double n) {
      const double ms = 2.0 + juce::jlimit(0.0, 1.0, n) * 12.0;
      return juce::String(ms, 1) + " ms";
    };
    c.editText = [](double n) {
      return juce::String(2.0 + juce::jlimit(0.0, 1.0, n) * 12.0, 1);
    };
    return c;
  }();
  return s;
}
// Vibrato Tone face: the engine's log wet-LP law (Vibrato.cpp:
// cutoff = 2 kHz * 10^tone, 2..20 kHz) -- HIGH = BRIGHTER (the user ruling;
// the OPPOSITE direction of the chorus blocks' tone knob). Displays Hz.
inline const KnobScale& vibratoTone() {
  static const KnobScale s = [] {
    KnobScale c = make(
        [](double n) { return 2000.0 * std::pow(10.0, juce::jlimit(0.0, 1.0, n)); },
        [](double d) {
          const double hz = juce::jlimit(2000.0, 20000.0, d);
          return std::log10(hz / 2000.0);
        },
        "Hz", 0);
    c.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    c.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    c.format = [](double n) {
      const double hz = 2000.0 * std::pow(10.0, juce::jlimit(0.0, 1.0, n));
      return hz >= 10000.0 ? juce::String(juce::roundToInt(hz / 1000.0)) + " kHz"
                           : juce::String(juce::roundToInt(hz)) + " Hz";
    };
    c.editText = [](double n) {
      return juce::String(juce::roundToInt(
          2000.0 * std::pow(10.0, juce::jlimit(0.0, 1.0, n))));
    };
    return c;
  }();
  return s;
}
// Phaser Rate face: a two-segment log (0.05 .. 0.5 .. 5.0 Hz) stored as the
// 0..1 face the engine reads (Phaser::rateHzFrom01 maps it identically, so the
// readout never snaps against the engine); noon (0.5) = 0.5 Hz. The storage
// pair stays identity 0..1.
inline const KnobScale& phaserRate() {
  static const KnobScale s = [] {
    KnobScale c = make(
        [](double n) {
          const double u = juce::jlimit(0.0, 1.0, n);
          return u <= 0.5 ? 0.05 * std::pow(10.0, 2.0 * u)
                          : 0.5 * std::pow(10.0, 2.0 * (u - 0.5));
        },
        [](double d) {
          const double hz = juce::jlimit(0.05, 5.0, d);
          return hz <= 0.5 ? std::log(hz / 0.05) / (2.0 * std::log(10.0))
                           : 0.5 + std::log(hz / 0.5) / (2.0 * std::log(10.0));
        },
        "Hz", 2);
    c.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    c.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    return c;
  }();
  return s;
}
// Phaser Feedback face: STORES the engine's 0..1 bipolar face (noon 0.5 = the
// purest notches; the engine maps it to a +/-0.9 loop gain via
// (2*face-1)*kPhaserFbMax), DISPLAYS the signed percentage (-90% .. 0% ..
// +90%): noon = 0% (purest notches), up = resonance, down = peak/inversion.
// The storage pair stays identity 0..1 so a resync never snaps (the
// delayFeedback / semitones pattern).
inline const KnobScale& phaserFeedback() {
  static const KnobScale s = [] {
    KnobScale c;
    const auto bp = [](double n) { return (2.0 * n - 1.0) * 90.0; };
    const auto text = [bp](double n) {
      const int whole = juce::roundToInt(bp(n));
      return ((whole > 0) ? "+" : "") + juce::String(whole);
    };
    c.toDisplay = bp;
    c.fromDisplay = [](double d) {
      return juce::jlimit(0.0, 1.0, (d / 90.0 + 1.0) / 2.0);
    };
    // STORAGE is the engine's 0..1 bipolar FACE (noon 0.5 = purest notches),
    // NOT the signed percentage shown above -- without this split the tile
    // would write the -90..+90 display straight into the 0..1 param (the
    // KnobScale toStored-null fallback is toDisplay, so the split is
    // load-bearing). Identity 0..1 so a resync never snaps.
    c.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    c.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    c.format = [text](double n) { return text(n) + "%"; };
    c.editText = [text](double n) { return text(n).trimCharactersAtStart("+"); };
    return c;
  }();
  return s;
}
// --- Auto Wah faces: the engine reads the 0..1 FACE the engine maps with the
// identical single-segment log laws (AutoWah::attackMsFrom01 /
// releaseMsFrom01 / minHzFrom01 / maxHzFrom01 / qFrom01), so makeLogScale
// (identity storage) keeps the readout from ever snapping against the engine.
// The defaults land on: attack 10 ms, release 160 ms, min 300 Hz, max 2400 Hz,
// Q 4.5.
inline const KnobScale& autoWahSensitivity() {
  return fraction01();  // identity 0..1, "%" readout (the drive fraction)
}
inline const KnobScale& autoWahAttack() {
  static const KnobScale s = detail::makeLogScale(1.0, 100.0, "ms", 1);
  return s;
}
inline const KnobScale& autoWahRelease() {
  static const KnobScale s = detail::makeLogScale(20.0, 800.0, "ms", 0);
  return s;
}
inline const KnobScale& autoWahMinFreq() {
  static const KnobScale s = detail::makeLogScale(120.0, 1200.0, "Hz", 0);
  return s;
}
inline const KnobScale& autoWahMaxFreq() {
  static const KnobScale s = detail::makeLogScale(800.0, 5000.0, "Hz", 0);
  return s;
}
inline const KnobScale& autoWahResonance() {
  static const KnobScale s = detail::makeLogScale(0.7, 12.0, "Q", 1);
  return s;
}
// Rack Delay Time face: a continuous 20-400 ms delay time stored as the 0..1
// normalised value the engine reads; the readout says the ms.
inline const KnobScale& rackDelayTime() {
  static const KnobScale s = [] {
    KnobScale c = make([](double n) { return 10.0 + juce::jlimit(0.0, 1.0, n) * 1490.0; },
                       [](double d) { return (juce::jlimit(10.0, 1500.0, d) - 10.0) / 1490.0; },
                       "ms", 0);
    // STORAGE is the 0..1 normalised value the engine clamps to (NOT the ms
    // shown above) -- without the split the tile would write the ms display
    // (10..1500) straight into the 0..1 param.
    c.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    c.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    // Readout: whole ms when integral, one decimal otherwise (1500 ms needs no
    // decimal; the style matches the old 20..400 ms face).
    auto msText = [](double n) {
      const double ms = 10.0 + juce::jlimit(0.0, 1.0, n) * 1490.0;
      const double whole = juce::roundToInt(ms);
      return std::abs(ms - whole) < 0.05 ? juce::String((int)whole) : juce::String(ms, 1);
    };
    c.format = [msText](double n) { return msText(n) + " ms"; };
    c.editText = [msText](double n) { return msText(n); };
    return c;
  }();
  return s;
}
// Rack Delay Mod Rate face: the LFO wobble speed in real Hz (0.01..1.0). The
// 2-decade span is LOG (house pattern, like modRateHz) -- a linear knob would
// make the useful low end a sliver. The display domain IS the stored domain
// (a real-unit store, like modRateHz), so no toStored/fromStored override is
// needed; the engine reads the value in Hz.
inline const KnobScale& rackDelayModRate() {
  static const KnobScale s = [] {
    auto hz = [](double n) {
      return 0.01 * std::pow(100.0, juce::jlimit(0.0, 1.0, n));
    };
    KnobScale c = make(
        hz,
        [](double d) {
          return std::log(std::max(d, 0.01) / 0.01) / std::log(100.0);
        },
        "Hz", 2);
    // Readout: 2 decimals by default (the minimum reads cleanly "0.01 Hz",
    // the 0.05 Hz default reads "0.05 Hz"); 3 decimals inside the low decade
    // only when 2 would lose the value (0.015 Hz reads "0.015", not the
    // ambiguous "0.01"). The 1e-4 tolerance absorbs the float32 knob-position
    // rounding (a true 3rd decimal moves v*100 from an integer by >= 0.01).
    auto hzText = [hz](double n) {
      const double v = hz(n);
      const bool needs3 = v < 0.1 &&
          std::fabs(v * 100.0 - std::round(v * 100.0)) > 1e-4;
      return labels::toFixed(v, needs3 ? 3 : 2);
    };
    c.format = [hzText](double n) { return hzText(n) + " Hz"; };
    c.editText = [hzText](double n) { return hzText(n); };
    return c;
  }();
  return s;
}
// Rack Delay Drive face: +0..+12 dB input gain, stored as the 0..1 value the
// engine reads (gain = pow(10, 0.6 * stored)). The readout says the dB.
inline const KnobScale& rackDelayDrive() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return 12.0 * juce::jlimit(0.0, 1.0, n); },
                       [](double d) { return juce::jlimit(0.0, 12.0, d) / 12.0; }, "dB", 1);
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    return k;
  }();
  return s;
}
// Rack Delay High face: HP cutoff 20..200 Hz, stored 0..1 (1/3 = 80 Hz).
inline const KnobScale& rackDelayHigh() {
  static const KnobScale s = [] {
    KnobScale k = make([](double n) { return 20.0 + juce::jlimit(0.0, 1.0, n) * 180.0; },
                       [](double d) { return (juce::jlimit(20.0, 200.0, d) - 20.0) / 180.0; },
                       "Hz", 0);
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    return k;
  }();
  return s;
}
// Rack Delay Dark face: LP cutoff 2..12 kHz, stored 0..1 (0.7 = 9 kHz).
inline const KnobScale& rackDelayDark() {
  static const KnobScale s = [] {
    auto toFreq = [](double n) { return 2000.0 + juce::jlimit(0.0, 1.0, n) * 10000.0; };
    KnobScale k;
    k.toDisplay = toFreq;
    k.fromDisplay = [](double d) { return (juce::jlimit(2000.0, 12000.0, d) - 2000.0) / 10000.0; };
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    k.format = [toFreq](double n) { return juce::String(toFreq(n) / 1000.0, 1) + " kHz"; };
    k.editText = [toFreq](double n) { return juce::String(toFreq(n) / 1000.0, 1); };
    return k;
  }();
  return s;
}
// Rack Delay Bits face: 4 detents = 8/12/16/24-bit A/D depth, stored as the
// 0/1/2/3 value the engine reads. The knob clicks between the four + shows
// the depth. 24 = transparent (the engine is float32 = 24-bit mantissa).
inline const KnobScale& rackDelayBits() {
  static const KnobScale s = [] {
    const int n = 3;  // 4 detents -> normalised 0, 1/3, 2/3, 1
    auto idx = [n](double v) { int i = (int)std::lround(v * n); return i < 0 ? 0 : (i > 3 ? 3 : i); };
    const char* labels4[4] = {"8", "12", "16", "24"};
    KnobScale c;
    c.toDisplay = [n](double v) { return std::lround(v * n); };  // 0..3
    c.fromDisplay = [n](double d) { return d / n; };
    c.toStored = [idx](double v) { return (double)idx(v); };  // 0/1/2/3 (the stored value)
    c.fromStored = [n](double d) { return juce::jlimit(0.0, 3.0, d) / n; };
    c.format = [labels4, idx](double v) { return labels4[idx(v)]; };
    c.editText = c.format;
    c.steps = 4;  // the knob clicks between the four
    return c;
  }();
  return s;
}
// Rack Reverb Decay face: the comb feedback 0.25..0.95 (tail length), stored
// 0..1. The readout shows the STORED 0..1 value as a % (0-100%), NOT the
// mapped feedback -- the wrapper maps stored 0..1 to 0.25..0.95 internally,
// so the knob reads the normalised value the engine stores (0% = 0.25, 100% = 0.95).
inline const KnobScale& rackReverbDecay() {
  static const KnobScale s = [] {
    auto toFb = [](double n) { return 0.25 + juce::jlimit(0.0, 1.0, n) * 0.70; };
    KnobScale k = make(toFb,
                       [](double d) { return (juce::jlimit(0.25, 0.95, d) - 0.25) / 0.70; },
                       "%", 0);
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    // Readout: the stored 0..1 value as a whole-number % (0.267 -> "27%"),
    // NOT the mapped 0.25-0.95 feedback the wrapper applies internally.
    auto pct = [](double n) { return juce::String(juce::roundToInt(juce::jlimit(0.0, 1.0, n) * 100.0)); };
    k.format = [pct](double n) { return pct(n) + "%"; };
    k.editText = pct;
    return k;
  }();
  return s;
}
// Rack Reverb Damp face: the comb high-frequency damping cutoff 5-10 kHz,
// stored 0..1 (0.5 = 7.5 kHz, the Room preset).
inline const KnobScale& rackReverbDamp() {
  static const KnobScale s = [] {
    auto toFreq = [](double n) { return 5000.0 + juce::jlimit(0.0, 1.0, n) * 5000.0; };
    KnobScale k;
    k.toDisplay = toFreq;
    k.fromDisplay = [](double d) { return (juce::jlimit(5000.0, 10000.0, d) - 5000.0) / 5000.0; };
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    k.format = [toFreq](double n) { return juce::String(toFreq(n) / 1000.0, 1) + " kHz"; };
    k.editText = [toFreq](double n) { return juce::String(toFreq(n) / 1000.0, 1); };
    return k;
  }();
  return s;
}
// Rack Reverb Pre face: the pre-delay 0-80 ms, stored 0..1.
inline const KnobScale& rackReverbPre() {
  static const KnobScale s = [] {
    auto toMs = [](double n) { return 80.0 * juce::jlimit(0.0, 1.0, n); };
    KnobScale k = make(toMs, [](double d) { return juce::jlimit(0.0, 80.0, d) / 80.0; }, "ms", 0);
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    k.format = [toMs](double n) { return juce::String(juce::roundToInt(toMs(n))) + " ms"; };
    k.editText = [toMs](double n) { return juce::String(juce::roundToInt(toMs(n))); };
    return k;
  }();
  return s;
}
// Rack Reverb Diffuse face: the allpass feedback 0.50..0.90 (diffusion
// density), stored 0..1. The readout shows the raw 0.50-0.90 value.
inline const KnobScale& rackReverbDiffuse() {
  static const KnobScale s = [] {
    auto toFb = [](double n) { return 0.50 + juce::jlimit(0.0, 1.0, n) * 0.40; };
    KnobScale k = make(toFb,
                       [](double d) { return (juce::jlimit(0.50, 0.90, d) - 0.50) / 0.40; },
                       "", 2);
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    k.format = [toFb](double n) { return juce::String(toFb(n), 2); };
    k.editText = [toFb](double n) { return juce::String(toFb(n), 2); };
    return k;
  }();
  return s;
}
// Rack Reverb Size face: the comb base delay 5-40 ms (the comb count follows
// 4..12 from the same 0..1 value in the engine), stored 0..1. The readout
// says the ms.
inline const KnobScale& rackReverbSize() {
  static const KnobScale s = [] {
    auto toMs = [](double n) { return 5.0 + juce::jlimit(0.0, 1.0, n) * 35.0; };
    KnobScale k = make(toMs,
                       [](double d) { return (juce::jlimit(5.0, 40.0, d) - 5.0) / 35.0; },
                       "ms", 1);
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    k.format = [toMs](double n) { return juce::String(toMs(n), 1) + " ms"; };
    k.editText = [toMs](double n) { return juce::String(toMs(n), 1); };
    return k;
  }();
  return s;
}
// Rack Reverb Dark face: the output low-pass 6-12 kHz, stored 0..1 (0.16667 =
// 7.0 kHz, the Hall default cutoff).
inline const KnobScale& rackReverbDark() {
  static const KnobScale s = [] {
    auto toFreq = [](double n) { return 6000.0 + juce::jlimit(0.0, 1.0, n) * 6000.0; };
    KnobScale k;
    k.toDisplay = toFreq;
    k.fromDisplay = [](double d) { return (juce::jlimit(6000.0, 12000.0, d) - 6000.0) / 6000.0; };
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    k.format = [toFreq](double n) { return juce::String(toFreq(n) / 1000.0, 1) + " kHz"; };
    k.editText = [toFreq](double n) { return juce::String(toFreq(n) / 1000.0, 1); };
    return k;
  }();
  return s;
}
// Rack Reverb HP face: the output high-pass 20-500 Hz, stored 0..1
// (0.125 = 80 Hz, the stock cutoff).
inline const KnobScale& rackReverbHp() {
  static const KnobScale s = [] {
    auto toFreq = [](double n) { return 20.0 + juce::jlimit(0.0, 1.0, n) * 480.0; };
    KnobScale k = make(toFreq,
                       [](double d) { return (juce::jlimit(20.0, 500.0, d) - 20.0) / 480.0; },
                       "Hz", 0);
    k.toStored = [](double n) { return juce::jlimit(0.0, 1.0, n); };
    k.fromStored = [](double d) { return juce::jlimit(0.0, 1.0, d); };
    k.format = [toFreq](double n) { return juce::String(juce::roundToInt(toFreq(n))) + " Hz"; };
    k.editText = [toFreq](double n) { return juce::String(juce::roundToInt(toFreq(n))); };
    return k;
  }();
  return s;
}
// Tape delay signature: 4 detents = 1..4 heads (normalised 0, 1/3, 2/3, 1),
// the same map as Delay::headsFromNormalized -- the knob readout and the DSP
// must name the same head count.
inline const KnobScale& delayHeads() {
  static const KnobScale s = [] {
    KnobScale c;
    static constexpr int kHeads[4] = {1, 2, 3, 4};
    const auto index =
        [](double n) { return juce::jlimit(0, 3, juce::roundToInt(juce::jlimit(0.0, 1.0, n) * 3)); };
    c.toDisplay = [index](double n) { return kHeads[index(n)]; };
    // Snaps typed values to the nearest detent.
    c.fromDisplay = [](double d) { return d <= 1.5 ? 0.0 : d <= 2.5 ? 1.0 / 3 : d <= 3.5 ? 2.0 / 3 : 1.0; };
    // STORAGE is the normalised 0..1 fraction the engine clamps to (kMinSig..
    // kMaxSig) -- NOT the head count shown above. Without this split the tile
    // wrote toDisplay(v) (1..4) into a 0..1 param -> clamped to 1.0 -> the knob
    // snapped back to max on resync (the 2026-10-06 Heads glitch).
    c.toStored = [](double n) { return n; };
    c.fromStored = [](double d) { return d; };
    c.format = [index](double n) { return juce::String(kHeads[index(n)]); };
    c.editText = [index](double n) { return juce::String(kHeads[index(n)]); };
    c.steps = 4;  // the knob clicks between the four head counts
    return c;
  }();
  return s;
}

// ---- NAM Amp (amp control chain, see effects/amphead/) --------------------
// Graphic-EQ band gain: +-10 dB, 0 = flat (same shape as the 6-band EQ face
// but the narrower +-10 dB window).
inline const KnobScale& ampEqDb() {
  static const KnobScale s = linear(-10.0, 10.0, "dB", 1);
  return s;
}
// Input voicing filter: three detents, stored as the 0..2 mode index
// (Neutral / Warm / Bright) the chain's setMode() consumes.
inline const KnobScale& ampFilterMode() {
  static const char* const names[3] = {"Neutral", "Warm", "Bright"};
  static const KnobScale s = [] {
    const int n = 2;  // 3 detents -> normalised 0, 1/2, 1
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::round(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = n + 1;
    return c;
  }();
  return s;
}
// Tone-stack amp circuit: thirty-six detents, stored as the 0..35 circuit
// index the chain's setStyle() consumes (Generic = the plain 3-band EQ, then
// the 35 real amp tone stacks). Order mirrors allToneStacks() exactly.
inline const KnobScale& ampToneStackStyle() {
  static const char* const names[36] = {
      "Generic", "BF TMB", "BF TB", "BF PRN", "Pro J", "Blond",
      "Brownface", "TWD BMAN", "TWD DLX (Bright)", "TWD DLX (Normal)", "TWD PRN",
      "TWD PRN2", "TWD Era", "TWD WP", "D Jazz", "D Rock",
      "Brit 45", "Brit Plexi", "Brit 800", "Bogged OD", "RUS-60",
      "RUS-100H", "VX Chime", "Peerless 30", "HW DR", "HW CP",
      "Tangy 15", "Super Hi-Gain", "Rec Hi-Gain", "Pea50 Hi-Gain", "JP Bass",
      "Amped Bass", "Tilt", "Seesaw", "Bell", "Console 73"};
  static const KnobScale s = [] {
    const int n = 35;  // 36 detents -> normalised 0, 1/35 .. 35/35
    auto idx = [n](double v) { int i = (int)std::round(v * n); return i < 0 ? 0 : (i > n ? n : i); };
    KnobScale c;
    c.toDisplay = [n](double v) { return std::round(v * n); };
    c.fromDisplay = [n](double d) { return d / n; };
    c.format = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.editText = [n, idx](double v) { return juce::String(names[idx(v)]); };
    c.steps = n + 1;
    return c;
  }();
  return s;
}
// Tone-stack placement: two detents (pre/post the model). The chain stores
// 0/1 (setPre(value > 0.5)) — the stored value is exactly 0 or 1, the way
// the handler clamps it.
inline const KnobScale& ampToneStackPre() {
  static const KnobScale s = [] {
    KnobScale c;
    c.toDisplay = [](double v) { return v > 0.5 ? 1.0 : 0.0; };
    c.fromDisplay = [](double d) { return d > 0.0 ? 1.0 : 0.0; };
    c.format = [](double v) { return v > 0.5 ? "Post" : "Pre"; };
    c.editText = [](double v) { return v > 0.5 ? "post" : "pre"; };
    c.steps = 2;
    return c;
  }();
  return s;
}
// Tone-stack band level: the classic 0..10 guitar-knob window (5 = flat),
// stored in the same units the engine clamps to (setBandGain 0..10).
inline const KnobScale& ampToneStackBand() {
  static const KnobScale s = linear(0.0, 10.0, "", 1);
  return s;
}

}  // namespace scales
}  // namespace t3k::ui
