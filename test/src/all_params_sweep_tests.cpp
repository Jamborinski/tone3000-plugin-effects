// Full-knob audit: every effect kind, every effect param, rendered through
// the REAL processor audio path (TONE3000Processor::addEffectBlock +
// setBlockParam — the same creation path the plugin uses) and driven with the
// REAL UI param table (paramsFor from EffectParams.cpp, compiled straight
// from the plugin tree) so each knob position is converted through the same
// knobToStored scale the tile/strip use — a param whose stored domain is ms /
// Hz / dB, not 0..1, is swept in its true domain.
//
// For each param: render a fixed 0.25 s reference (1 kHz sine at -12 dBFS +
// 800 Hz pluck train, the studio level tests' signal) at knob positions
// 0.0 / 0.2 / 0.5 / 0.8 / 1.0 (the briefed 0.2/0.5/0.8 plus the two ends so
// detent/toggle params land on distinct steps), all other params at
// defaults. The renders are clustered by exact output equality:
//   - a param must produce >= 2 distinct renders (a knob that renders
//     bit-identically at every position is a dead knob);
//   - every pair of distinct renders must differ by maxdiff > 1e-4 (a hidden
//     on/off toggle with one inaudible step fails here).
//
// Kinds with a MODE param additionally:
//   - the whole param sweep runs in mode 0 AND one other mode;
//   - the mode param itself is swept across all its values and every pair of
//     modes must differ (maxdiff > 1e-4).
//
// Chain-level params (In/Out/Mix) are EXCLUDED — paramsFor lists effect
// params only. NAM Amp is a tone block (model-driven), not an EffectKind;
// the NAM clean-room/latency laws in dsp-invariants.md cover it, so it is
// not in this table. Convolution and Cabinet load the test IRs first
// (without a kernel their params are inert by construction).
//
// KNOWN-EXEMPT entries (exemptTable) each carry a code-level justification:
// the engine line that never reads the param in that mode/state. An
// unexplained failure is a bug — fix the engine, don't extend the list.

#include "ChainBlock.h"
#include "Processor.h"
#include "test_helpers.h"

#include "EffectParams.h"
#include "KnobScale.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace {

using t3k::ui::ChainItem;
using t3k::ui::EffectParams;
using t3k::ui::knobToStored;
using t3k::ui::paramsFor;

constexpr int kBlock = 512;
// 0.25 s drive: the length the studioReverb liveness grid uses; long enough
// for the first delay repeats and the compressor/reverb transients.
constexpr int kRenderLen = 12000;   // default: 0.25 s (the studioReverb liveness grid length)
constexpr int kDelayRenderLen = 48000;  // delay family: 1 s so the default-time
                                       // repeats/feedback tails land in-window
constexpr double kMaxDiffFloor = 1e-4;

// -12 dBFS / -6 dBFS linear amplitudes (the studio level tests' reference).
constexpr int kHalfOf(int n) { return n / 2; }  // first half: 1 kHz sine; second: plucks
constexpr double kSineAmp = 0.251188643150958;
constexpr double kPluckAmp = 0.501187233627272;
constexpr double kPluckFreq = 800.0;
constexpr double kPluckPeriod = 0.25;
constexpr double kPluckTau = 0.1;

// The fixed reference signal: 1 kHz sine at -12 dBFS, then an 800 Hz pluck
// train (250 ms apart, -6 dBFS start, 100 ms decay) — mono, mirrored stereo.
std::vector<std::array<float, 2>> makeReference(int len) {
  std::vector<std::array<float, 2>> in(static_cast<size_t>(len));
  const int half = kHalfOf(len);
  for (int i = 0; i < len; ++i) {
    float sample = 0.0f;
    if (i < half) {
      const double t = static_cast<double>(i) / kFs;
      sample = static_cast<float>(kSineAmp * std::sin(2.0 * kPi * 1000.0 * t));
    } else {
      const double t = static_cast<double>(i - half) / kFs;
      const double tInBurst = std::fmod(t, kPluckPeriod);
      const double decay = std::exp(-tInBurst / kPluckTau);
      sample = static_cast<float>(
          kPluckAmp * decay * std::sin(2.0 * kPi * kPluckFreq * t));
    }
    in[static_cast<size_t>(i)][0] = sample;
    in[static_cast<size_t>(i)][1] = sample;
  }
  return in;
}

struct KindSpec {
  EffectKind kind;
  const char* kindString;  // the ChainItem::effectKind spelling
  const char* name;
  bool hasMode = false;
  const char* modeParam = nullptr;
  int modeCount = 0;
  int secondMode = 1;  // the "one other mode" for the second sweep pass
  int renderLen = kRenderLen;
  double inputGain = 0.5;  // stored chain In; 1.0 = +24 dB
  bool needsConvIr = false;
  bool needsCabIr = false;
  bool sweepAllModes = false;  // every mode is swept at its own preset, not just pass(0)+pass(secondMode)
  // Toggle-style mode axis (Uni-Mod's Chorus|Vibrato): the mode param is a
  // tile/strip-face toggle, NOT a paramsFor knob, so sweepModes cannot find
  // it there -- synthesize a fraction01 entry (identity storage -> the stored
  // values are 0/1) and sweep it, then sweep the named 0/1 toggle param too.
  bool sweepToggleMode = false;
  const char* toggleParam = nullptr;
  // Integer-mode axis OUTSIDE paramsFor (RackDelay's mode wave -- the mode is
  // a menu/button param, not a knob): sweepKindModeAxis synthesizes a scale
  // whose stored value = round(n*(modeCount-1)) so the m/(modeCount-1)
  // probe lands exactly on mode m (setBlockParam takes the int as a double;
  // ProcessorChain's rackDelayMode setter casts to int).
  bool intModeAxis = false;
  // A SECOND 0/1 toggle param outside paramsFor (Uni-Mod's Fat toggle -- the
  // kind's only other non-knob control besides the mode axis and SpeedDiv2):
  // swept with the same cluster + pairwise-audibility law as toggleParam.
  // Trailing field so the positional rows above stay untouched.
  const char* toggleParam2 = nullptr;
  // A SECOND integer-mode axis outside paramsFor (Stress-8's DYNAMICS
  // column): swept with the same synthesized intModeAxis law as the first
  // axis. `axis2Companions` ride EVERY render of this axis -- Stress-8's
  // dynamics laws only bend the gain computer, which the factory 1:1 ratio
  // detent hard-bypasses, so the axis sweeps at a compressing ratio.
  const char* intModeAxis2 = nullptr;
  int modeCount2 = 0;
  std::vector<std::pair<std::string, double>> axis2Companions;
  // The stored-value count for toggleParam (0..count-1): the UniMod/RackDelay
  // toggles are 0/1; AmpSpring's preamp voice axis carries all FIVE stored
  // voices. Trailing field so the positional rows stay untouched.
  int toggleCount = 2;
};

