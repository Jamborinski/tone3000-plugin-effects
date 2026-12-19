// Stress8Ranges.h — the 'Stress-8' stereo compressor's shared parameter
// law table. Framework-free (no JUCE, no engine includes) so the engine,
// the wrapper, the processor state and the UI knob readouts all read ONE
// spelling of every face->unit law. Precedent:studiocompressor/ScModeRanges.h.
//
// Face convention: every continuous control is stored and moved as a
// normalised 0..1 face; the engine maps faces to real units here and the
// UI readouts invert the same laws for display. The discrete choices are
// plain int indices into the name tables below — the ints are the
// save-compat contract and are never renumbered (append-only).
//
// Anti-drift: the static_asserts at the bottom pin the table endpoints to
// the engine's own constants, so a law that drifts from the DSP fails the
// build instead of silently mis-displaying.

#pragma once

#include <cmath>

namespace stress8
{

// ---------------------------------------------------------------------------
// Face -> unit law kinds (same vocabulary as the studio-compressor table).
// ---------------------------------------------------------------------------
enum class S8MapKind
{
    Percent,   // display = face * 100 %
    Linear,    // display = lo + face * (hi - lo)
    Log,       // display = lo * (hi / lo) ^ face (logarithmic skew)
    Detent,    // display = round(face * positions) over `positions` steps
};

// Plain aggregate (no default member initializers, engine POD style -- the
// ScParamRange precedent): every kS8* row below initializes all five fields
// explicitly, so defaults would be documentation only.
struct S8ParamRange {
  S8MapKind kind;             // how face -> real units maps
  double lo;                  // real-unit endpoint at face 0
  double hi;                  // real-unit endpoint at face 1
  int detents;                // Detent: steps above position 0 (unused: 0)
  bool faceInverted;          // engine reads the 1 - face (unused: false)
};

// ---------------------------------------------------------------------------
// Continuous-control laws. Order here is documentation only; the fields are
// addressed by name.
// ---------------------------------------------------------------------------
inline constexpr S8ParamRange kS8InputTrim { S8MapKind::Linear, -24.0, 24.0, 0, false };  // face -> input trim dB (-24 .. +24; the centre face IS 0 dB)
inline constexpr S8ParamRange kS8InputGain { S8MapKind::Linear, 0.0, 30.0, 0, false };    // face -> drive dB (0 .. +30; the factory default is +14 dB, kS8GainDefaultFace)

// Factory default faces (2026-12 input redesign): the In trim centres on
// 0 dB; the Gain drive inserts at +14 dB into the clipper as the engine's
// nominal operating point. The audio path is normalized by the drive's
// small-signal gain (the engine's driveNorm_), so the quiet-signal output is
// drive-independent -- the defaults render unity (Out = 0 dB is true 0 dB;
// the loudness regression test pins it).
inline constexpr double kS8InputTrimDefaultFace = 0.5;              // 0 dB (centre)
inline constexpr double kS8GainDefaultDb = 14.0;
inline constexpr double kS8GainDefaultFace = kS8GainDefaultDb / 30.0;  // +14 dB on the 0..30 drive law
inline constexpr S8ParamRange kS8Threshold { S8MapKind::Linear, -40.0, 0.0, 0, false };   // face -> threshold dBFS (-40 .. 0; the default face -18)
inline constexpr S8ParamRange kS8Attack    { S8MapKind::Log,    0.05, 30.0, 0, false };   // face -> ms (log skew)
inline constexpr S8ParamRange kS8Release   { S8MapKind::Log,    50.0, 3500.0, 0, false }; // face -> ms (log skew)
inline constexpr S8ParamRange kS8OutputGain{ S8MapKind::Linear, -24.0, 24.0, 0, false };  // face -> makeup dB

// The audio-path high-pass: face 0 is OFF; any face above 0 maps the (0..1]
// window logarithmically onto 20..500 Hz (the StudioCompressor scHp law).
constexpr double kS8HpfLoHz = 20.0;
constexpr double kS8HpfHiHz = 500.0;

// The post-EQ band laws (the StudioCompressor EQ set, same numbers): the
// shelf/peak gains are +/-12 dB around the centre face; the band frequencies
// are log-skewed; the mid Q is linear.
inline constexpr S8ParamRange kS8EqGain    { S8MapKind::Linear, -12.0, 12.0, 0, false };  // face -> band gain dB
inline constexpr S8ParamRange kS8EqLowFreq { S8MapKind::Log,    30.0, 400.0, 0, false };  // face -> low shelf Hz (0.465 ~ 100)
inline constexpr S8ParamRange kS8EqMidFreq { S8MapKind::Log,    200.0, 5000.0, 0, false }; // face -> mid peak Hz (0.5 = 1 kHz)
inline constexpr S8ParamRange kS8EqMidQ    { S8MapKind::Linear, 0.5, 4.0, 0, false };     // face -> mid Q (0.143 ~ 1.0)
inline constexpr S8ParamRange kS8EqHighFreq{ S8MapKind::Log,    2000.0, 16000.0, 0, false }; // face -> high shelf Hz (0.667 ~ 8 kHz)

// Unit-law evaluators (clamped face -> real units). The engine and the UI
// readouts both go through these -- ONE spelling per concept.
inline double s8Clamp01(double face)
{
    return face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
}

// Face -> unit helpers (used by the engine and by unit tests; the UI
// readouts call the same functions through KnobScale).
inline double s8InputTrimDb(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8InputTrim.lo + t * (kS8InputTrim.hi - kS8InputTrim.lo);
}
inline double s8InputGainDb(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8InputGain.lo + t * (kS8InputGain.hi - kS8InputGain.lo);
}
inline double s8ThresholdDb(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8Threshold.lo + t * (kS8Threshold.hi - kS8Threshold.lo);
}
// Face -> audio-path HPF cutoff in Hz. 0 (and below) = Off; the (0..1] window
// maps logarithmically onto 20..500 Hz. The inverse (face from a typed Hz
// value) clamps <= 20 Hz back onto the Off face.
inline double s8HpfHz(double face)
{
    if (face <= 0.0) return 0.0;
    const double t = face > 1.0 ? 1.0 : face;
    return kS8HpfLoHz * std::pow(kS8HpfHiHz / kS8HpfLoHz, t);
}
inline double s8HpfFace(double hz)
{
    if (!(hz > kS8HpfLoHz)) return 0.0;
    const double f = std::log(hz / kS8HpfLoHz) / std::log(kS8HpfHiHz / kS8HpfLoHz);
    return f > 1.0 ? 1.0 : f;
}
inline double s8EqGainDb(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8EqGain.lo + t * (kS8EqGain.hi - kS8EqGain.lo);
}
inline double s8EqLowFreqHz(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8EqLowFreq.lo * std::pow(kS8EqLowFreq.hi / kS8EqLowFreq.lo, t);
}
inline double s8EqMidFreqHz(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8EqMidFreq.lo * std::pow(kS8EqMidFreq.hi / kS8EqMidFreq.lo, t);
}
inline double s8EqMidQ(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8EqMidQ.lo + t * (kS8EqMidQ.hi - kS8EqMidQ.lo);
}
inline double s8EqHighFreqHz(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8EqHighFreq.lo * std::pow(kS8EqHighFreq.hi / kS8EqHighFreq.lo, t);
}
inline double s8AttackMs(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8Attack.lo * std::pow(kS8Attack.hi / kS8Attack.lo, t);
}
inline double s8ReleaseMs(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8Release.lo * std::pow(kS8Release.hi / kS8Release.lo, t);
}
inline double s8OutputGainDb(double face)
{
    const double t = face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
    return kS8OutputGain.lo + t * (kS8OutputGain.hi - kS8OutputGain.lo);
}

// ---------------------------------------------------------------------------
// Discrete choice axes. The ints are the save contract (append-only).
// ---------------------------------------------------------------------------
static constexpr int kS8NumRatios = 8;
inline constexpr double kS8RatioValues[kS8NumRatios] = { 1.0, 2.0, 3.0, 4.0, 6.0, 10.0, 20.0, 100.0 };
inline const char* s8RatioName(int index)
{
    static const char* names[kS8NumRatios] = { "1:1", "2:1", "3:1", "4:1", "6:1", "10:1", "20:1", "NUKE" };
    return names[index < 0 ? 0 : (index >= kS8NumRatios ? kS8NumRatios - 1 : index)];
}

// Eight detector shapes. 0..3 are the original sidechain-filter detents;
// 4..7 are the detector-topology detents (sidechain LPF, RMS detection,
// mid/side detection, feedback detection) -- mutually exclusive with each
// other and with the filter detents (one knob, one shape).
static constexpr int kS8NumDetectorModes = 8;
inline const char* s8DetectorModeName(int index)
{
    static const char* names[kS8NumDetectorModes] =
        { "Clean", "SC HPF 100Hz", "Band Emph 6kHz", "Both", "SC LPF", "RMS", "M/S", "Feedback" };
    return names[index < 0 ? 0 : (index >= kS8NumDetectorModes ? kS8NumDetectorModes - 1 : index)];
}
// Filter gates for the sidechain chain (indices 1..3).
inline bool s8DetectorModeUsesHpf(int index)  { return index == 1 || index == 3; }
inline bool s8DetectorModeUsesEmph(int index) { return index == 2 || index == 3; }
// Detector-topology gates (indices 4..7): each replaces the whole detection
// path, so they are mutually exclusive with the filter detents above.
inline constexpr double kS8ScLpfHz = 250.0;  // sidechain LPF detent cutoff
inline bool s8DetectorModeUsesLpf(int index)    { return index == 4; }
inline bool s8DetectorModeIsRms(int index)      { return index == 5; }
inline bool s8DetectorModeIsMs(int index)       { return index == 6; }
inline bool s8DetectorModeIsFeedback(int index) { return index == 7; }

// Six color characters: the two original distortion stages plus three new
// shaped stages (indices appended -- the ints are the save contract). Every
// index >= 1 engages the 4x oversampled shaper (and therefore reports
// non-zero engine latency).
static constexpr int kS8NumAudioModes = 6;
inline const char* s8AudioModeName(int index)
{
    static const char* names[kS8NumAudioModes] =
        { "Clean", "Dist 2", "Dist 3", "Grit", "Transformer", "Class A" };
    return names[index < 0 ? 0 : (index >= kS8NumAudioModes ? kS8NumAudioModes - 1 : index)];
}
// Audio modes that engage the 4x oversampled shaper stage.
inline bool s8AudioModeIsShaped(int index) { return index >= 1; }

// Five dynamics laws (the gain-computer topology). 0 = the classic
// feedforward compressor; the rest re-derive attack/release/knee behaviour.
static constexpr int kS8NumDynamicsModes = 5;
inline const char* s8DynamicsModeName(int index)
{
    static const char* names[kS8NumDynamicsModes] = { "Feed", "FET", "Program", "Lift", "AtMod" };
    return names[index < 0 ? 0 : (index >= kS8NumDynamicsModes ? kS8NumDynamicsModes - 1 : index)];
}
inline bool s8DynamicsModeIsFeed(int index) { return index == 0; }

// ---------------------------------------------------------------------------
// Anti-drift pins: the table endpoints ARE the engine's parameter bounds.
// ---------------------------------------------------------------------------
static_assert(kS8InputTrim.lo == -24.0 && kS8InputTrim.hi == 24.0, "input trim law moved");
static_assert(kS8InputGain.lo == 0.0 && kS8InputGain.hi == 30.0, "input drive law moved");
static_assert(kS8GainDefaultDb == 14.0 && kS8GainDefaultFace == kS8GainDefaultDb / 30.0,
              "gain default face moved");
static_assert(kS8Threshold.lo == -40.0 && kS8Threshold.hi == 0.0, "threshold law moved");
static_assert(kS8Attack.lo == 0.05 && kS8Attack.hi == 30.0, "attack law moved");
static_assert(kS8Release.lo == 50.0 && kS8Release.hi == 3500.0, "release law moved");
static_assert(kS8OutputGain.lo == -24.0 && kS8OutputGain.hi == 24.0, "output law moved");
static_assert(kS8EqGain.lo == -12.0 && kS8EqGain.hi == 12.0, "EQ gain law moved");
static_assert(kS8EqLowFreq.lo == 30.0 && kS8EqLowFreq.hi == 400.0, "EQ low freq law moved");
static_assert(kS8EqMidFreq.lo == 200.0 && kS8EqMidFreq.hi == 5000.0, "EQ mid freq law moved");
static_assert(kS8EqMidQ.lo == 0.5 && kS8EqMidQ.hi == 4.0, "EQ mid Q law moved");
static_assert(kS8EqHighFreq.lo == 2000.0 && kS8EqHighFreq.hi == 16000.0, "EQ high freq law moved");
static_assert(kS8HpfLoHz == 20.0 && kS8HpfHiHz == 500.0, "HPF law moved");
static_assert(kS8RatioValues[0] == 1.0 && kS8RatioValues[kS8NumRatios - 1] == 100.0, "ratio table moved");
static_assert(kS8NumRatios == 8 && kS8NumDetectorModes == 8 && kS8NumAudioModes == 6
                  && kS8NumDynamicsModes == 5, "choice axis moved");

} // namespace stress8