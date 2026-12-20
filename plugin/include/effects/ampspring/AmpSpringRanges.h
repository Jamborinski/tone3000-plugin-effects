// AmpSpringRanges.h — the 'Amp Spring' stereo spring-reverb's shared
// parameter law table. Framework-free (no JUCE, no engine includes) so the
// engine, the wrapper, the processor state and the UI knob readouts all read
// ONE spelling of every face->unit law. Precedent: stress8/Stress8Ranges.h.
//
// Face convention: every continuous control is stored and moved as a
// normalised 0..1 face; the engine maps faces to real units here and the UI
// readouts invert the same laws for display. The discrete choices are
// plain int indices into the name tables below — the ints are the
// save-compat contract and are never renumbered (append-only).
//
// Anti-drift: the static_asserts at the bottom pin the table endpoints to
// fixed literals, so a law that drifts from the DSP fails the build instead
// of silently mis-displaying.

#pragma once

#include <cmath>

namespace ampspring
{

// ---------------------------------------------------------------------------
// Face -> unit law kinds (same vocabulary as the stress-8 table).
// ---------------------------------------------------------------------------
enum class ASMapKind
{
    Percent,   // display = face * 100 %
    Linear,    // display = lo + face * (hi - lo)
    Log,       // display = lo * (hi / lo) ^ face (logarithmic skew)
    Detent,    // display = round(face * positions) over `positions` steps
};

// Plain aggregate (no default member initializers, engine POD style -- the
// S8ParamRange precedent): every kAS* row below initializes all five fields
// explicitly, so defaults would be documentation only.
struct ASParamRange {
  ASMapKind kind;             // how face -> real units maps
  double lo;                  // real-unit endpoint at face 0
  double hi;                  // real-unit endpoint at face 1
  int detents;                // Detent: steps above position 0 (unused: 0)
  bool faceInverted;          // engine reads the 1 - face (unused: false)
};

// ---------------------------------------------------------------------------
// Continuous-control laws. Order here is documentation only; the fields are
// addressed by name.
// ---------------------------------------------------------------------------
inline constexpr ASParamRange kASDrive    { ASMapKind::Linear, -24.0, 24.0, 0, false }; // face -> Dwell trim dB (-24 .. +24; the centre face IS 0 dB -- the house bipolar In convention, mirrors Stress-8 kS8InputTrim). Display name "Dwell"; the internal key ampSpringDrive is kept (save contract).
inline constexpr ASParamRange kASPredelay { ASMapKind::Linear, 0.0, 40.0, 0, false };   // face -> pre-delay ms (0 = none)
inline constexpr ASParamRange kASTension  { ASMapKind::Linear, 0.0, 10.0, 0, false };   // face -> spring tension 0..10 (0 = relaxed/long, 10 = taut/short + brighter)
inline constexpr ASParamRange kASDecay    { ASMapKind::Linear, 0.0, 10.0, 0, false };   // face -> tank decay 0..10 (the loop-damping control: higher = longer tail)
inline constexpr ASParamRange kASExcitation{ASMapKind::Linear, 0.0, 10.0, 0, false };   // face -> attack-excitation boost 0..10
inline constexpr ASParamRange kASWidth    { ASMapKind::Linear, 0.0, 10.0, 0, false };   // face -> stereo width 0..10 (0 = mono wet, 5 = unity image, 10 = widest)
inline constexpr ASParamRange kASDucking  { ASMapKind::Percent, 0.0, 100.0, 0, false }; // face -> duck depth % (the Duck mix mode's envelope ducking)
inline constexpr ASParamRange kASMid      { ASMapKind::Linear, -12.0, 12.0, 0, false }; // face -> midrange bell gain dB (-12..+12; the centre face IS 0 dB)
inline constexpr ASParamRange kASPresence { ASMapKind::Linear, 0.0, 6.0, 0, false };    // face -> presence peak gain dB (upper-mid, 2.8 kHz)
inline constexpr ASParamRange kASVolume   { ASMapKind::Linear, -12.0, 12.0, 0, false }; // face -> output volume dB (-12 .. +12; the centre face IS 0 dB)

// Factory default faces (the quiet/unity-at-defaults operating point): every
// continuous control at the face that leaves the wet path neutral -- drive
// clean, filters off, no pre-delay, mid tension/decay, width wide, no ducking,
// no presence, volume centred. The engine's per-model output trims are
// calibrated at this operating point so a quiet sine renders at unity RMS
// (the loudness regression test pins it) and every tank model is level-
// matched to it on the BS.1770 K-weighted (perceptual) loudness bar
// (< 0.3 dB gated LKFS spread; the A-weighted Leq / Z-RMS are secondary
// printed checks).
inline constexpr double kASDriveDefaultFace = 0.5;      // 0 dB (centre -- the house bipolar In convention; the clean reference)
inline constexpr double kASHpfDefaultFace = 0.0;        // Off
inline constexpr double kASLpfDefaultFace = 1.0;        // Off (the top face)
inline constexpr double kASPredelayDefaultFace = 0.0;   // none
inline constexpr double kASTensionDefaultFace = 0.5;    // 5 of 10
inline constexpr double kASDecayDefaultFace = 0.5;      // 5 of 10
inline constexpr double kASExcitationDefaultFace = 0.35; // 3.5 of 10 (factory: audible attack throb)
inline constexpr double kASWidthDefaultFace = 1.0;      // 10 of 10 (widest)
inline constexpr double kASDuckingDefaultFace = 0.0;    // off
inline constexpr double kASMidDefaultFace = 0.5;        // 0 dB (centre -- the fresh-insert sound is untouched)
inline constexpr double kASModRateDefaultFace = 0.0;   // 0 Hz (the mod OFF: the LFO is frozen, no drift)
inline constexpr double kASModDepthDefaultFace = 0.0;  // 0 ms (the mod OFF: no travel)
inline constexpr double kASPresenceDefaultFace = 0.0;   // 0 dB
inline constexpr double kASVolumeDefaultFace = 0.5;     // 0 dB (centre)

// The preamp high-pass: face 0 is OFF; any face above 0 maps the (0..1]
// window logarithmically onto 20..800 Hz (the stress-8 HPF law's shape).
constexpr double kASHpfLoHz = 20.0;
constexpr double kASHpfHiHz = 800.0;

// The preamp low-pass: face 1 is OFF (the manual's "deactivated after a
// notch" top detent); any face below 1 maps [0..1) logarithmically onto
// 300..18000 Hz.
constexpr double kASLpfLoHz = 300.0;
constexpr double kASLpfHiHz = 18000.0;

// The Midrange bell (the wet-output post-filter): a peaking section at
// kASMidCenterHz with Q kASMidQ, gain swept -12..+12 dB by the knob. The
// centre is the low mid (800 Hz) -- clearly below the Presence peak's
// 2.8 kHz, and BIPOLAR (cut or lift) where Presence only lifts 0..+6 dB,
// so the two knobs own different bands and different laws (no overlap).
constexpr double kASMidCenterHz = 800.0;
constexpr double kASMidQ = 1.0;

// The user MODULATOR (the drift/warble LFO, the mod wave): a slow sine on the
// tank READ offset -- the spring's musical "breathing" on top of the fixed
// ~96 Hz flutter (which stays exactly as-is). The rate law is the house
// spring-drift skew (the SpringReverb Standard/Lush idiom): face^2 * 8 Hz
// keeps the FULL dial inside the drift band (10% -> 0.08 Hz, 50% -> 2 Hz,
// 100% -> 8 Hz -- fine control at the slow end, never audio-rate tremolo).
// The depth law is linear face -> ms, capped at the house few-ms spring
// travel (the SpringReverb kSpringLfoDepthCapMs precedent); depth 0 = no
// mod. Both faces default to 0 (OFF -- the factory sound is untouched).
constexpr double kASModRateMaxHz = 8.0;
constexpr double kASModDepthMaxMs = 2.0;

// Unit-law evaluators (clamped face -> real units). The engine and the UI
// readouts both go through these -- ONE spelling per concept.
inline double asClamp01(double face)
{
    return face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
}

inline double asDriveDb(double face)
{
    const double t = asClamp01(face);
    return kASDrive.lo + t * (kASDrive.hi - kASDrive.lo);
}
inline double asPredelayMs(double face)
{
    const double t = asClamp01(face);
    return kASPredelay.lo + t * (kASPredelay.hi - kASPredelay.lo);
}
inline double asTension(double face)
{
    const double t = asClamp01(face);
    return kASTension.lo + t * (kASTension.hi - kASTension.lo);
}
inline double asDecay(double face)
{
    const double t = asClamp01(face);
    return kASDecay.lo + t * (kASDecay.hi - kASDecay.lo);
}
inline double asExcitation(double face)
{
    const double t = asClamp01(face);
    return kASExcitation.lo + t * (kASExcitation.hi - kASExcitation.lo);
}
inline double asWidth(double face)
{
    const double t = asClamp01(face);
    return kASWidth.lo + t * (kASWidth.hi - kASWidth.lo);
}
inline double asDuckingPercent(double face)
{
    const double t = asClamp01(face);
    return kASDucking.lo + t * (kASDucking.hi - kASDucking.lo);
}
inline double asMidDb(double face)
{
    const double t = asClamp01(face);
    return kASMid.lo + t * (kASMid.hi - kASMid.lo);
}
// The modulator laws (the drift/warble LFO): the square-skewed rate and the
// linear few-ms depth. Rate 0 freezes the LFO at its phase origin (no
// motion); depth 0 removes the travel entirely.
inline double asModRateHz(double face)
{
    const double t = asClamp01(face);
    return t * t * kASModRateMaxHz;
}
inline double asModDepthMs(double face)
{
    const double t = asClamp01(face);
    return t * kASModDepthMaxMs;
}
inline double asPresenceDb(double face)
{
    const double t = asClamp01(face);
    return kASPresence.lo + t * (kASPresence.hi - kASPresence.lo);
}
inline double asVolumeDb(double face)
{
    const double t = asClamp01(face);
    return kASVolume.lo + t * (kASVolume.hi - kASVolume.lo);
}

// Face -> preamp HPF cutoff in Hz. 0 (and below) = Off; the (0..1] window
// maps logarithmically onto 20..800 Hz. The inverse (face from a typed Hz
// value) clamps <= 20 Hz back onto the Off face.
inline double asHpfHz(double face)
{
    if (face <= 0.0) return 0.0;
    const double t = face > 1.0 ? 1.0 : face;
    return kASHpfLoHz * std::pow(kASHpfHiHz / kASHpfLoHz, t);
}
inline double asHpfFace(double hz)
{
    if (!(hz > kASHpfLoHz)) return 0.0;
    const double f = std::log(hz / kASHpfLoHz) / std::log(kASHpfHiHz / kASHpfLoHz);
    return f > 1.0 ? 1.0 : f;
}

// Face -> preamp LPF cutoff in Hz. 1 (and above) = Off; the [0..1) window
// maps logarithmically onto 300..18000 Hz.
inline double asLpfHz(double face)
{
    if (face >= 1.0) return 0.0;  // Off
    const double t = face < 0.0 ? 0.0 : face;
    return kASLpfLoHz * std::pow(kASLpfHiHz / kASLpfLoHz, t);
}
inline double asLpfFace(double hz)
{
    if (!(hz > kASLpfLoHz) || hz >= kASLpfHiHz) return 1.0;  // at/above the top = Off face
    const double f = std::log(hz / kASLpfLoHz) / std::log(kASLpfHiHz / kASLpfLoHz);
    return f < 0.0 ? 0.0 : f;
}

// ---------------------------------------------------------------------------
// Discrete choice axes. The ints are the save contract (append-only).
// ---------------------------------------------------------------------------

// Eight spring-tank models (the tank cascade / damping / saturation table).
// Character names taken from each model's MEASURED cascade signature (the
// kTankRows table in AmpSpringDSP.cpp): Zing = bright/sparse/quick with one
// mid ring, Drone = dark/dense over the deep low ring, Clank = the strong
// mid-focused ring, Bark = the barking midrange peaks. The round-9 variants
// (the rejected four's slots, each derived from a kept row): Glint = the
// bright/tight/lively Zing, Tick = the light/tight Drone, Tink = the
// bright/tight Clank, Surf = the scooped/tight Bark.
// The ints are the save contract (append-only); renaming a name never moves
// a model. Surf (slot 7) is the factory default tank model (the fresh-insert
// position; kASModelDefault below).
static constexpr int kASNumModels = 8;
inline const char* asModelName(int index)
{
    static const char* names[kASNumModels] =
        { "Zing", "Drone", "Clank", "Bark", "Glint", "Tick", "Tink", "Surf" };
    return names[index < 0 ? 0 : (index >= kASNumModels ? kASNumModels - 1 : index)];
}

// The factory default tank model: Surf (slot 7). The slot INT is the save
// contract and never moves; this is the fresh-insert default face every
// default-seeding surface (ChainBlock, ProcessorChain, ProcessorState,
// ChainState, the engine NSDMI and the "Default" preset row) reads.
static constexpr int kASModelDefault = 7;

// Five preamp characters (the drive stage's tone + clipping law). The ints
// are the save contract (append-only): 0 = Tube and 1 = Germ are the two
// original voices and their laws are frozen; 2 = Clean, 3 = FET and 4 = HiFi
// were appended later. The SELECTOR shows the voices in display order
// Clean / Tube / FET / Germ / HiFi -- kASPreampDisplayOrder maps a display
// cell to its stored int (the Timotheos kTimotheosClipStored precedent), so
// saved states keep the stored ints and old projects load identically.
static constexpr int kASNumPreampTypes = 5;
inline const char* asPreampTypeName(int index)
{
    static const char* names[kASNumPreampTypes] = { "Tube", "Germ", "Clean", "FET", "HiFi" };
    return names[index < 0 ? 0 : (index >= kASNumPreampTypes ? kASNumPreampTypes - 1 : index)];
}
// Display cell -> stored int (the selector column order).
static constexpr int kASPreampDisplayOrder[kASNumPreampTypes] = { 2, 0, 3, 1, 4 };
inline int asPreampTypeStoredFromCell(int cell)
{
    return kASPreampDisplayOrder[cell < 0 ? 0 : (cell >= kASNumPreampTypes ? kASNumPreampTypes - 1 : cell)];
}
inline int asPreampTypeCellFromStored(int stored)
{
    const int s = stored < 0 ? 0 : (stored >= kASNumPreampTypes ? kASNumPreampTypes - 1 : stored);
    for (int c = 0; c < kASNumPreampTypes; ++c)
        if (kASPreampDisplayOrder[c] == s)
            return c;
    return 0;
}
inline const char* asPreampTypeDisplayName(int cell)
{
    return asPreampTypeName(asPreampTypeStoredFromCell(cell));
}
// Per-voice hover copy -- the node strip's column AND the tile's menu read
// the SAME strings (one spelling). Indexed by the STORED int. Function-only
// description (house de-brand rule: no circuit provenance).
inline const char* asPreampTypeBlurb(int index)
{
    static const char* blurbs[kASNumPreampTypes] =
    {
        "soft, compressing overdrive with even-order grit: the warm legacy voice",
        "tighter and more aggressive than Tube, with a quicker attack: the other legacy voice",
        "the default voice: light, warm saturation that stays out of the way until driven hot",
        "tight, sharp asymmetric edges with a compressed, hard-ish bite and a tighter low end",
        "the transparent voice: near-linear gain staging with the least coloration of the five",
    };
    return blurbs[index < 0 ? 0 : (index >= kASNumPreampTypes ? kASNumPreampTypes - 1 : index)];
}
inline bool asPreampTypeIsTube(int index) { return index == 0; }

// Factory default voice: Clean (the light-saturation voice). Saved states
// that carry no preamp key parse onto this; states that carry one keep it.
static constexpr int kASPreampTypeDefault = 2;

// Three mix modes (the wet-path topology):
//   0 Pre       -- the preamp distortion path only; the spring tank, pre-
//                  delay and ducking stages are bypassed (their state stays
//                  untouched, so switching back resumes mid-tail).
//   1 Verb      -- the spring-tank reverb; the Ducking knob is inert.
//   2 Duck      -- as Verb with the envelope ducking stage engaged (the
//                  Ducking knob sets its depth); the Verb + Duck topology.
static constexpr int kASNumMixModes = 3;
inline const char* asMixModeName(int index)
{
    static const char* names[kASNumMixModes] = { "Pre", "Verb", "Duck" };
    return names[index < 0 ? 0 : (index >= kASNumMixModes ? kASNumMixModes - 1 : index)];
}
inline bool asMixModeIsPre(int index) { return index == 0; }
inline bool asMixModeUsesDucking(int index) { return index == 2; }

// ---------------------------------------------------------------------------
// Anti-drift pins: the table endpoints ARE the parameter bounds.
// ---------------------------------------------------------------------------
static_assert(kASDrive.lo == -24.0 && kASDrive.hi == 24.0, "In law moved (bipolar house convention)");
static_assert(kASPredelay.lo == 0.0 && kASPredelay.hi == 40.0, "pre-delay law moved");
static_assert(kASTension.lo == 0.0 && kASTension.hi == 10.0, "tension law moved");
static_assert(kASDecay.lo == 0.0 && kASDecay.hi == 10.0, "decay law moved");
static_assert(kASExcitation.lo == 0.0 && kASExcitation.hi == 10.0, "excitation law moved");
static_assert(kASWidth.lo == 0.0 && kASWidth.hi == 10.0, "width law moved");
static_assert(kASDucking.lo == 0.0 && kASDucking.hi == 100.0, "ducking law moved");
static_assert(kASMid.lo == -12.0 && kASMid.hi == 12.0, "mid law moved");
static_assert(kASModRateMaxHz == 8.0 && kASModDepthMaxMs == 2.0,
              "modulator laws moved");
static_assert(kASPresence.lo == 0.0 && kASPresence.hi == 6.0, "presence law moved");
static_assert(kASVolume.lo == -12.0 && kASVolume.hi == 12.0, "volume law moved");
static_assert(kASHpfLoHz == 20.0 && kASHpfHiHz == 800.0, "HPF law moved");
static_assert(kASLpfLoHz == 300.0 && kASLpfHiHz == 18000.0, "LPF law moved");
static_assert(kASNumModels == 8, "tank-model axis moved");
static_assert(kASModelDefault == 7, "factory tank model moved");
static_assert(kASNumPreampTypes == 5, "preamp axis moved");
static_assert(kASPreampDisplayOrder[0] == 2 && kASPreampDisplayOrder[1] == 0
                  && kASPreampDisplayOrder[2] == 3 && kASPreampDisplayOrder[3] == 1
                  && kASPreampDisplayOrder[4] == 4,
              "preamp display order moved");
static_assert(kASPreampTypeDefault == 2, "factory preamp voice moved");
static_assert(kASNumMixModes == 3, "mix-mode axis moved");
static_assert(kASVolumeDefaultFace == 0.5 && kASLpfDefaultFace == 1.0
                  && kASWidthDefaultFace == 1.0 && kASTensionDefaultFace == 0.5
                  && kASDecayDefaultFace == 0.5
                  && kASDriveDefaultFace == 0.5
                  && kASExcitationDefaultFace == 0.35
                  && kASMidDefaultFace == 0.5
                  && kASModRateDefaultFace == 0.0 && kASModDepthDefaultFace == 0.0,
              "factory default faces moved");

}  // namespace ampspring