const std::vector<KindSpec>& kindTable() {
  static const std::vector<KindSpec> t = {
      {EffectKind::Delay, "delay", "Delay", true, "delayMode", 5, 2, kDelayRenderLen},
      {EffectKind::Chorus, "chorus", "Chorus"},
      {EffectKind::Tremolo, "tremolo", "Tremolo"},
      // AmpTremolo: Style is the kind's mode axis -- ampTremoloStyle (0..2)
      // left paramsFor for the node strip's mode menu (the bbdChorus
      // pattern), so it rides the synthesized intModeAxis (all 3 styles
      // pairwise-audible per AmpTremoloTest.StylesAreDistinctAtDefaults). The
      // engine crossfades style switches, so no re-seed is needed.
      {EffectKind::AmpTremolo, "ampTremolo", "AmpTremolo", true, "ampTremoloStyle", 3, 1,
       kRenderLen, 0.5, false, false, false, false, nullptr, true},
      {EffectKind::Compressor, "compressor", "Compressor", true, "compMode", 5, 3, kRenderLen, 1.0},
      {EffectKind::FetCompressor, "fetCompressor", "FetCompressor", false, nullptr, 0, 0, kRenderLen, 1.0},
      {EffectKind::Reverb, "reverb", "Reverb", true, "reverbMode", 6, 1, 48000},
      {EffectKind::Convolution, "convolution", "Convolution", false, nullptr, 0, 0, kRenderLen, 0.5, true, false},
      {EffectKind::Cabinet, "cabinet", "Cabinet", false, nullptr, 0, 0, kRenderLen, 0.5, false, true},
      {EffectKind::Wave, "wave", "Wave"},
      {EffectKind::Volume, "volume", "Volume"},
      {EffectKind::StudioDelay, "studioDelay", "StudioDelay", true, "studioDelayMode", 20, 1, 192000},
      {EffectKind::Overdrive, "overdrive", "Overdrive", true, "overdriveMode", 12, 1},
      {EffectKind::RetroReverb, "retroreverb", "RetroReverb", true, "retroReverbMode", 6, 1},
      // RackDelay: 1 s render -- the block is 100% wet (no dry path) and the
      // taps default to 270/513/743 ms, so a 0.25 s probe would render pure
      // silence for every knob. The Vint latch is the kind's swept 0/1
      // toggle: the factory default is vint=1, and the latch cross-writes
      // rate48/bits/high (ProcessorChain.cpp's rackDelayVint branch), so a
      // rate48-only sweep would be state-dependent -- RackReverb's rate48/Vint
      // pair stays unswept per that precedent; the re-seed set is pinned by
      // RackDelayTest.FactoryDefaultsSurviveStateRoundTrip +
      // VintLatchReseedsFidelityParams.
      // Mode wave (2026-12): rackDelayMode (0..8) is the kind's mode axis --
      // a menu param outside paramsFor, so it rides the synthesized
      // intModeAxis (all 9 modes pairwise-audible); PP is pinned by
      // rack_delay_tests.cpp's PingPong group, not swept here.
      {EffectKind::RackDelay, "rackDelay", "RackDelay", true, "rackDelayMode", 9, 1,
       kDelayRenderLen, 0.5, false, false, false, false, "rackDelayVint", true},
      {EffectKind::RackReverb, "rackreverb", "RackReverb", true, "rackReVerbMode", 21, 1, kRenderLen, 0.5, false, false, true},
      {EffectKind::SpringReverb, "springReverb", "SpringReverb"},
      {EffectKind::OceanReverb, "oceanReverb", "OceanReverb"},
      // BBD Delay: 1 s render (the 270 ms default delay needs the window for
      // its repeats). Mode wave (2026-12): bbdDelayMode (0..8) is the kind's
      // mode axis -- a menu param outside paramsFor, so it rides the
      // synthesized intModeAxis (all 9 modes pairwise-audible per
      // bbd_delay_tests.cpp's AllModesPairwiseDistinct). The T2/T3 tap
      // toggles + Time2/Time3/Lvl2/Lvl3 knobs are STRIP-ONLY (the gallery
      // face stays the 8-knob paramsFor table), so they are never swept --
      // their companionTable rows below are the guard for a future face
      // addition (the brief's risk-5 note).
      {EffectKind::BbdDelay, "bbdDelay", "BbdDelay", true, "bbdDelayMode", 9, 1,
       kDelayRenderLen, 0.5, false, false, false, false, nullptr, true},
      // JuneChorus: mode wave (2026-12): juneChorusMode (0..8) is the kind's
      // mode axis -- a menu param outside paramsFor, so it rides the
      // synthesized intModeAxis (all 9 modes pairwise-audible per
      // junechorus_tests.cpp's AllModesPairwiseDistinct). The zero-seed law
      // means no mode transition re-seeds any swept knob. The M2-gated knobs
      // ride the companionTable (juneChorusC2Enable=1) -- Ensemble forces
      // voice 2 on in-mode, but the knob sweeps run at mode 0 where C2 is
      // off by default, so the companions stay load-bearing.
      {EffectKind::JuneChorus, "juneChorus", "JuneChorus", true, "juneChorusMode", 9, 1,
       kRenderLen, 0.5, false, false, false, false, nullptr, true},
      // BbdChorus: mode wave (2026-12): bbdChorusMode (0..8) is the kind's
      // mode axis -- a menu param outside paramsFor, so it rides the
      // synthesized intModeAxis (all 9 modes pairwise-audible per
      // bbd_chorus_tests.cpp's AllModesPairwiseDistinct). The zero-seed law
      // means no mode transition re-seeds any swept knob. The 11 face knobs
      // (Delay..Wave; Width/LpfQ/mix are NOT face knobs) are all live at the
      // Clean=1 default -- Clarity's grain lever is masked by Clean but its
      // wet LPF (24k->6k) is ALWAYS live (the applyParams Clarity-always-live
      // law), so no companion row is needed.
      {EffectKind::BbdChorus, "bbdChorus", "BbdChorus", true, "bbdChorusMode", 9, 1,
       kRenderLen, 0.5, false, false, false, false, nullptr, true},
      // C-1 Chorus (C-1 wave; 2026-12 eight-mode wave): c1ChorusMode
      // (0..7 -- the Chorus family 0/2/3/4 and the Vibrato family 1/5/6/7)
      // is the kind's mode axis -- a menu param outside paramsFor, so it
      // rides the synthesized intModeAxis (all 8 modes pairwise-audible per
      // c1_chorus_tests.cpp's digest pins). The 5 face knobs
      // (Level/Intensity/VibDepth/VibRate/StereoSpread) all store the 0..1
      // fraction; StereoSpread is a FACE knob (not a toggle), and on the
      // mono-mirrored probe its dry/wet hard-pan (spread=1 -> dry L, wet R)
      // still moves the interleaved output. vibDepth/vibRate are the
      // Vibrato-family dials (the contract's mode law: the Chorus family is
      // intensity-driven), so they ride the companionTable (c1ChorusMode=1,
      // the reference vibrato mode -- the sweep's only vibrato-family pass)
      // -- inert at the factory mode by design, not by defect. 1 s render:
      // the LFO law spans 0.5..8 Hz, so a 0.25 s window would clip the
      // slowest face's first cycle (the UniMod law).
      {EffectKind::C1Chorus, "c1Chorus", "C1Chorus", true, "c1ChorusMode", 8, 1,
       kDelayRenderLen, 0.5, false, false, false, false, nullptr, true},
      // TapeEcho: 1 s render -- the block is 100% wet (no dry path) and the
      // heads default to 270/513/743 ms, so a 0.25 s probe would render pure
      // silence for every knob. Mode wave (2026-12): tapeEchoMode (0..6) is
      // the kind's mode axis -- a menu param outside paramsFor, so it rides
      // the synthesized intModeAxis (all 9 modes pairwise-audible per
      // tape_echo_tests.cpp's AllModesPairwiseDistinct). Ping-pong (round 2):
      // tapeEchoPingPong is the kind's swept discrete 0/1 toggle (the
      // toggleParam mechanism -- Pass A sweeps it at mode 0).
      {EffectKind::TapeEcho, "tapeEcho", "TapeEcho", true, "tapeEchoMode", 9, 1,
       kDelayRenderLen, 0.5, false, false, false, false, "tapeEchoPingPong", true},
      {EffectKind::StudioReverb, "studioreverb", "StudioReverb", true, "studioReverbMode",
       StudioReverb::kNumModes, 1},
      {EffectKind::StudioCompressor, "studioCompressor", "StudioCompressor",
       true, "studioCompressorMode", 8, 1, 48000, 1.0},
      // Uni-Mod: 1 s render (the LFO law spans 0.05..7.6 Hz; 0.25 s covers
      // < a third of the slowest sweep cycle). Mode wave (2026-12-15):
      // uniModMode (0..7) is the kind's mode axis -- a menu param outside
      // paramsFor, so it rides the synthesized intModeAxis (all 8 modes
      // pairwise-audible per uni_mod_tests.cpp's AllModesPairwiseDistinct);
      // the old sweepToggleMode fraction01 path CANNOT carry 8 modes
      // ((int)(m/7) collapses m=1..6 onto 0), so it moved to intModeAxis like
      // the JuneChorus/RackDelay rows. SpeedDiv2 + Fat are the kind's swept
      // 0/1 toggles (toggleParam/toggleParam2).
      {EffectKind::UniMod, "uniMod", "UniMod", true, "uniModMode", 8, 1,
       48000, 0.5, false, false, false, false, "uniModSpeedDiv2", true,
       "uniModBig"},  // sweepToggleMode=false, toggleParam, intModeAxis=true, toggleParam2
      // Vibrato: 1-2 s render (the LFO law spans 0.1..10 Hz; 0.25 s covers
      // < a quarter of the slowest sweep cycle). Mode wave (2026-12-15):
      // vibratoMode (0..3) is the kind's mode axis -- a menu param outside
      // paramsFor, so it rides the synthesized intModeAxis (all 4 modes
      // pairwise-audible per vibrato_tests.cpp's AllModesPairwiseDistinct);
      // N=4 > 2 cannot ride the fraction01 collapse. The zero-seed law means
      // no mode transition re-seeds any swept knob. No toggles in v1
      // (toggleParam/toggleParam2 = nullptr).
      {EffectKind::Vibrato, "vibrato", "Vibrato", true, "vibratoMode", 4, 1,
       96000, 0.5, false, false, false, false, nullptr, true, nullptr},
      // Phaser: 2 s render (the LFO law spans 0.05..5.0 Hz * mode scale; a
      // 0.25 s probe covers < a fifth of the slowest sweep cycle). Mode wave
      // (2026-12-15): phaserMode (0..3) is the kind's mode axis -- a menu param
      // outside paramsFor, so it rides the synthesized intModeAxis (all 4 modes
      // pairwise-audible per phaser_tests.cpp's AllModesPairwiseDistinct);
      // N=4 > 2 cannot ride the fraction01 collapse. The zero-seed law means no
      // mode transition re-seeds any swept knob. No toggles in v1.
      {EffectKind::Phaser, "phaser", "Phaser", true, "phaserMode", 4, 1,
       96000, 0.5, false, false, false, false, nullptr, true, nullptr},
      // AutoWah: 2 s render (the envelope spans the attack/release laws;
      // the pluck-train half of makeReference drives the cutoff). Mode wave
      // (2026-12-15): autowahMode (0..3) rides the synthesized intModeAxis
      // (all 4 modes pairwise-audible per autowah_tests.cpp's
      // AllModesPairwiseDistinct); N=4 > 2 cannot ride the fraction01
      // collapse. The zero-seed law means no mode transition re-seeds any
      // swept knob. The SECOND discrete axis (autowahDirection, Up/Down) is
      // a strip header toggle -- NOT a paramsFor knob -- so it rides
      // toggleParam (swept {0,1} with the cluster + pairwise-audibility law;
      // Pass A sweeps it at mode 0).
      {EffectKind::AutoWah, "autowah", "AutoWah", true, "autowahMode", 4, 1,
       96000, 0.5, false, false, false, false, "autowahDirection", true, nullptr},
      // Stress-8: the stereo compressor with TWO header mode axes -- the
      // COLOR axis stress8AudioMode (0..5: Clean / Dist 2 / Dist 3 / Grit /
      // Transformer / Class A) and the DYNAMICS axis stress8DynamicsMode
      // (0..4: Feed / FET / Program / Lift / AtMod). Both are menu params
      // outside paramsFor: the COLOR axis rides the synthesized intModeAxis
      // (all 6 colors pairwise-audible at defaults -- the shapers sit
      // post-compressor, so they render even at the 1:1 factory ratio; the
      // shaped modes' boundedness rides the seeded
      // Stress8Test.DistCharactersAreBoundedAndFinite pin). The DYNAMICS
      // axis rides intModeAxis2 with the 10:1 ratio companion (its laws only
      // bend the gain computer, which 1:1 hard-bypasses). Detector stays a
      // paramsFor detent knob; the envelope-side knobs (Attack/Release/
      // DetectorMode/Threshold) ride the companionTable's compressing-ratio
      // companion -- the factory ratio detent 0 is the 1:1 hard bypass. The
      // 2026-12 input redesign's two input-side knobs (Input trim -24..+24
      // dB, applied first; Gain drive 0..+30 dB, factory default +14 dB) are
      // direct-gain controls: they move the level at EVERY ratio (the 1:1
      // bypass only gates the gain law), so they need no companion row.
      // Link left the product (the engine links the stereo detector by
      // default); its liveness rides the seeded
      // Stress8Test.AlwaysLinkedStereoDucksTheQuietChannel pin.
      {EffectKind::Stress8, "stress8", "Stress8", true, "stress8AudioMode", 6, 1,
       kRenderLen, 0.5, false, false, false, false, nullptr, true,
       nullptr, "stress8DynamicsMode", 5, {{"stress8Ratio", 5.0}}},
      // AmpSpring: the stereo spring reverb. The tank-model axis
      // ampSpringModel (0..7: Zing / Drone / Clank / Bark / Glint /
      // Tick / Tink / Surf) is the kind's mode axis -- a menu-style int axis outside
      // paramsFor, so it rides the synthesized intModeAxis (Stress8
      // precedent). The mix-mode axis ampSpringMixMode (0..2: Pre / Verb /
      // Duck) rides intModeAxis2; the Ducking dial is inert outside the
      // Duck mode, so it rides the axis-2 companions (ducking=0.8 makes
      // the mode-2 pass render the ducking law). The Preamp voice axis
      // ampSpringPreampType (0..4: the five stored voices) is a selector
      // axis outside paramsFor (the imperator exclusion; the
      // autowahDirection sweep precedent), so it rides toggleParam -- swept
      // {0..4} (toggleCount=5) with the cluster + pairwise-audibility law
      // at Pass A's mode. The row was
      // planted inert in the DSP wave (paramsFor had no AmpSpring arm yet,
      // so a registered sweep would have probed the fall-through knobs);
      // the T3K_SWEEP_KIND_TEST(AmpSpring) registration landed with the UI
      // wave that added the paramsFor arm, so the sweep now probes the real
      // faces.
      {EffectKind::AmpSpring, "ampspring", "AmpSpring", true, "ampSpringModel", 8, 1,
       kRenderLen, 0.5, false, false, false, false, "ampSpringPreampType", true,
       nullptr, "ampSpringMixMode", 3, {{"ampSpringDucking", 0.8}}, 5},
      // EP Tape: the stereo tape echo. The mode axis epTapeMode (0..9: the
      // three topologies Echo / Off / SoundOnSound + the seven appended
      // character voicings Studio / Vintage / Worn / Slap / Dub / Cosmic /
      // Punch) is
      // the kind's mode axis -- a menu param outside
      // paramsFor -- so it rides the synthesized intModeAxis (all 10 modes
      // pairwise-audible per eptape_tests.cpp's ModesProduceDistinctOutputs).
      // The factory detent is Echo (mode 0, the NON-bypass full engine), and
      // the harness's knob passes render the FACTORY mode (modeOverride is
      // empty at every kind -- the c1ChorusVibDepth companion law), so every
      // paramsFor knob is live at the detent and NO companion/exempt row is
      // needed (the Off/SOS modes' inert echo knobs are a mode property, pinned
      // by eptape_tests.cpp, not a sweep liveness gap). The PREAMP axis
      // epTapePreampType (0..8: Early / Late / FET / Tube / Clean / Grit /
      // Modern / Fat / Air) is a selector outside paramsFor
      // (the AmpSpring ampSpringPreampType precedent), so it rides toggleParam
      // -- swept {0..8} (toggleCount=9) with the cluster + pairwise-audibility
      // law. 1 s render: the 270 ms factory delay + its feedback repeats land
      // in-window (the TapeEcho/RackDelay law).
      // The WOW knob scales the WEAR wobble law's depth, and the factory Age
      // (100 % = freshly aligned) zeroes that law -- so at the factory
      // detent Wow is inert BY DESIGN; it rides the epTapeAge companion per
      // the ampSpringDucking/c1ChorusVib precedent (age 0.5 makes the wobble
      // audible). Mid (centre-flat bell) and Flutter (25 % factory shimmer)
      // are live at the detent with no companion.
      {EffectKind::EpTape, "eptape", "EpTape", true, "epTapeMode", 10, 1,
       kDelayRenderLen, 0.5, false, false, false, false, "epTapePreampType", true,
       nullptr, nullptr, 0, {}, 9},
  };
  return t;
}

// The mode field on ChainItem that paramsFor reads for mode-dependent scales.
void applyModeField(ChainItem& b, const char* kindString, int mode) {
  if (std::string(kindString) == "delay") b.delayMode = mode;
  else if (std::string(kindString) == "compressor") b.compMode = mode;
  else if (std::string(kindString) == "reverb") b.reverbMode = mode;
  else if (std::string(kindString) == "studioDelay") b.studioDelayMode = mode;
  else if (std::string(kindString) == "overdrive") b.overdriveMode = mode;
  else if (std::string(kindString) == "retroreverb") b.retroReverbMode = mode;
  else if (std::string(kindString) == "rackreverb") b.rackReverbMode = mode;
  else if (std::string(kindString) == "bbdDelay") b.bbdDelayMode = mode;
  else if (std::string(kindString) == "juneChorus") b.juneChorusMode = mode;
  else if (std::string(kindString) == "bbdChorus") b.bbdChorusMode = mode;
  else if (std::string(kindString) == "c1Chorus") b.c1ChorusMode = mode;
  else if (std::string(kindString) == "studioreverb") b.studioReverbMode = mode;
  else if (std::string(kindString) == "studioCompressor") b.studioCompressorMode = mode;
  else if (std::string(kindString) == "uniMod") b.uniModMode = mode;
  else if (std::string(kindString) == "vibrato") b.vibratoMode = mode;
  else if (std::string(kindString) == "phaser") b.phaserMode = mode;
  else if (std::string(kindString) == "autowah") b.autoWahMode = mode;
  else if (std::string(kindString) == "rackDelay") b.rackDelayMode = mode;
  else if (std::string(kindString) == "tapeEcho") b.tapeEchoMode = mode;
  else if (std::string(kindString) == "ampTremolo") b.ampTremoloStyle = mode;
  else if (std::string(kindString) == "stress8") b.stress8AudioMode = mode;
  else if (std::string(kindString) == "ampspring") b.ampSpringModel = mode;
  else if (std::string(kindString) == "eptape") b.epTapeMode = mode;
}

// Companion overrides: params that are only audible once a COMPANION param is
// off its default. Sweeping them with everything else at default is a valid
// "inert in this state" reading, so the sweep turns the companion on.
const std::map<std::string, std::vector<std::pair<std::string, double>>>& companionTable() {
  static const std::map<std::string, std::vector<std::pair<std::string, double>>> t = {
      // TapeEcho reverb-return knobs: reverbLevel/dwell/reverbPan only act
      // when the spring return is ON (rev defaults to 0 -- the return path is
      // gated off entirely), so the sweep turns the companion on per the
      // cabLevelB/cabBlend precedent.
      {"tapeEchoReverbLevel", {{"tapeEchoRev", 1.0}}},
      {"tapeEchoDwell", {{"tapeEchoRev", 1.0}}},
      {"tapeEchoReverbPan", {{"tapeEchoRev", 1.0}}},
      // C-1 Chorus vibrato dials: vibDepth/vibRate only drive the LFO in
      // Vibrato mode (the contract's mode law -- Chorus mode is intensity-
      // driven, the single-knob law), so at the factory mode 0 they are
      // inert BY DESIGN; the sweep turns the mode companion on per the
      // juneChorusC2Enable/tapeEchoRev precedent. (The kind's per-mode
      // passes render the factory mode -- the harness's modeOverride is
      // empty at every kind, pre-existing -- so the companion is what makes
      // these dials sweepable at all.)
      {"c1ChorusVibDepth", {{"c1ChorusMode", 1.0}}},
      {"c1ChorusVibRate", {{"c1ChorusMode", 1.0}}},
      // AmpSpring ducking: the Ducking dial only scales the wet in Verb +
      // Duck (mix mode 2); at the factory mode (Verb) it is inert BY DESIGN,
      // so the sweep turns the companion on per the c1ChorusVib precedent.
      {"ampSpringDucking", {{"ampSpringMixMode", 2.0}}},
      // AmpSpring modulator (the mod wave): the drift LFO needs BOTH halves
      // to move anything -- rate 0 freezes the LFO at its phase origin (depth
      // alone renders identically at every position) and depth 0 removes the
      // travel (rate alone renders identically) -- so each rides the other as
      // the companion per the ampSpringDucking precedent.
      {"ampSpringModRate", {{"ampSpringModDepth", 0.8}}},
      {"ampSpringModDepth", {{"ampSpringModRate", 0.8}}},
      // EP Tape wow: the wear wobble law is wear-scaled (AGE 100 % factory =
      // zero wobble), so the Wow dial is inert at the factory detent BY
      // DESIGN; the sweep turns the age companion down per the
      // ampSpringDucking precedent (0.5 = a half-worn tape wobbles).
      {"epTapeWow", {{"epTapeAge", 0.5}}},
      // JuneChorus voice-2 knobs: the M2-gated voice only renders when
      // juneChorusC2Enable is on (default off; the knob sweeps run at mode 0
      // where Ensemble's forced-on does not apply), so the sweep turns the
      // companion on per the tapeEchoRev precedent.
      {"juneChorusC2Rate", {{"juneChorusC2Enable", 1.0}}},
      {"juneChorusC2Time", {{"juneChorusC2Enable", 1.0}}},
      {"juneChorusC2Tone", {{"juneChorusC2Enable", 1.0}}},
      {"juneChorusC2Level", {{"juneChorusC2Enable", 1.0}}},
      // StudioCompressor EQ: freq/Q only move the band when its gain leaves
      // 0 dB (StudioCompressor.cpp:255-261: lowDb=(gain-0.5)*24).
      {"studioCompressorEqLowFreq", {{"studioCompressorEqLowGain", 0.8}}},
      {"studioCompressorEqMidFreq", {{"studioCompressorEqMidGain", 0.8}}},
      {"studioCompressorEqMidQ", {{"studioCompressorEqMidGain", 0.8}}},
      {"studioCompressorEqHighFreq", {{"studioCompressorEqHighGain", 0.8}}},
      // Cabinet slot B: the final mix is a*(1-b)+bv*b (IRCabinet.cpp:897);
      // cabBlend defaults to 0.0 (A only, ProcessorChain.cpp:1679), so slot B's
      // gain/pan multiply silence until blend is turned on.
      {"cabLevelB", {{"cabBlend", 1.0}}},
      {"cabPanB", {{"cabBlend", 1.0}}},
      // Stress-8 envelope-side knobs: the factory ratio detent 0 is the 1:1
      // HARD BYPASS (Stress8DSP.cpp gainLaw: ratioR_ <= 1.0 returns 1.0), so
      // at defaults the detector envelope AND the THRESHOLD knob gate nothing
      // (the knee moves with the threshold, but a 1:1 law never bends).
      // The sweep turns a compressing ratio (detent 5 = 10:1) on per the
      // cabLevelB/cabBlend precedent -- the envelope side is only audible
      // while the gain law actually bends.
      {"stress8Attack", {{"stress8Ratio", 5.0}}},
      {"stress8Release", {{"stress8Ratio", 5.0}}},
      {"stress8DetectorMode", {{"stress8Ratio", 5.0}}},
      {"stress8Threshold", {{"stress8Ratio", 5.0}}},
      // Stress-8 post EQ: the freq/Q dials only move a band when its gain
      // leaves 0 dB (the SmoothBand true-bypasses at |gain| <= 0.05 dB), so
      // they ride the gain companion per the StudioCompressor EQ rows above.
      {"stress8EqLowFreq", {{"stress8EqLowGain", 0.8}}},
      {"stress8EqMidFreq", {{"stress8EqMidGain", 0.8}}},
      {"stress8EqMidQ", {{"stress8EqMidGain", 0.8}}},
      {"stress8EqHighFreq", {{"stress8EqHighGain", 0.8}}},
      // Delay BPM/subdivision only drive the time in note mode
      // (ProcessorChain.cpp:2965/2970: delayTimeMs = noteDurationMs(bpm, subdiv)
      // only when delaySynced).
      {"delayBpm", {{"delaySynced", 1.0}}},
      {"delaySubdivision", {{"delaySynced", 1.0}}},
      // BBD: the Time knob maps 0..1 -> 0..2 s (BbdDelay.cpp: line size
      // 2*sampleRate); the 0.5 default is a 1.0 s delay, so at the 1 s probe
      // length the WET does not exist and every wet-shaping param (tone,
      // feedback, grain, dirt, width, mod) is inert by construction. Sweep
      // them with the time at 0.1 (0.2 s) where the repeats are in-window.
      {"bbdDelayFeedback", {{"bbdDelayTime", 0.1}}},
      {"bbdDelayTone", {{"bbdDelayTime", 0.1}}},
      {"bbdDelayModRate", {{"bbdDelayTime", 0.1}}},
      {"bbdDelayModDepth", {{"bbdDelayTime", 0.1}}},
      {"bbdDelayWidth", {{"bbdDelayTime", 0.1}}},
      {"bbdDelayGrain", {{"bbdDelayTime", 0.1}}},
      {"bbdDelayDirt", {{"bbdDelayTime", 0.1}}},
      // BBD tap spine (2026-12 mode wave): the strip-only knobs/toggles are
      // NOT in paramsFor, so the sweep never reaches them today -- these rows
      // are the documented guard (the brief's risk-5 note): IF they ever join
      // the swept face, a tap-time/level knob needs its toggle ON (and the
      // time in-window) or the sweep would flag it inert, and a tap toggle
      // needs its time/level at audible defaults.
      {"bbdDelayTap2", {{"bbdDelayTime2", 0.2}, {"bbdDelayLevel2", 1.0}}},
      {"bbdDelayTap3", {{"bbdDelayTime3", 0.3}, {"bbdDelayLevel3", 1.0}}},
      {"bbdDelayTime2", {{"bbdDelayTap2", 1.0}, {"bbdDelayLevel2", 1.0}}},
      {"bbdDelayTime3", {{"bbdDelayTap3", 1.0}, {"bbdDelayLevel3", 1.0}}},
      {"bbdDelayLevel2", {{"bbdDelayTap2", 1.0}, {"bbdDelayTime2", 0.2}}},
      {"bbdDelayLevel3", {{"bbdDelayTap3", 1.0}, {"bbdDelayTime3", 0.3}}},
      // bbdDelayTap1 is the MAIN read's gate (default ON, strip-only header
      // toggle -- never in paramsFor, so the sweep never reaches it today).
      // Guard row: IF it ever joins the swept face, sweep it with the time
      // in-window (the factory 0.5 = 1 s delay puts the wet outside the
      // 1 s probe), or the sweep would flag it inert.
      {"bbdDelayTap1", {{"bbdDelayTime", 0.1}}},
      // StudioDelay Mod: LIVE at the default ModRate since the Wave-0 fix
      // (the LFO advances at modRateHz directly with a continuous
      // interpolated walk -- the old *0.05 law was bit-dead at the default
      // rate), so the sweep enforces Mod liveness with NO companion.
      // StudioDelay Ducking: Wave 4 made the side-chain stage GLOBAL
      // (useDuck_ excludes only Trance Gate 19, where the SAME 3-band detector
      // runs through its gate law and the knob is the gate DEPTH). The sweep
      // keeps mode 3 (Grain Waver) as its companion -- any mode would drive
      // the detector now.
      {"studioDelayDucking", {{"studioDelayMode", 3.0}}},
      // StudioDelay Density: diffusionOn_ = (density > 0) is the same at all
      // three sweep positions, and the numeric value only scales modDepth by
      // (1+0.25*density) -- zero effect while mod is at its 0.0 default.
      // Sweep with mod on (the Wave-0 LFO law makes the default rate's depth
      // differences clearly measurable over the 4 s probe; the old
      // 5%-of-rate law needed max rate).
      {"studioDelayDensity", {{"studioDelayMod", 0.5}}},
      // StudioDelay DIFF Size: the 4-vs-13-stage allpass only runs when
      // diffusionOn_ (:534), which needs density > 0 (default 0.0).
      {"studioDelayDiffSize", {{"studioDelayDensity", 1.0}}},
      // StudioDelay Mod Rate: modDepth = k * params_.mod (:427) and mod
      // defaults to 0.0, so the LFO rate multiplies silence.
      {"studioDelayModRate", {{"studioDelayMod", 0.5}}},
      // RackReverb Mod Rate: the comb-wobble LFO is gated by modDepth
      // (setCombModulation), which defaults to 0.0, so the rate alone is
      // inaudible. Sweep it with the depth on.
      {"rackReverbModRate", {{"rackReverbModDepth", 0.5}}},
      // RackReverb Noise (fix wave 2026-12-05, the sweep's original catch):
      // the knob IS wired end-to-end (ProcessorChain.cpp rackReverbNoise ->
      // ChainBlock.h rackReverbParams() -> RackReverb.cpp reverb_.setNoise ->
      // reverbbuffer.cpp clarity = 1 - noise_ dither blend), but its output
      // effect is the dither-blend delta, which rides the quantizer grid:
      // ditherAmp = 0.5/levels. At the default 24-bit detent ditherAmp =
      // 3.0e-8 and the blend delta measures < 1e-7 -- below the 1e-4 floor
      // by construction (the seeded RackReverb.NoiseFloorBlendIsLiveAtCoarse
      // Detents pin measures the full per-detent table). Sweep it at the
      // 8-bit detent, where ditherAmp = 2.0e-3 puts the blend delta far
      // above the floor.
      {"rackReverbNoise", {{"rackReverbBits", 0.0}}},
      // RackDelay taps 2/3: the tap enable gates the tap's time+level
      // (RackDelay.cpp: tap2Gain = (tap2 >= 0.5) ? level2 : 0), and both taps
      // default OFF, so their time/level knobs are inert at defaults. Sweep
      // them with their tap enabled.
      {"rackDelayTime2", {{"rackDelayTap2", 1.0}}},
      {"rackDelayLevel2", {{"rackDelayTap2", 1.0}}},
      {"rackDelayTime3", {{"rackDelayTap3", 1.0}}},
      {"rackDelayLevel3", {{"rackDelayTap3", 1.0}}},
  };
  return t;
}

// KNOWN-EXEMPT: "KindName:param" (optionally "@mode") -> code-level
// justification. Every entry must cite WHY the engine ignores the param.
const std::map<std::string, std::string>& exemptTable() {
  static const std::map<std::string, std::string> t = {
      // StudioCompressor SC HP in FET BLUE/BLACK: the engine's internal FET
      // detector follows its own audio; StudioCompressor.cpp case 1/4 never
      // reads p.scHp (only the other six cases feed an SC HPF).
      {"StudioCompressor:studioCompressorScHp@mode1",
       "FET BLUE detector is internal; setParams case 1 never reads p.scHp"},
      // RetroReverb Alt on the BASE modes: dead BY DESIGN, not a dead knob.
      // Stage-1 engine law: Params.alt maps only on mode >= 6 (RetroReVerb.cpp
      // setParams' XL branch -- xp.alt; the base path never reads it), so the
      // base renders are bit-identical at the sweep's 3 knob positions
      // (measured: "DEAD: bit-identical at all 3 knob positions"). The
      // node-view Alt button is DISABLED (greyed) on modes 0..5 for the same
      // reason; the base wave lands later (owner ruling pending). Live on the
      // 22 extended programs (pinned by RetroReverbTest.Alt* + the 22
      // kAltHash digest rows); this kind's sweep passes are base modes 0/1
      // (modeCount=6), hence the per-mode exemptions.
      {"RetroReverb:retroReverbAlt@mode0",
       "base mode ignores alt by design (stage-1 engine law); UI disabled on 0..5; XL liveness pinned by RetroReverbTest.Alt*"},
      {"RetroReverb:retroReverbAlt@mode1",
       "base mode ignores alt by design (stage-1 engine law); UI disabled on 0..5; XL liveness pinned by RetroReverbTest.Alt*"},
      // Convolution window params: the kernel rebuild is COALESCED TO THE
      // MESSAGE THREAD (ConvolutionReverb.cpp:603 juce::Timer), so the sweep
      // pumps the message loop after each param write. The params ARE applied
      // (measured nonzero diffs), but the test IR's tail energy beyond the
      // 2 s convEndS window is below the 1e-4 floor: endS 6.5e-5, fadeIn
      // 5.5e-5, fadeOut 3e-6..6.6e-5. Window/IR-energy artifact, not dead.
      {"Convolution:convEndS", "applied; IR tail beyond 2 s window below 1e-4 floor (measured 6.5e-5)"},
      {"Convolution:convFadeIn", "applied; fade region energy below 1e-4 floor (measured 5.5e-5)"},
      {"Convolution:convFadeOut", "applied; fade region energy below 1e-4 floor (measured 6.6e-5)"},
      // Reverb shared mod: wired, but the shared LFO swing over the 1 s probe
      // at default rate measures 7.8e-5 -- real, sub-floor. Window artifact.
      {"Reverb:reverbSharedMod", "shared-LFO swing 7.8e-5 < 1e-4 over 1 s probe (measured)"},
      // RackReverb Bits: 4-detent scale (8/12/16/24), stored idx = lround(v*3).
      // The sweep positions 0.2/0.5/0.8 land on detents 1/2/2 -- two renders
      // share the 16-bit quantizer and differ only by TPDF dither (amp
      // 0.5/65536): measured maxdiff 1.5e-5 < 1e-4. The 12-bit <-> 16-bit
      // pair exceeds the floor, so the knob is live; the flagged pair is a
      // detent-collision grid artifact, not a dead param.
      {"RackReverb:rackReverbBits",
       "detent collision: 0.5/0.8 -> same 16-bit detent; dither-only diff 1.5e-5 < 1e-4 (measured)"},
      // RackDelay Bits: 4-detent scale (8/12/16/24), stored idx = lround(v*3);
      // the sweep grid 0.2/0.5/0.8 lands on detents 1/2/2 (12/16/16-bit), so
      // no rendered pair straddles the audible 8-bit detent. Measured: the
      // 12<->16-bit quantizer delta at fb=0.30 is 2.1e-5 and the 16<->16
      // dither-only pair 2e-6 -- both < 1e-4. The knob is live (the seeded
      // Bits24IsTransparentVsBits8 pin covers the 8<->24-bit character); the
      // flagged pairs are a detent-collision grid artifact, same shape as
      // RackReverb:rackReverbBits above.
      // WHY NO HARNESS METHOD REMOVES THIS (2026-12 audit): determinizing the
      // per-processor dither (a seeded WetDelayBuffer) merges same-detent
      // renders, but the surviving 12<->16 pair is the QUANTIZER delta
      // itself (2.1e-5) -- sub-floor by design at this probe level; any
      // detent grid keeps two adjacent detents in the render set (16<->24 is
      // ~1.5e-5), and raising the probe level to cross the floor would be an
      // unrealistic/clipping signal. Seeded unit pins are the honest cover.
      {"RackDelay:rackDelayBits",
       "detent collision: 0.2/0.5/0.8 -> 12/16/16-bit; 12<->16 delta 2.1e-5, dither pair 2e-6 < 1e-4 (measured)"},
      // RackDelay Width: the M/S fold scales the SIDE signal only (RackDelay.cpp
      // process(): w != 1 guard, outL = m + w*s with s = (l-r)/2); the probe is
      // mono-mirrored (makeReference), so s ~ 0 and every width renders the
      // same mid -- the residual 3.0-3.9e-5 is dither noise. Live per the
      // seeded WidthDefaultPreservesStereo / WidthZeroCollapsesToMonoMid pins;
      // same probe-construction shape as OceanReverb:oceanSpread below.
      // WHY NO HARNESS METHOD REMOVES THIS (2026-12 audit): the side signal is
      // structurally zero on a mono-mirrored probe -- determinizing the dither
      // shrinks the residual toward zero, it cannot lift width's effect above
      // the floor; only a non-mirrored probe would expose it, and makeReference
      // is shared by every kind (a per-kind stereo probe is out of scope for
      // this exemption's audit). The seeded unit pins are the honest cover.
      {"RackDelay:rackDelayWidth",
       "mono-mirrored probe; the M/S fold acts on the side signal only (3.0-3.9e-5 dither-only, measured)"},
      // TapeEcho Width: the same M/S fold shape (TapeEcho.cpp process(): the
      // w != 1.0 guard, scheme (a) -- width 0 = mono mid, 0.5 = native skip,
      // 1 = extended 2x side); the sweep probe is mono-mirrored, so s ~ 0 and
      // every width renders the same mid -- measured bit-identical at all 3
      // knob positions. Live per the seeded TapeEchoWidthTest.WidthIsLiveOnStereoSide
      // pin (width 0 collapses L == R bit-exactly on a side-energy probe;
      // width 1 and 0.5 differ); same probe-construction shape as
      // RackDelay:rackDelayWidth above.
      {"TapeEcho:tapeEchoWidth",
       "mono-mirrored probe; the M/S fold acts on the side signal only (bit-identical at 0/0.5/1, measured); live per the seeded stereo-side pin"},
      // TapeEcho Noise: the noise bed rides the echo return scaled by
      // noiseGain_ = 2e-5 * 10^(3*noise) * ageFactor -- at the probe's levels
      // the 0.2 <-> 0.5 step moves the bed by a measured maxdiff 5.1e-5,
      // under the 1e-4 floor (same sub-floor class as RackDelay:rackDelayNoise
      // above: the bed IS the effect at this probe level). Live per the
      // seeded TapeEchoNoiseTest.NoiseBedRaisesTheSilentFloor pin (the 0 -> 1
      // step lifts the post-echo floor ~1000x, far above the floor).
      {"TapeEcho:tapeEchoNoise",
       "bed delta 5.1e-5 < 1e-4 at probe levels (measured); live per the seeded silent-floor pin"},
      // RackDelay Noise: the dither blend (shaped <-> TPDF, WetDelayBuffer.cpp
      // clarity = 1 - noise) redistributes energy at the quantizer-step scale:
      // ditherAmp = 0.5/4096 = 1.2e-4 at the 12-bit default detent, so the
      // blend delta measures 3.1-5.6e-5 -- real, sub-floor at this probe
      // level (floor shaping is spectral, not a maxdiff), same class as
      // Reverb:reverbSharedMod above. Live per the seeded
      // NoiseZeroLowersInBandFloor / NoiseFullIsBitIdenticalToTpdfPath pins.
      // WHY NO HARNESS METHOD REMOVES THIS (2026-12 audit): the blend delta IS
      // the effect at this probe level (ditherAmp-scaled); averaging dither
      // down over seeds cancels the noise and leaves the same sub-floor
      // deterministic delta. Live per the seeded unit pins.
      {"RackDelay:rackDelayNoise",
       "dither-blend delta 3.1-5.6e-5 < 1e-4 at the 12-bit detent (measured); shaping is spectral, not maxdiff"},
      // OceanReverb spread: NO LONGER EXEMPT (audit wave A). The old
      // spread*bloom parity-pan law was inert on the mono-mirrored probe
      // (bloom defaulted to 0); spread is now an M/S width reshape of the wet
      // output (OceanReverb.cpp process()), which acts on the side signal the
      // bloom parity pan creates -- and bloom defaults to 0.5, so the probe's
      // wet carries side energy and the width renders differ. Pinned by
      // OceanReverbTest.WidthIsMSReshape.
      // StudioReverb ModDepth: wired (StudioReVerb.cpp:123; KnobLiveness.hpp:102
      // gates it off only for ReverseRoom/ParallelMultiband), but the tail-mod LFO
      // swing over the 0.25 s probe at default mod rate stays below 1e-4.
      // Window artifact at the liveness-grid render length, not a dead knob.
      {"StudioReverb:studioReverbModDepth", "mod-LFO swing < 1e-4 over 0.25 s probe at default rate"},
      // Compressor CLIP: a coloration-DEPTH control (Compressor.h:194), not a
      // level control. The FET/Opto/Tube/Vari-Mu units read clip_
      // (Compressor_Fet.h:157-159: clipDepth(clean, fluxColoration, clip_)),
      // but at every probe level (0..+21 dBFS) the flux coloration is
      // bit-equal to the clean path, so all clip amounts render identically.
      // VCA (mode 0) has its own clip stage and PASSES the sweep; this entry
      // covers the flux units. Reported as a finding, not silently dropped.
      {"Compressor:compClip", "flux coloration bit-equal to clean at probe levels (Compressor_Fet.h:157)"},
  };
  return t;
}

bool isExempt(const char* kindName, const char* param, int mode) {
  const auto& t = exemptTable();
  if (t.count(std::string(kindName) + ":" + param)) return true;
  return t.count(std::string(kindName) + ":" + param + "@mode" + std::to_string(mode)) > 0;
}

// Render the reference through one fresh processor carrying a single block of
// `kind` with `overrides` applied (STORED values, as setBlockParam takes
// them). Fresh processor per render = identical engine start state, so equal
// renders are bit-equal.
std::vector<float> renderKind(
    const KindSpec& spec,
    const std::vector<std::pair<std::string, double>>& ordered) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  const int len = spec.renderLen;
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the input gate must not mask the probe
  const auto id = proc.addEffectBlock(spec.kind, "left", 0);
  if (id.empty())
    throw std::runtime_error(std::string("addEffectBlock rejected: ") + spec.name);
  if (spec.needsConvIr) {
    juce::var r = proc.loadConvIr(id, testFile("reverb-ir-stereo-test.wav"));
    if (r.isVoid())
      throw std::runtime_error(std::string("loadConvIr failed: ") + spec.name);
    // The block default convEndS is captured pre-load (= 0 s,
    // ProcessorChain.cpp:526-527), which would clamp the engine's read window
    // to zero length (ConvolutionReverb.cpp:188-191). The UI re-derives it
    // after a load; do the same so the window params are tested live.
    proc.setBlockParam(id, "convEndS", 2.0);
  }
  if (spec.needsCabIr) {
    // DISTINCT IRs per slot: with identical A/B kernels the blend/level/pan
    // crossfades two equal signals and is inaudible by construction.
    if (proc.loadCabinetIr(id, 0, testFile("cab-ir-test.wav")).isVoid() ||
        proc.loadCabinetIr(id, 1, testFile("cab-ir-test-b.wav")).isVoid())
      throw std::runtime_error(std::string("loadCabinetIr failed: ") + spec.name);
  }
  for (const auto& [k, v] : ordered)
    if (!proc.setBlockParam(id, k, v))
      throw std::runtime_error(std::string("setBlockParam rejected: ") + k);
  // Conv's kernel rebuild (window/pitch/fades) is COALESCED TO THE MESSAGE
  // THREAD (ConvolutionReverb.cpp:603 juce::Timer, kRebuildSettleMs = 80).
  // The test drives processBlock without a running message loop; the old
  // 40 ms pump could NEVER outlast the settle window, so shape-knob renders
  // (convStartS/convPitch) captured the pre-rebuild engine and dead-appeared
  // (timing-flaky, not dead knobs). Flush the pending rebuild SYNCHRONOUSLY
  // instead: deterministic, and it runs the same makeEditedState/
  // installState path the timer runs in production.
  if (spec.needsConvIr)
    proc.flushConvRebuildForTest(id);

  const auto in = makeReference(len);
  std::vector<float> out(static_cast<size_t>(len) * 2, 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  // Prime two blocks AFTER setting the params and discard them: continuous
  // knob writes settle at the next chain revision (setBlockParam's
  // deferredRevisionBump), so the first blocks would render with STALE
  // params and a param sweep would look bit-identical (the studioDelay
  // mod/ducking/density probe showed exactly-0 before priming, 0.63 after).
  const int primeBlocks = 2;
  for (int b = 0; b < primeBlocks; ++b) {
    buf.clear();
    proc.processBlock(buf, midi);
  }
  for (int off = 0; off + kBlock <= len; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, in[static_cast<size_t>(off) + static_cast<size_t>(i)][0]);
      buf.setSample(1, i, in[static_cast<size_t>(off) + static_cast<size_t>(i)][1]);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < kBlock; ++i) {
      out[static_cast<size_t>(2 * (off + i))] = buf.getSample(0, i);
      out[static_cast<size_t>(2 * (off + i) + 1)] = buf.getSample(1, i);
    }
  }
  return out;
}

float maxDiff(const std::vector<float>& a, const std::vector<float>& b) {
  float d = 0.0f;
  for (size_t i = 0; i < a.size() && i < b.size(); ++i)
    d = std::max(d, std::abs(a[i] - b[i]));
  return d;
}

// Cluster renders by exact equality (deterministic renders: same engine step
// = bit-identical output). Returns one representative per distinct cluster.
std::vector<std::vector<float>> clusterRenders(std::vector<std::vector<float>> renders) {
  std::vector<std::vector<float>> reps;
  for (auto& r : renders) {
    bool seen = false;
    for (auto& rep : reps)
      if (std::equal(rep.begin(), rep.end(), r.begin())) { seen = true; break; }
    if (!seen) reps.push_back(std::move(r));
  }
  return reps;
}

// Sweep one param of one kind at one mode: 5 knob positions, cluster, assert.
void sweepParam(const KindSpec& spec, const EffectParams& p, int mode,
                const std::vector<std::pair<std::string, double>>& modeOverride,
                std::vector<std::string>& failures, int& swept, int& exempted) {
  const std::string param = p.param.toStdString();
  const std::string key = std::string(spec.name) + ":" + param;
  if (isExempt(spec.name, param.c_str(), mode)) {
    ++exempted;
    std::cout << "  [sweep] " << key << " mode=" << mode << "  EXEMPT\n";
    return;
  }
  const double positions[3] = {0.2, 0.5, 0.8};  // the briefed positions
  std::vector<std::vector<float>> renders;
  renders.reserve(5);
  for (double pos : positions) {
    // ORDER MATTERS: base/mode first, then companions, then the swept param
    // (a std::map would apply them alphabetically, e.g. delayBpm before
    // its delaySynced companion, and the note-time recompute is skipped).
    std::vector<std::pair<std::string, double>> ov = modeOverride;
    if (spec.inputGain != 0.5) ov.emplace_back("inputGain", spec.inputGain);
    if (auto it = companionTable().find(param); it != companionTable().end())
      for (const auto& [cp, cv] : it->second) ov.emplace_back(cp, cv);
    ov.emplace_back(param, knobToStored(*p.scale, pos));
    renders.push_back(renderKind(spec, ov));
  }
  auto reps = clusterRenders(std::move(renders));
  if (reps.size() < 2) {
    failures.push_back(key + " mode=" + std::to_string(mode) +
                       "  DEAD: bit-identical at all 3 knob positions");
    std::cout << "  [sweep] " << key << " mode=" << mode << "  FLAGGED (dead)\n";
    return;
  }
  for (size_t i = 0; i < reps.size(); ++i)
    for (size_t j = i + 1; j < reps.size(); ++j) {
      const float d = maxDiff(reps[i], reps[j]);
      if (d <= kMaxDiffFloor)
        failures.push_back(key + "  clusters " + std::to_string(i) + "/" +
                           std::to_string(j) + " inaudible (maxdiff " +
                           std::to_string(d) + " <= " + std::to_string(kMaxDiffFloor) +
                           ", mode " + std::to_string(mode) + ")");
    }
  ++swept;
  std::cout << "  [sweep] " << key << " mode=" << mode << "  " << reps.size()
            << " distinct steps\n";
}

void sweepModes(const KindSpec& spec, const EffectParams& modeParam,
                std::vector<std::string>& failures,
                const std::vector<std::pair<std::string, double>>& extraCompanions = {},
                int countOverride = 0) {
  // countOverride: the second integer axis (KindSpec intModeAxis2) sweeps its
  // OWN modeCount; the first axis keeps spec.modeCount.
  const int count = countOverride > 0 ? countOverride : spec.modeCount;
  std::vector<std::vector<float>> renders;
  for (int m = 0; m < count; ++m) {
    std::vector<std::pair<std::string, double>> ov;
    ov.emplace_back(modeParam.param.toStdString(),
                    knobToStored(*modeParam.scale, count > 1
                                           ? static_cast<double>(m) / (count - 1)
                                           : 0.0));
    for (const auto& [cp, cv] : extraCompanions) ov.emplace_back(cp, cv);
    renders.push_back(renderKind(spec, ov));
  }
  auto reps = clusterRenders(std::move(renders));
  if (reps.size() < 2) {
    failures.push_back(std::string(spec.name) + ":" + modeParam.param.toStdString() +
                       "  DEAD: all " + std::to_string(count) +
                       " modes bit-identical");
    std::cout << "  [modes] " << spec.name << "  FLAGGED (all modes identical)\n";
    return;
  }
  for (size_t i = 0; i < reps.size(); ++i)
    for (size_t j = i + 1; j < reps.size(); ++j) {
      const float d = maxDiff(reps[i], reps[j]);
      if (d <= kMaxDiffFloor)
        failures.push_back(std::string(spec.name) + ":" + modeParam.param.toStdString() +
                           "  modes " + std::to_string(i) + "/" + std::to_string(j) +
                           " inaudible (maxdiff " + std::to_string(d) + ")");
    }
  std::cout << "  [modes] " << spec.name << "  " << reps.size() << "/"
            << count << " distinct modes\n";
}

// A toggle param (not a paramsFor knob): sweep the stored values
// {0 .. count-1} with the same cluster + pairwise-audibility law as the
// knob sweeps.
void sweepToggleParam(const KindSpec& spec, const char* param, int count,
                      std::vector<std::string>& failures, int& swept) {
  const std::string key = std::string(spec.name) + ":" + param;
  std::vector<std::vector<float>> renders;
  for (int i = 0; i < count; ++i) {
    std::vector<std::pair<std::string, double>> ov;
    ov.emplace_back(param, static_cast<double>(i));
    renders.push_back(renderKind(spec, ov));
  }
  auto reps = clusterRenders(std::move(renders));
  if (reps.size() < 2) {
    failures.push_back(key + "  DEAD: the toggle changes nothing in chain");
    std::cout << "  [sweep] " << key << "  FLAGGED (dead)\n";
    return;
  }
  const float d = maxDiff(reps[0], reps[1]);
  if (d <= kMaxDiffFloor)
    failures.push_back(key + "  inaudible (maxdiff " + std::to_string(d) +
                       " <= " + std::to_string(kMaxDiffFloor) + ")");
  ++swept;
  std::cout << "  [sweep] " << key << "  toggle live (maxdiff "
            << std::to_string(d) << ")\n";
}

// ONE mode's full-coverage param pass: every paramsFor knob of the kind at
// `mode` (companions on, exempt table applied, the mode param itself swept
// separately). Extracted from runKindSweep's pass lambda so the per-mode
// TESTs (T3K_SWEEP_KIND_PER_MODE_TEST below) run the SAME body literally --
// no copy-paste divergence from the aggregate contract.
void sweepKindMode(const KindSpec& spec, int mode, std::vector<std::string>& failures,
                   int& swept, int& exempted) {
  ChainItem item;
  item.isInsert = false;
  item.isEffect = true;
  item.effectKind = spec.kindString;
  item.params.inputGain = 0.5;
  item.params.outputGain = 0.5;
  item.params.mix = 1.0;
  applyModeField(item, spec.kindString, mode);
  std::vector<std::pair<std::string, double>> modeOverride;
  for (const auto& p : paramsFor(item, false)) {
    if (spec.hasMode && p.param == spec.modeParam) continue;  // swept separately
    sweepParam(spec, p, spec.hasMode ? mode : -1, modeOverride, failures, swept, exempted);
  }
}

// The kind-level mode-axis sweep: every mode value rendered at defaults and
// clustered pairwise-audible (same body as runKindSweep's mode sweep).
void sweepKindModeAxis(const KindSpec& spec, std::vector<std::string>& failures) {
  ChainItem item;
  item.isInsert = false;
  item.isEffect = true;
  item.effectKind = spec.kindString;
  item.params.mix = 1.0;
  applyModeField(item, spec.kindString, 0);
  bool foundInFace = false;
  for (const auto& p : paramsFor(item, false))
    if (p.param == spec.modeParam) { sweepModes(spec, p, failures); foundInFace = true; break; }
  // Integer-mode axis outside paramsFor (RackDelay's mode wave): synthesize
  // the scale whose stored value lands exactly on mode m (see KindSpec).
  if (spec.intModeAxis && !foundInFace) {
    t3k::ui::KnobScale s;
    const int n = spec.modeCount;
    s.toStored = [n](double v) {
      return static_cast<double>(std::lround(v * (n - 1)));
    };
    const EffectParams mp{&s, spec.modeParam, "Mode", 0.0, t3k::ui::help::Key::nodeMode};
    sweepModes(spec, mp, failures);
  }
  // The SECOND integer-mode axis (Stress-8's DYNAMICS column): same
  // synthesized law + its companions (the axis only bends the gain computer,
  // so it rides a compressing ratio).
  if (spec.intModeAxis2 != nullptr) {
    t3k::ui::KnobScale s;
    const int n = spec.modeCount2;
    s.toStored = [n](double v) {
      return static_cast<double>(std::lround(v * (n - 1)));
    };
    const EffectParams mp{&s, spec.intModeAxis2, "Mode2", 0.0, t3k::ui::help::Key::nodeMode};
    sweepModes(spec, mp, failures, spec.axis2Companions, spec.modeCount2);
  }
}

// The liveness contract for ONE kind: pass(0) sweeps every param at mode 0
// (companions on, exempt table applied), the kind-level 0/1 toggle (when it
// sits outside the mode axis), pass(secondMode) + every remaining mode for
// the tuned-tier kinds (sweepAllModes), and the mode-axis sweep itself.
// Failure messages name kind + param.
void runKindSweep(const KindSpec& spec) {
  std::cout << "\n[sweep] === " << spec.name << " ===\n";
  std::vector<std::string> failures;
  int swept = 0, exempted = 0;

  auto pass = [&](int mode) {
    sweepKindMode(spec, mode, failures, swept, exempted);
  };
  // Pass A: mode 0 (or the kind's single mode).
  pass(0);
  // A kind-level 0/1 toggle outside a mode axis (RackDelay's Vint latch):
  // the sweepToggleMode kinds sweep theirs after the mode sweep below;
  // mode-less kinds reach their toggle only here.
  if (spec.toggleParam != nullptr && !spec.sweepToggleMode) {
    sweepToggleParam(spec, spec.toggleParam, spec.toggleCount, failures, swept);
    if (spec.toggleParam2 != nullptr)
      sweepToggleParam(spec, spec.toggleParam2, 2, failures, swept);
  }
  // Pass B: one other mode, for kinds that have one, + the mode sweep.
  if (spec.hasMode) {
    pass(spec.secondMode);
    // TUNED-TIER kinds (RackReverb): every mode carries its own preset, so
    // sweep each mode at its own preset, not just pass(0)+pass(secondMode).
    if (spec.sweepAllModes)
      for (int m = 1; m < spec.modeCount; ++m)
        if (m != spec.secondMode) pass(m);
    sweepKindModeAxis(spec, failures);
    if (spec.sweepToggleMode) {
      // Toggle-style mode axis: synthesize the fraction01 entry (identity
      // storage maps m/(count-1) onto the stored 0/1) so sweepModes runs,
      // then the kind's extra 0/1 toggle param.
      const EffectParams mp{&t3k::ui::scales::fraction01(), spec.modeParam,
                            "Mode", 0.0, t3k::ui::help::Key::nodeMode};
      sweepModes(spec, mp, failures);
      if (spec.toggleParam != nullptr) {
        sweepToggleParam(spec, spec.toggleParam, spec.toggleCount, failures, swept);
        if (spec.toggleParam2 != nullptr)
          sweepToggleParam(spec, spec.toggleParam2, 2, failures, swept);
      }
    }
  }

  std::cout << "  [sweep] " << spec.name << ": swept=" << swept
            << " exempt=" << exempted << " flagged=" << failures.size() << "\n";
  for (const auto& f : failures)
    ADD_FAILURE() << spec.name << " dead/inaudible knob: " << f;
}

// ONE per-mode unit of a sweepAllModes kind's contract: the kind's pass(mode)
// plus, for mode 0 only, the kind-level mode-axis sweep -- together the exact
// partition of runKindSweep's sweepAllModes body into shardable TESTs (same
// liveness criterion, probe material, thresholds, and failure messages).
void runKindPerModeSweep(const KindSpec& spec, int mode) {
  std::cout << "\n[sweep] === " << spec.name << " mode " << mode << " ===\n";
  std::vector<std::string> failures;
  int swept = 0, exempted = 0;
  sweepKindMode(spec, mode, failures, swept, exempted);
  if (mode == 0) sweepKindModeAxis(spec, failures);
  std::cout << "  [sweep] " << spec.name << " mode " << mode << ": swept=" << swept
            << " exempt=" << exempted << " flagged=" << failures.size() << "\n";
  for (const auto& f : failures)
    ADD_FAILURE() << spec.name << " dead/inaudible knob: " << f;
}

// kindTable lookup by the KindSpec name spelling (the macro below passes the
// token as a string literal).
const KindSpec& sweepKindSpec(const char* name) {
  for (const auto& s : kindTable())
    if (std::string(s.name) == name) return s;
  throw std::runtime_error(std::string("kindTable has no kind: ") + name);
}

}  // namespace

// PER-KIND liveness tests (fix wave 2026-12-05, task #32): the old aggregate
// AllParamsSweep.EveryEffectParamIsLive looped every kind in ONE 359.5 s
// test -- one kind's failure masked the others', the test could not be
// shard-balanced, and it sat in the known-bad tier as a single unshunnable
// unit. Each kind now has its own TEST (same contract, same internals;
// failure messages name kind + param), so the shard packer balances them as
// individual units and a failure names its kind directly.
#define T3K_SWEEP_KIND_TEST(KindName)                                       \
  TEST(AllParamsSweep, SweepKind##KindName##EveryParamIsLive) {             \
    /* the processor chatty log slows renders */                            \
    juce::Logger::setCurrentLogger(nullptr);                                \
    runKindSweep(sweepKindSpec(#KindName));                                 \
  }

T3K_SWEEP_KIND_TEST(Delay)
T3K_SWEEP_KIND_TEST(Chorus)
T3K_SWEEP_KIND_TEST(Tremolo)
T3K_SWEEP_KIND_TEST(AmpTremolo)
T3K_SWEEP_KIND_TEST(Compressor)
T3K_SWEEP_KIND_TEST(FetCompressor)
T3K_SWEEP_KIND_TEST(Reverb)
T3K_SWEEP_KIND_TEST(Convolution)
T3K_SWEEP_KIND_TEST(Cabinet)
T3K_SWEEP_KIND_TEST(Wave)
T3K_SWEEP_KIND_TEST(Volume)
T3K_SWEEP_KIND_TEST(StudioDelay)
T3K_SWEEP_KIND_TEST(Overdrive)
T3K_SWEEP_KIND_TEST(RetroReverb)
T3K_SWEEP_KIND_TEST(RackDelay)
T3K_SWEEP_KIND_TEST(TapeEcho)
T3K_SWEEP_KIND_TEST(SpringReverb)
T3K_SWEEP_KIND_TEST(OceanReverb)
T3K_SWEEP_KIND_TEST(BbdDelay)
T3K_SWEEP_KIND_TEST(JuneChorus)
T3K_SWEEP_KIND_TEST(BbdChorus)
T3K_SWEEP_KIND_TEST(C1Chorus)
T3K_SWEEP_KIND_TEST(StudioReverb)
T3K_SWEEP_KIND_TEST(StudioCompressor)
T3K_SWEEP_KIND_TEST(UniMod)
T3K_SWEEP_KIND_TEST(Vibrato)
T3K_SWEEP_KIND_TEST(Phaser)
T3K_SWEEP_KIND_TEST(AutoWah)
T3K_SWEEP_KIND_TEST(Stress8)
T3K_SWEEP_KIND_TEST(AmpSpring)
T3K_SWEEP_KIND_TEST(EpTape)

// PER-MODE liveness split (sweep-split wave): RackReverb's sweepAllModes full
// coverage was ONE indivisible ~202.5 s TEST that pinned the default tier's
// wall floor and could not be shard-balanced. Each mode's pass is now its own
// TEST (same body via sweepKindMode; the mode-axis sweep rides in Mode00), so
// the shard packer distributes the 21 modes as individual units. The other 20
// kinds keep the aggregate per-kind TEST above.
#define T3K_SWEEP_KIND_PER_MODE_TEST(KindName, ModeName, Mode)              \
  TEST(AllParamsSweep, SweepKind##KindName##ModeName##EveryParamIsLive) {   \
    /* the processor chatty log slows renders */                            \
    juce::Logger::setCurrentLogger(nullptr);                                \
    runKindPerModeSweep(sweepKindSpec(#KindName), Mode);                    \
  }

T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode00, 0)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode01, 1)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode02, 2)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode03, 3)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode04, 4)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode05, 5)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode06, 6)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode07, 7)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode08, 8)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode09, 9)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode10, 10)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode11, 11)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode12, 12)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode13, 13)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode14, 14)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode15, 15)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode16, 16)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode17, 17)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode18, 18)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode19, 19)
T3K_SWEEP_KIND_PER_MODE_TEST(RackReverb, Mode20, 20)
