// Typed chain state (port of chain.ts). Parsed once per revision
// from the backend's `getChainState` var; views read plain structs.
#pragma once

#include <juce_core/juce_core.h>

#include <iterator>
#include <optional>
#include <string>
#include <vector>

// The Stress-8 law table (the single spelling of the factory default faces --
// the same framework-free header KnobScale.h reads).
#include "Stress8Ranges.h"
#include "AmpSpringRanges.h"
#include "EpTapeRanges.h"

namespace t3k::ui {

// The lanes of the chain, in signal order: `head` (shared, ahead of a
// branch), the `left` and `right` chains (left alone in mono mode), `tail`
// (shared, after a merge).
enum class ChainSide { head, left, right, tail };
inline constexpr ChainSide kChainSides[] = {ChainSide::head, ChainSide::left, ChainSide::right, ChainSide::tail};
inline constexpr size_t kNumLanes = std::size(kChainSides);
// The two parallel chains.
inline bool isChain(ChainSide side) { return side == ChainSide::left || side == ChainSide::right; }
juce::String toString(ChainSide side);
ChainSide chainSideFromString(const juce::String& s);
// A lane's accessible name. The Left chain is "Chain" while it is the only
// one (mono mode).
juce::String laneName(ChainSide side, bool stereo);

// How a stereo source feeds the chain (see Processor.h, InputMode). `stereo`
// is the natural routing for the chain mode (a mono chain sums L+R; stereo
// chains take one channel each); `dualMono` runs a mono chain once per
// channel (two independent voices); `left` / `right` fold one channel onto
// both. Wire strings: "stereo" / "dual" / "left" / "right".
enum class InputMode { stereo, left, right, dualMono };
juce::String toString(InputMode mode);
InputMode inputModeFromString(const juce::String& s);

enum class EqBandType { lowcut, lowshelf, bell, highshelf, highcut };
juce::String toString(EqBandType type);
EqBandType eqBandTypeFromString(const juce::String& s);

inline constexpr int kEqNumBands = 6;
inline constexpr double kEqMinFreqHz = 20;
inline constexpr double kEqMaxFreqHz = 20000;
inline constexpr double kEqMaxAbsGainDb = 15;
inline constexpr double kEqMinQ = 0.1;
inline constexpr double kEqMaxQ = 10;

struct EqBand {
  EqBandType type = EqBandType::bell;
  double freqHz = 1000;
  double gainDb = 0;
  double q = 1;

  // A bell/shelf at ~0 dB is inert; cuts shape by nature.
  bool isActive() const;
  juce::var toVar() const;
};

// The two type choices a band position allows (first: cut/shelf, last:
// shelf/cut, middle: bell only).
std::vector<EqBandType> eqBandTypeOptions(int index);

struct BlockEqParams {
  bool enabled = false;
  bool pre = false;
  std::vector<EqBand> bands;

  bool isFlat() const;
};

// NAM slimmable-size requests: 0 = lite, 1 = full; >= 0.5 displays as full.
inline constexpr double kSlimSizeLite = 0;
inline constexpr double kSlimSizeFull = 1;
inline bool isSlimSizeFull(double slimSize) { return slimSize >= 0.5; }

// How an IR block runs its file (the processor's `irImage`): in stereo, or
// in mono (the left channel on both sides) and why. Only `stereo` and
// `monoUser` are the user's choice; the rest are the chain's or the rig's.
// `none`: not a loaded IR block.
enum class IrImage { none, stereo, monoUser, monoFile, monoNamAfter, monoStereoChains, monoDualMono, monoOutput };
IrImage irImageFromString(const juce::String& s);

struct BlockParams {
  bool enabled = true;
  bool normalize = true;
  double slimSize = 0;
  double inputGain = 0.5;
  double outputGain = 0.5;
  double mix = 1;
  BlockEqParams eq;
};

struct ToneModelRef {
  int id = 0;
  juce::String name;
  // Local tones only: the stash copy, and the hash of what it plays
  // (ToneIdentity finds the file's TONE3000 tone by it; "" when it has none).
  juce::String modelUrl;
  juce::String contentHash;
};

struct ToneUserRef {
  juce::String username;
  juce::String avatarUrl;
};

// Slim tone projection shipped by native (makeToneSummary in ProcessorChain.cpp).
struct ToneSummary {
  int id = 0;
  juce::String title;
  juce::String format;
  juce::String gear;
  bool local = false;
  juce::String image;       // first image only
  juce::String localImage;  // a local folder's cover image (a file URL)
  // What the tile draws: TONE3000 artwork first, the folder's own otherwise.
  const juce::String& artwork() const { return image.isNotEmpty() ? image : localImage; }
  std::optional<ToneUserRef> user;
  juce::String publishedAt;
  std::vector<ToneModelRef> models;
  int modelsCount = 0;
  int a2ModelsCount = 0;
  int downloadsCount = 0;
  int favoritesCount = 0;
  std::optional<bool> isFavorite;
  juce::String url;

  // Models this plugin loads: A2 for NAM, otherwise models_count.
  int catalogModelCount() const;
  bool isNam() const { return format.equalsIgnoreCase("nam"); }
  // A TONE3000 tone, with a page, counts and a creator: one loaded from the
  // catalog, or local files shown as the tone they match (ToneIdentity gives
  // them its id). `local` says where the models come from; this says what
  // the tone is.
  bool inCatalog() const { return !local || id != 0; }
};

// StudioReverb voice-0 factory mod defaults (0..1 knob space) for ChainItem's
// member initializers and ChainState.cpp's parse fallbacks. Declared here,
// defined in ChainState.cpp as forwarders to ChainBlock.h's
// ::srverbVoice0Mod*01() — the single source the DSP-side block seeds from —
// because ChainState.h must not pull in ChainBlock.h (JUCE audio + every
// engine header). A stale literal here drifts from what a fresh chain shows.
double srverbVoice0ModRate01();
double srverbVoice0ModDepth01();

struct ChainItem {
  std::string blockId;
  bool isInsert = true;

  // Tone-block fields (unused for inserts).
  ToneSummary tone;
  int activeModelId = 0;
  bool loaded = false;
  bool loadFailed = false;
  bool modelLoading = false;
  bool irLong = false;
  IrImage irImage = IrImage::none;
  std::optional<double> inputLevelDbu;
  std::optional<double> outputLevelDbu;
  BlockParams params;

  // Built-in effect (Delay / Chorus); unused for tones.
  bool isEffect = false;
  juce::String effectKind = "delay";
  double delayTimeMs = 250.0;
  double delayFeedback = 0.35;
  double delayDamping = 0.0;
  double delaySpread = 0.0;
  double chorusRateHz = 0.8;
  double chorusDepthMs = 1.5;
  double chorusSpread = 1.0;
  double chorusTone = 0.0;    // REAL dB: -18 (dark/warm) .. 0 (flat) .. +18 (bright)
  int chorusWave = 0;           // LFO shape: 0=sine, 1=triangle, 2=saw, 3=square
  double delayBpm = 120.0;      // sync-mode tempo (BPM)
  int delaySubdivision = 6;     // Quarter (index into the 9 note values)
  bool delaySynced = false;     // Time knob in note mode vs static ms
  int delayMode = 0;            // 0=Digital,1=Tape,2=BBD,3=Mod,4=MemGuy (Delay::kNumModes)
  double delayPing = 0.0;       // Digital signature (0..1)
  double delayHeads = 0.0;      // Tape signature (0..1 -> 1..4 heads)
  double delayChip = 0.0;       // BBD signature (0..1)
  double delayMod = 0.0;        // Mod signature (0..1)
  // Audit W2-6: defaults mirror the fresh-block law (the engine constants
  // Delay::kRate*DefaultHz; the ChainBlock rows use the same constants and
  // ChainState.cpp parses with them). This UI header cannot include
  // effects/delay/Delay.h, so the values are duplicated with a source
  // citation -- the pin test (chain_load_param_restore_tests.cpp) holds the line.
  double delayMmRateHz = 0.8;   // MemGuy (5) signature: waver speed Hz (0.5..30), stock 0.8
  double delayMagRateHz = 1.0;  // Magnetic (4) signature: wobble speed Hz (0.5..30), stock 1.0 slow wow
  double delayRateHz = 1.5;     // Mod signature: wobble speed Hz (0.5..30; classic 5 Hz; stock 1.5)
  // Studio Delay (EffectKind::StudioDelay): 17-mode modelled delay.
  int studioDelayMode = 0;          // 0..16 (StudioDelay::kNumModes)
  double studioDelayTimeMs = 320.0;
  double studioDelayFeedback = 0.35;
  double studioDelayTone = 0.5;
  double studioDelaySpread = 0.0;
  double studioDelayMod = 0.0;
  double studioDelayDensity = 0.0;  // 0..4 sub-variant
  double studioDelayDucking = 0.0;
  double studioDelayEqLow = 0.0;
  double studioDelayDiffSize = 0.5;
  double studioDelayColorDrive = 0.0;
  double studioDelayColorAge = 0.0;
  int studioDelayStyle = 1;
  bool studioDelayTapA = false, studioDelayTapB = false,
       studioDelayTapC = false, studioDelayTapD = false;
  double studioDelayModRate = 0.5;  // 0..1 -> Hz
  double studioDelayWidth = 0.5;    // 0..1 M/S width fold (scheme (a))
  double studioDelayAir = 0.0;      // 0..1 wet-side high-shelf sparkle (Air)
  // BBD Delay (EffectKind::BbdDelay): the analog bucket-brigade delay.
  // All params normalised 0..1 except mode (mirrors ChainBlock.h defaults;
  // house rule: these parse defaults == ChainBlock == BbdDelay::Params ==
  // ProcessorState load fallbacks. Time law ms(t) = t*2000 -> 270 ms = 0.135).
  int bbdDelayMode = 0;              // 0..kNumModes-1 (BbdDelay::kNumModes = 9 mode wave)
  double bbdDelayTime = 0.135;       // 0..1 -> delay ms: 270 ms
  double bbdDelayFeedback = 0.3;     // 0..1 -> loop gain: 30%
  double bbdDelayTone = 0.5;         // 0..1 -> damping
  double bbdDelayModRate = 0.5;      // 0..1 -> BBD warble rate
  double bbdDelayModDepth = 0.5;     // 0..1 -> BBD warble depth
  double bbdDelayWidth = 0.5;        // 0..1 -> stereo width
  double bbdDelayGrain = 0.0;        // 0..1 -> allpass coloration (0 = clean digital default)
  double bbdDelayDirt = 0.0;         // 0..1 -> saturation
  // Tap spine (the 2026-12 wave; mirrors ChainBlock.h -- appended after dirt).
  double bbdDelayTime2 = 0.2;        // 0..1 -> tap 2 delay (same ms law)
  double bbdDelayTime3 = 0.3;        // 0..1 -> tap 3 delay
  double bbdDelayLevel2 = 1.0;       // 0..1 -> tap 2 read level
  double bbdDelayLevel3 = 1.0;       // 0..1 -> tap 3 read level
  double bbdDelayTap2 = 0.0;         // 0/1: tap 2 into the wet sum (default off)
  double bbdDelayTap3 = 0.0;         // 0/1: tap 3 into the wet sum (default off)
  double bbdDelayTap1 = 1.0;         // 0/1: the MAIN read into the wet sum (default ON)
  // Tape Echo (EffectKind::TapeEcho): three-head tape delay + spring reverb.
  // All params normalised 0..1 except age (0..2)
  // (mirrors ChainBlock.h defaults).
  double tapeEchoHead1 = 1.0;        // 0/1: read head 1 (1x) into playback
  double tapeEchoHead2 = 0.0;        // 0/1: read head 2 (1.9x) into playback
  double tapeEchoHead3 = 0.0;        // 0/1: read head 3 (2.75x) into playback
  double tapeEchoRev = 0.0;          // 0/1: spring tank return on/off
  double tapeEchoRate = 0.5;         // 0..1 tape speed; sync = detent 0..10
  double tapeEchoIntensity = 0.3;    // 0..1 regeneration
  double tapeEchoInput = 0.8;        // 0..1 record/spring drive
  double tapeEchoRecord = 1.0;       // 0/1 record feed toggle
  double tapeEchoAge = 0.0;          // 0..2: 0=New, 1=Used, 2=Old
  double tapeEchoNoise = 0.0;        // 0..1 noise bed level
  double tapeEchoHum = 0.0;          // 0/1: 0=60 Hz, 1=50 Hz
  double tapeEchoWow = 0.25;         // 0..1 wow & flutter depth
  double tapeEchoBass = 0.5;         // 0..1 echo return bass
  double tapeEchoTreble = 0.5;       // 0..1 echo return treble
  double tapeEchoEchoLevel = 0.7;    // 0..1 echo return level
  double tapeEchoReverbLevel = 0.5;  // 0..1 spring return level
  double tapeEchoSpring = 1.0;       // 0/1 spring type (Classic law + Tape clamps on/off)
  double tapeEchoSync = 0.0;         // 0/1 tempo sync
  double tapeEchoEchoPan = 0.5;      // 0..1
  double tapeEchoReverbPan = 0.5;    // 0..1
  double tapeEchoDwell = 0.7;        // 0..1 spring/reverb drive
  double tapeEchoSpringSize = 0.8;   // 0..1 -> SpringReverb size (tank delay length)
  double tapeEchoSpringDecay = 0.8;  // 0..1 -> SpringReverb resonance (decay/feedback)
  double tapeEchoSpringDark = 0.65;    // 0..1 -> SpringReverb damping (return brightness)
  double tapeEchoSpringDiffuse = 0.60; // 0..1 -> SpringReverb dispersion stages
  double tapeEchoWidth = 0.5;        // 0..1 stereo WIDTH of the wet (M/S fold; 0 = mono, 0.5 = native, 1 = extended)
  double tapeEchoDetune = 0.5;         // 0..1 tape speed DETUNE (0.5 = 0 %, ends = +/-1.5 %)
  int tapeEchoMode = 0;             // 0..6 (TapeEcho::kNumModes); 0 = Standard (mode wave; APPEND-ONLY save contract)
  double tapeEchoPingPong = 0.0;    // 0/1 ping-pong toggle (round 2; rackDelayPingPong precedent; APPEND-ONLY save contract)
  // Imperator (EffectKind::Imperator): single-channel overdrive block.
  // Mirrors ChainBlock.h defaults; volume stores the audio-taper gain,
  // clipMode/supply are 0..2 selects.
  double imperatorDrive = 0.5;
  double imperatorTone = 0.5;
  double imperatorPresence = 0.0;
  double imperatorVolume = 0.126;      // audio-taper stored gain (~-18 dB noon)
  double imperatorClipMode = 1;        // 0..2: clipper off / soft / hard
  double imperatorSupply = 0;          // 0..2: 9 V / 12 V / 18 V
  // Timotheos (EffectKind::Timotheos): transparent overdrive block.
  // Mirrors ChainBlock.h defaults; clip/supply are 0..2 selects and level
  // stores the knob position (the engine applies the audio-taper law
  // internally).
  double timotheosDrive = 0.40;
  double timotheosBass = 0.55;   // bass CUT (up = more cut)
  double timotheosTone = 0.45;   // treble CUT (up = darker)
  double timotheosLevel = 0.65;  // knob position (engine owns the taper)
  double timotheosClip = 1;      // 0..2: Hard / Open / Soft
  double timotheosSupply = 0;    // 0..2: 9 V / 12 V / 18 V
  // Echo Boost (EffectKind::EchoBoost): single-JFET clean boost block.
  // Mirrors ChainBlock.h defaults; mode/trimLink/outputLoad are small-int
  // selects and volume stores the knob position (engine owns the law).
  double echoBoostVolume = 0.5;
  double echoBoostMode = 2;        // 0..2 stored: 0 Bright / 1 Mid / 2 Dark (the tile's Tone strip reads Dark|Mid|Brt -- UI-side swap, EffectTile.cpp)
  double echoBoostInputTrim = 0.5; // -12..+12 dB
  double echoBoostOutputTrim = 0.5;
  double echoBoostTrimLink = 0;    // 0/1 (the tile's Link toggle button)
  double echoBoostOutputLoad = 0;  // 0..2 stored: 68 k (Vint) / 1 M (Mod) / none (Hifi)
  // Studio Chorus (EffectKind::StudioChorus): the studio chorus block. All
  // params normalised 0..1 (mirrors ChainBlock.h defaults).
  int studioChorusMode = 0;          // 0..9 (StudioChorus::kNumModes); preset loader
  double studioChorusRate = 0.30;      // 0..1 LFO rate
  double studioChorusDepth = 0.5;      // 0..1 modulation depth
  double studioChorusOffset = 0.5;     // 0..1 base delay offset
  double studioChorusWidth = 0.70;     // 0..1 stereo width
  double studioChorusColor = 0.5;      // 0..1 tone color
  double studioChorusTone = 0.5;       // 0..1 brightness/tone
  double studioChorusInput = 0.5;      // 0..1 input gain
  double studioChorusOutput = 0.5;     // 0..1 output gain
  double studioChorusPan = 0.5;        // 0..1 pan
  double studioChorusDelay = 0.50;     // 0..1 -> 2..35 ms (log) base/centre delay
  double studioChorusHpf = 0.0;        // 0..1 -> 20..500 Hz (log) wet HPF (0 = bypass)
  // Uni-Mod (EffectKind::UniMod): ensemble-style opto phase modulation. All
  // params normalised 0..1 (mirrors ChainBlock.h defaults).
  double uniModSpeed = 0.5;         // 0..1 -> 0.05..7.6 Hz LFO rate
  double uniModIntensity = 0.65;    // 0..1 LFO depth into the lamp drive
  double uniModSwirl = 0.25;        // 0..1 STATIC lamp drive bias
  double uniModDrive = 0.5;         // 0..1 clipper amount (0 = transparent)
  double uniModMatch = 0.5;         // 0..1 internal dry/wet trim (notch depth)
  double uniModTone = 0.5;          // 0..1 (0.5 = noon = bit-transparent)
  double uniModFeedback = 0.0;      // 0..1 resonance (loop gain capped < 1)
  double uniModSpread = 0.5;        // 0..1 L/R LDR mismatch (0 = bit-identical)
  double uniModWidth = 0.5;         // 0..1 M/S side gain (0.5 = noon)
  int uniModMode = 0;               // 0 = Chorus, 1 = Vibrato
  int uniModSpeedDiv2 = 0;          // 0 = /1, 1 = /2 sub-octave
  int uniModBig = 0;                // 0 = off, 1 = Big (greatly strengthened)
  // June Chorus (EffectKind::JuneChorus): dual-voice studio chorus. All params
  // normalised 0..1; the rates are a straight-Hz face (mirrors ChainBlock.h
  // defaults).
  double juneChorusC1Enable = 1.0;     // 0/1: voice 1 on/off
  double juneChorusC2Enable = 0.0;     // 0/1: voice 2 on/off (off by default)
  double juneChorusC1Rate = 0.5;       // 0..1 -> LFO Hz (0.5 = 0.5 Hz)
  double juneChorusC2Rate = 0.83;      // 0..1 -> LFO Hz (0.83 = 0.83 Hz)
  double juneChorusDepth = 0.5;        // 0..1 modulation depth (0.5 = the original 0.3 amount)
  double juneChorusC1Time = 0.35;      // 0..1 M1 base delay (0.35 = 7.0 ms)
  double juneChorusC2Time = 0.35;      // 0..1 M2 base delay (0.35 = 7.0 ms)
  double juneChorusC1Tone = 0.87;      // 0..1 M1 LP cutoff (0.87 = 0.95)
  double juneChorusC2Tone = 0.87;      // 0..1 M2 LP cutoff (0.87 = 0.95)
  double juneChorusFeedback = 0.0;     // 0..1 (0 = off)
  double juneChorusWidth = 0.5;      // 0..1 -> house M/S side gain on the 2ch WET (0=mono, 0.5=stock/unity, 1=extended); decorrelates the two anti-phase voices on the averaged input (see JuneChorus.h)
  double juneChorusC1Level = 0.5;      // 0..1 per-voice gain (0.5 = 0 dB)
  double juneChorusC2Level = 0.5;      // 0..1 per-voice gain (0.5 = 0 dB)
  int juneChorusMode = 0;              // 0..kNumModes-1 (JuneChorus::kNumModes = 9 mode wave)
  // Vibrato (EffectKind::Vibrato): the dedicated pitch-vibrato block. All
  // params normalised 0..1 (mirrors ChainBlock.h defaults).
  double vibratoRate = 0.5;         // 0..1 -> LFO Hz (two-segment log 0.1..1.6..10)
  double vibratoDepth = 0.5;        // 0..1 -> 0..+-1.2 ms excursion @48k
  double vibratoTime = 0.4;         // 0..1 -> 2..14 ms base delay
  double vibratoSpread = 0.0;       // 0..1 -> L/R LFO phase offset 0..180 degrees
  double vibratoTone = 0.5;         // 0..1 -> wet LP 2..20 kHz log (HIGH = brighter)
  double vibratoFeedback = 0.0;     // 0..1 -> loop gain 0..0.9 (capped)
  int vibratoMode = 0;              // 0..kNumModes-1 (Vibrato::kNumModes = 4 mode wave)
  // Phaser (EffectKind::Phaser): the dedicated phaser block. All params
  // normalised 0..1 (mirrors ChainBlock.h defaults).
  double phaserRate = 0.5;          // 0..1 -> LFO Hz (two-segment log 0.05..0.5..5.0)
  double phaserDepth = 0.55;        // 0..1 -> octave sweep width (per-mode floor)
  double phaserFeedback = 0.5;      // 0..1 -> BIPOLAR loop gain +-0.9 (noon = 0)
  double phaserTone = 0.6;          // 0..1 -> sweep ceiling (HIGH = brighter)
  int phaserMode = 0;               // 0..kNumModes-1 (Phaser::kNumModes = 4 mode wave)
  // AutoWah (EffectKind::AutoWah): the dedicated envelope filter block. All
  // params normalised 0..1 (mirrors ChainBlock.h defaults).
  double autoWahSensitivity = 0.60;          // 0..1 -> env->cutoff drive
  double autoWahAttack = 0.5;                // 0..1 -> 1..100 ms (log)
  double autoWahRelease = 0.4621316888892222; // 0..1 -> 20..800 ms (log)
  double autoWahMinFreq = 0.4259687322722811; // 0..1 -> 120..1200 Hz (log)
  double autoWahMaxFreq = 0.6431664947275296;  // 0..1 -> 800..5000 Hz (log)
  double autoWahResonance = 0.7560699358096267; // 0..1 -> Q 0.7..12 (log)
  int autoWahMode = 2;                // 0..kNumModes-1 (AutoWah::kNumModes = 4); DEFAULT Quack -- the 2026-12-15 audition ruling
  int autoWahDirection = 0;           // 0..kNumDirections-1 (Up/Down)
  // BBD Chorus (EffectKind::BbdChorus): bucket-brigade chorus (jpcima
  // ensemble-chorus port). All params normalised 0..1; the engine maps to
  // real units (mirrors ChainBlock.h defaults).
  double bbdChorusMix = 0.5;       // 0..1 -> wet gain sqrt(mix) (0.5 = 0.707)
  double bbdChorusDelay = 0.12;    // 0..1 -> design delay (actual line delay ≈ 2×; ChainBlock fresh law)
  double bbdChorusRegen = 0.08;    // 0..1 -> BBD line regen 0..0.2 engine cap (line feedback; the stabilization deviation documented in BbdChorus.cpp applyParams)
  double bbdChorusStages = 0.25;   // 0..1 -> 5 detents 512/1024/2048/4096/8192
  double bbdChorusWave = 0.0;      // 0..1 -> 5 detents Sine/Square/Saw/Ramp/Triangle
  double bbdChorusSlowRate = 0.35; // 0..1 -> 0.01..2 Hz "chorus" LFO rate
  double bbdChorusFastRate = 0.3;  // 0..1 -> 2..10 Hz "vibrato" LFO rate
  double bbdChorusDepth = 0.5;     // 0..1 -> clock-mod depth range scale
  double bbdChorusDetune = 0.0;    // 0..1 -> per-LFO ensemble detune ±2%·r (redrawn 50-200 ms, slewed)
  double bbdChorusAA = 0.4;        // 0..1 -> AA cutoff 5k..22 kHz
  double bbdChorusLpfFreq = 0.4;   // 0..1 -> output LPF 500..20000 Hz
  double bbdChorusLpfQ = 0.65;     // 0..1 -> output LPF Q 0.05..1.0
  double bbdChorusWidth = 0.5;     // 0..1 -> M/S side gain on the WET (0=mono, 0.5=stock/unity, 1=extended)
  double bbdChorusClarity = 0.0;   // 0..1 -> wet grain-cleanup LPF 24k..6 kHz exponential (0=full grain, 1=clean); always live, Clean does not override it
  double bbdChorusClean = 1.0;     // 0/1 toggle (default ON, ChainBlock fresh law) -> gain-stage down into the grain stage + make up after + shaper 0 + noise 0 (cleaner); Clarity stays independently live
  int bbdChorusMode = 0;           // 0..BbdChorus::kNumModes-1 (the mode wave; appended LAST -- matches BbdChorus::Params order)
  // C-1 Chorus (EffectKind::C1Chorus): classic 512-stage BBD chorus ensemble.
  // All params normalised 0..1; the engine maps to real units (mirrors
  // ChainBlock.h defaults). The block Mix stays the standard block-level
  // params.mix -- NOT a c1 field (the bbdChorus pattern: no engine mix param).
  double c1ChorusLevel = 0.5;        // 0..1 chorus return level
  double c1ChorusIntensity = 0.5;    // 0..1 modulation intensity
  double c1ChorusVibDepth = 0.5;     // 0..1 vibrato depth
  double c1ChorusVibRate = 0.5;      // 0..1 -> 0.5..8 Hz vibrato rate
  double c1ChorusStereoSpread = 1.0; // 0..1 continuous L/R spread (default 1 = hard dry-left/wet-right)
  int c1ChorusMode = 0;              // 0..C1Chorus::kNumModes-1 (Chorus family 0/2/3/4, Vibrato family 1/5/6/7)
  // Stress-8 (EffectKind::Stress8): stereo compressor. All params normalised
  // 0..1; the engine maps to real units (mirrors ChainBlock.h defaults; the
  // 2026-12 input redesign: trim centred at 0 dB, drive inserts at +14 dB).
  // The block Mix stays the standard block-level params.mix -- NOT a stress8
  // field.
  double stress8InputGain = stress8::kS8GainDefaultFace;  // 0..1 -> drive 0..+30 dB (factory default +14 dB; the "Gain" knob)
  double stress8Threshold = 0.55;    // 0..1 -> threshold -40..0 dBFS (0.55 = -18 dBFS)
  double stress8Attack = 0.5;        // 0..1 -> attack 0.05..30 ms (log)
  double stress8Release = 0.5;       // 0..1 -> release 50..3500 ms (log)
  double stress8Hpf = 0.0;           // 0..1 -> audio HPF: 0 = Off, (0..1] -> 20..500 Hz log
  double stress8OutputGain = 0.5;    // 0..1 -> makeup -24..+24 dB
  double stress8EqLowGain = 0.5;     // 0..1 -> low shelf -12..+12 dB
  double stress8EqLowFreq = 0.465;   // 0..1 -> 30..400 Hz log (~100 Hz)
  double stress8EqMidGain = 0.5;     // 0..1 -> mid peak -12..+12 dB
  double stress8EqMidFreq = 0.5;     // 0..1 -> 200..5000 Hz log (1 kHz)
  double stress8EqMidQ = 0.143;      // 0..1 -> 0.5..4.0 (~1.0)
  double stress8EqHighGain = 0.5;    // 0..1 -> high shelf -12..+12 dB
  double stress8EqHighFreq = 0.667;  // 0..1 -> 2000..16000 Hz log (~8 kHz)
  // The input trim (the "Input" knob): applied FIRST, ahead of the drive.
  double stress8InputTrim = stress8::kS8InputTrimDefaultFace;  // 0..1 -> trim -24..+24 dB (0.5 = 0 dB)
  int stress8Ratio = 0;              // 0..Stress8DSP::kNumRatios-1 (1:1 .. NUKE)
  int stress8DetectorMode = 0;       // 0..Stress8DSP::kNumDetectorModes-1
  int stress8AudioMode = 0;          // 0..Stress8DSP::kNumAudioModes-1 (COLOR axis)
  int stress8DynamicsMode = 0;       // 0..Stress8DSP::kNumDynamicsModes-1 (DYNAMICS axis)
  // LEGACY: the engine links the stereo detector by default; kept for state
  // compatibility only (nothing feeds it to the engine).
  double stress8StereoLink = 1.0;
  // AmpSpring (EffectKind::AmpSpring): stereo spring reverb -- preamp drive
  // into a spring-tank recirculation loop. Defaults MUST match ChainBlock.h
  // + AmpSpringDSP.h (house rule; the quiet/unity operating point).
  double ampSpringDrive = 0.5;       // 0..1 -> Dwell -24..+24 dB (0.5 = 0 dB clean; display name "Dwell", key kept for save-compat)
  double ampSpringHpf = 0.0;         // 0..1 -> preamp HPF: 0 = Off, (0..1] -> 20..800 Hz log
  double ampSpringLpf = 1.0;         // 0..1 -> preamp LPF: 1 = Off, [0..1) -> 300..18000 Hz log
  int ampSpringPreampType = ampspring::kASPreampTypeDefault;  // 0..AmpSpringDSP::kNumPreampTypes-1 (factory voice: Clean)
  double ampSpringPredelay = 0.0;    // 0..1 -> pre-delay 0..40 ms
  double ampSpringTension = 0.5;     // 0..1 -> spring tension 0..10
  double ampSpringDecay = 0.5;       // 0..1 -> tank decay 0..10 (loop damping)
  double ampSpringExcitation = 0.35;  // 0..1 -> attack-excitation boost 0..10
  double ampSpringWidth = 1.0;       // 0..1 -> stereo width 0..10 (10 = widest)
  double ampSpringDucking = 0.0;     // 0..1 -> duck depth 0..100 % (Verb + Duck)
  double ampSpringMid = 0.5;         // 0..1 -> midrange bell -12..+12 dB (0.5 = 0 dB)
  double ampSpringPresence = 0.0;    // 0..1 -> presence peak 0..+6 dB
  double ampSpringVolume = 0.5;      // 0..1 -> output volume -12..+12 dB
  int ampSpringModel = ampspring::kASModelDefault; // 0..AmpSpringDSP::kNumModels-1 (tank model; factory: Surf)
  int ampSpringMixMode = 1;          // 0..AmpSpringDSP::kNumMixModes-1 (Pre/Verb/Verb+Duck)
  // The user MODULATOR (the mod wave; append-only tail): both default OFF
  // (rate 0 / depth 0) -- the fresh-insert sound is untouched.
  double ampSpringModRate = 0.0;     // 0..1 -> drift rate 0..8 Hz (face^2 skew)
  double ampSpringModDepth = 0.0;    // 0..1 -> drift travel 0..2 ms (linear)
  // EpTape (EffectKind::EpTape): stereo tape echo -- preamp drive into a
  // variable-speed tape delay with feedback/sustain, sound-on-sound loop,
  // varispeed wobble and tape age. Defaults MUST match ChainBlock.h +
  // EpTapeDSP.h (house rule; the quiet/unity operating point).
  double epTapeDelay = eptape::kEpDelayDefaultFace;         // 0..1 -> echo delay 10..1500 ms (270 ms factory)
  double epTapeSustain = eptape::kEpSustainDefaultFace;     // 0..1 -> Feedback 0..100 % display (engine law 0..10; self-oscillates near 50 %)
  double epTapeRecord = eptape::kEpRecordDefaultFace;       // 0..1 -> record level 0..1 (0.707 = -3 dB)
  double epTapeVolume = eptape::kEpVolumeDefaultFace;       // 0..1 -> echo volume 0..1
  double epTapeBass = eptape::kEpBassDefaultFace;           // 0..1 -> echo tone bass -15..+15 dB (0.5 = 0 dB)
  double epTapeTreble = eptape::kEpTrebleDefaultFace;       // 0..1 -> echo tone treble -15..+15 dB (0.5 = 0 dB)
  double epTapeVarispeed = eptape::kEpVarispeedDefaultFace; // 0..1 -> varispeed 3..15 IPS (0.2667 = 6.2 factory)
  double epTapeNoise = eptape::kEpNoiseDefaultFace;         // 0..1 -> noise/hum bed 0..100 % (60 Hz hum)
  double epTapeDucking = eptape::kEpDuckingDefaultFace;     // 0..1 -> ducking depth 0..100 %
  double epTapeAge = eptape::kEpAgeDefaultFace;             // 0..1 -> tape age 0..100 % (1.0 = clean tape)
  double epTapeInGain = eptape::kEpInDefaultFace;           // 0..1 -> input trim -48..+48 dB (0.5 = 0 dB)
  double epTapeOutGain = eptape::kEpOutDefaultFace;         // 0..1 -> output trim -48..+48 dB (0.5 = 0 dB)
  double epTapeMix = eptape::kEpMixDefaultFace;             // 0..1 -> engine wet/dry mix 0..100 % (STATE CARRIER ONLY: the 2026-12 wave pinned the engine fully wet -- the block Mix owns the blend; knob removed)
  int epTapeMode = eptape::kEpModeDefault;                  // 0..EpTapeDSP::kNumModes-1 (Echo / Off / SoundOnSound + the character voicings; APPEND-only)
  int epTapePreampType = eptape::kEpPreampTypeDefault;      // 0..EpTapeDSP::kNumPreampTypes-1 (Early / Late / FET / Tube / Clean / Grit / Modern / Fat / Air; APPEND-only)
  double epTapeMid = eptape::kEpMidDefaultFace;             // 0..1 -> echo tone mid bell -12..+12 dB (0.5 = 0 dB flat)
  double epTapeWow = eptape::kEpWowDefaultFace;             // 0..1 -> wow depth scale 0..100 % (1.0 = the full wear wobble law)
  double epTapeFlutter = eptape::kEpFlutterDefaultFace;     // 0..1 -> read-path flutter depth 0..100 % (0.25 = subtle factory shimmer)
  // The playback-head routing toggles (the TapeEcho head precedent; APPEND-only
  // tail). Pure 0/1 routing: H1 = the base delay, H2 = 1.9x, H3 = 2.75x.
  double epTapeHead1 = eptape::kEpHead1Default;       // 0/1: playback head 1 (1x) into the sum
  double epTapeHead2 = eptape::kEpHead2Default;       // 0/1: playback head 2 (1.9x) into the sum
  double epTapeHead3 = eptape::kEpHead3Default;       // 0/1: playback head 3 (2.75x) into the sum
  // RackDelay (EffectKind::RackDelay): 80s studio rack delay -- a continuous
  // 10..1500 ms time (stored 0..1) plus feedback/drive/HP/Dark/bits. Defaults
  // MUST match ChainBlock.h + RackDelay.h (house rule; the vint/rate48/bits/high
  // fields are the Vint latch's re-seed set, vint = 1 factory default).
  double rackDelayTime = 260.0 / 1490.0; // 0..1 -> 10..1500 ms (default = 270 ms)
  double rackDelayLevel1 = 1.0;        // 0..1 -> the FIRST tap's level (1 = 100%; 0 = silent / tap 1 off)
  double rackDelayFeedback = 0.30;     // 0..1 -> feedback gain 0..0.95 (default 0.30)
  double rackDelayDrive = 0.0;         // 0..1 -> +0..+12 dB input gain
  double rackDelayHigh = 1.0 / 3.0;    // 0..1 -> HP cutoff 20..200 Hz (80 Hz vintage floor, Vint latch set)
  double rackDelayDark = 0.7;          // 0..1 -> LP cutoff 2000..12000 Hz
  double rackDelayBits = 1.0;          // 0..3 detent -> 8/12/16/24-bit (1 = 12-bit, Vint latch set)
  double rackDelayWidth = 0.5;        // 0..1 stereo WIDTH of the wet (M/S fold; 0 = mono, 0.5 = native, 1 = extended)
  double rackDelayTime2 = 503.0 / 1490.0; // 0..1 -> 10..1500 ms, the SECOND tap's time (default = 513 ms)
  double rackDelayLevel2 = 1.0;        // 0..1 -> the SECOND tap's level (default 100%; T2 OFF by default -> inert until enabled)
  double rackDelayTap1 = 1.0;          // 0/1: Tap 1 enable button (1 = on; 0 = output silenced)
  double rackDelayTap2 = 0.0;          // 0/1: Tap 2 enable button (0 = gated, default; 1 = on at level2)
  double rackDelayTime3 = 733.0 / 1490.0; // 0..1 -> 10..1500 ms, the THIRD tap's time (default = 743 ms)
  double rackDelayLevel3 = 1.0;        // 0..1 -> the THIRD tap's level (default 100%; T3 OFF by default -> inert until enabled)
  double rackDelayTap3 = 0.0;          // 0/1: Tap 3 enable button (0 = gated, default; 1 = on at level3)
  double rackDelayTime2x = 0.0;        // 0/1: the 2x button (1 = double the delay time)
  double rackDelayRate48 = 0.0;        // 0/1: the 24k/48k button (0 = 24 kHz vintage default, Vint latch set)
  double rackDelayModRate = 0.05;      // Hz: LFO wobble speed (0.01..1.0)
  double rackDelayModDepth = 0.05;     // 0..1: LFO wobble depth (0 = OFF; default 0.05)
  double rackDelayNoise = 0.0;         // 0..1: dither noise (0 = OFF, generates nothing; 1 = pure TPDF, bit-identical)
  double rackDelayVint = 1.0;          // 0/1: the Vint latch (1 = vintage factory default)
  // Mode wave (2026-12): the mode axis (0..8, RackDelay::Mode; APPEND-ONLY
  // save contract) + the PP toggle (0/1). Defaults match ChainBlock.h +
  // RackDelay.h (house rule).
  int rackDelayMode = 0;             // 0..8 (RackDelay::kNumModes); 0 = Standard
  double rackDelayPingPong = 0.0;    // 0/1: the PP toggle (0 = off, bit-identical original)
  // Overdrive (EffectKind::Overdrive): 12-pedal drive multimeter.
  int overdriveMode = 0;             // 0..12 (Overdrive::kNumModes)
  double overdriveDrive = 0.5;       // 0..1
  double overdriveTone = 0.5;        // 0..1
  double overdriveLevel = 0.5;       // 0..1
  // RetroReverb (EffectKind::RetroReverb): 6-program modelled retro reverb.
  int retroReverbMode = 0;           // 0..5 (RetroReverb::kNumModes)
  double retroReverbDecay = 0.5;     // 0..1
  double retroReverbPre = 0.2;       // 0..1
  double retroReverbDiffusion = 0.15; // 0..1
  double retroReverbCrossover = 0.5; // 0..1
  double retroReverbTreble = 0.5;    // 0..1
  double retroReverbMid = 0.5;       // 0..1
  double retroReverbBass = 0.5;      // 0..1
  double retroReverbModRate = 0.25;  // 0..1
  double retroReverbModDepth = 0.4;  // 0..1
  double retroReverbDirt = 0.0;      // 0..1
  double retroReverbWidth = 0.5;   // 0..1 (M/S width)
  double retroReverbAlt = 0.0;     // 0/1 (alternate voicing; XL modes only)
  // RackReverb (EffectKind::RackReverb): 80s studio-rack reverb. The mode is
  // a preset loader; the continuous fields default to the mode-5 (Hall)
  // preset values, the character controls to bit-identity defaults.
  int rackReverbMode = 5;           // 0..20 (RackReverb::kNumModes)
  double rackReverbDecay = 0.7571;   // 0..1
  double rackReverbDamp = 0.5;            // 0..1
  double rackReverbPre = 0.3125;     // 0..1
  double rackReverbDiffuse = 0.55;        // 0..1
  double rackReverbEarly = 0.22;          // 0..1
  double rackReverbLate = 0.2;           // 0..1
  double rackReverbSize = 0.3714;     // 0..1
  double rackReverbBits = 3.0;            // 0..3 detent (24-bit hi-fi default)
  double rackReverbNoise = 0.0;           // 0..1 (0 = OFF, generates nothing, default)
  double rackReverbDark = 0.16667;     // 0..1
  double rackReverbHp = 0.15;            // 0..1 (Hall preset: 92 Hz)
  double rackReverbDrive = 0.0;           // 0..1
  double rackReverbWidth = 0.5;           // 0..1 (0.5 = native stereo)
  double rackReverbRate48 = 1.0;          // 0/1 (1 = 48 kHz hi-fi default)
  double rackReverbModRate = 0.05;        // 0.01..1.0 Hz (real-unit)
  double rackReverbModDepth = 0.0;        // 0..1
  double rackReverbVint = 0.0;            // 0/1: the Vint latch (0 = hi-fi default)
  // StudioCompressor (EffectKind::StudioCompressor): 8-character studio comp.
  int studioCompressorMode = 0;          // 0..7 (StudioCompressor::kNumModes)
  double studioCompressorThreshold = 0.5; // 0..1
  double studioCompressorRatio = 1.0;     // 0..1 (RIGHT end = original opto behaviour; ChainBlock fresh law)
  double studioCompressorAttack = 1.0;    // 0..1
  double studioCompressorRelease = 1.0;   // 0..1
  double studioCompressorMakeup = 0.5;    // 0..1
  double studioCompressorMix = 1.0;       // 0..1 (LEGACY NO-OP: persisted only; the block-level Mix is authoritative)
  double studioCompressorKnee = 0.0;      // 0..1 (soft knee 0..20 dB; 0 = hard)
  double studioCompressorDrive = 0.0;     // 0..1 (FET/Studio VCA)
  double studioCompressorSag = 0.0;       // 0..1 (0..3 dB gain-reduction droop; 0 = off)
  double studioCompressorZeroLatency = 1.0; // 1.0 = latency pad OFF (default), 0.0 = ON
  double studioCompressorScHp = 0.0;        // 0..1 (0 = Off; detector HPF 20..500 Hz)
  double studioCompressorEqLowFreq = 0.465; // 0..1 (30..400 Hz log)
  double studioCompressorEqLowGain = 0.5;   // 0..1 (-12..+12 dB)
  double studioCompressorEqMidFreq = 0.5;   // 0..1 (200..5000 Hz log)
  double studioCompressorEqMidGain = 0.5;   // 0..1 (-12..+12 dB)
  double studioCompressorEqMidQ = 0.143;    // 0..1 (0.5..4.0 linear)
  double studioCompressorEqHighFreq = 0.667;// 0..1 (2000..16000 Hz log)
  double studioCompressorEqHighGain = 0.5;  // 0..1 (-12..+12 dB)
  double studioCompressorHighQuality = 0.0; // LEGACY NO-OP (superseded by studioCompressorLatencyMode)
  double studioCompressorLatencyMode = 1.0; // 0 = None, 1 = Stan (default), 2 = HQ
  // StudioReverb (EffectKind::StudioReverb): the modelled studio reverb.
  int studioReverbMode = 0;            // 0..24 (StudioReverb::kNumModes)
  double studioReverbDecay = 0.5;     // 0..1 (tail length / depth)
  double studioReverbPre = 0.2;       // 0..1 (pre-delay)
  double studioReverbSize = 0.5;      // 0..1 (room size)
  double studioReverbDiffusion = 0.5; // 0..1 (diffusion density)
  double studioReverbLoCut = 0.0;     // 0..1 (low-frequency cut)
  double studioReverbHiCut = 1.0;     // 0..1 (high-frequency cut)
  double studioReverbTone = 0.5;      // 0..1 (overall tone / air)
  double studioReverbWidth = 0.5;     // 0..1 (M/S width)
  double studioReverbModRate = srverbVoice0ModRate01();   // 0..1 (modulation period)
  double studioReverbModDepth = srverbVoice0ModDepth01(); // 0..1 (modulation depth)
  double studioReverbDuck = 0.0;      // 0..1 (side-chain duck depth)
  double studioReverbSpace = 1.0;    // 0/1/2 (0 = Tight, 1 = Normal, 2 = Lush)
  double tremoloRateHz = 5.0;  // 0.1..10 Hz (LFO rate)
  double tremoloDepth = 0.5;   // 0..1 (modulation depth)
  double tremoloTone = 0.0;    // REAL dB: -18 (dark) .. 0 (flat) .. +18 (bright), like the Chorus tone
  double tremoloSpread = 0.0;  // 0 = L/R in phase (mono pulse), 1 = 180 deg offset (auto-pan)
  int tremoloWave = 0;         // LFO shape: 0=sine, 1=triangle, 2=saw, 3=square
  // Amp Tremolo (kind "ampTremolo"): real units, mirror AmpTremolo.h.
  int ampTremoloStyle = 0;     // 0=Optical (Blackface), 1=Bias (Tweed), 2=Harmonic (Brownface)
  double ampTremoloRateHz = 4.0;  // 0.5..12 Hz (LFO rate)
  double ampTremoloDepth = 0.5;   // 0..1 (0 = exact pass-through)
  double ampTremoloGainDb = 0.0;  // REAL dB: -24..+24 output makeup (In/Out window)
  double waveLevel = 0.25;     // Wave (test-tone generator): 0..1 output level (-12 dBFS default)
  int waveShape = 0;           // 0=sine, 1=triangle, 2=saw up, 3=saw down, 4=square
  int waveMode = 1;            // 0=constant, 1=burst (the new default)
  double waveBurstRate = 2.0;  // 0.5..10 Hz (how often a burst fires)
  double waveBurstMs = 200.0;  // 50..1000 ms (how long each burst lasts)
  double volume = 0.5;         // Volume block: 0..1 over -24..+24 dB (0.5 = 0 dB)
  // Compressor parameters (real units, mirroring ChainBlock / Compressor.h).
  double compRatio = 4.0;
  double compAttackMs = 10.0;
  double compReleaseMs = 150.0;
  double compToneDb = 0.0;
  double compScHpHz = 100.0;
  double compThresholdDb = -18.0;
  int compMode = 0;
  int compType = 0;             // per-mode TYPE; 0 = the mode's own engine
  bool compMbc = false;        // PUNCH: 50/50 parallel-blend (default off)
  double compClip = 1.0;       // CLIP [0..2]: 1 (noon) = the mode's normal breakup
  double compKnee = 6.0;       // KNEE [1..11] dB: VCA soft-knee width; 6 = classic
  // Reverb (see Reverb.h): 8-knob digital comb-bank reverb.
  double reverbDecayMs = 1200.0;  // 50..3000 ms (tail length)
  double reverbDry = 0.5;         // 0..1 stored; reverb DRY-path level (the "Dry" knob), 0.5 = 0 dB
  double reverbPreMs = 0.0;      // 0..60 ms (pre-delay)
  double reverbTone = 0.4;       // 0..1 (0 bright, 1 dark)
  double reverbSize = 0.6;       // 0..1 (scales all delay times)
  double reverbWidth = 1.0;       // 0..1 (stereo width, 0 mono, 1 wide)
  // Reverb mode (0 Digital..5 Hall) + 12 per-mode signatures (2/mode, 0..1).
  int reverbMode = 0;
  double reverbDensity = 0.0;
  double reverbMod = 0.0;
  double reverbSharedMod = 0.0;  // R2: the shared Mod knob depth (0 = off)
  int reverbWave = 0;           // R2: the Mod LFO shape (0 = Sine anchor)
  double reverbSprings = 0.4;  // Springs 3
  double reverbSag = 0.4;
  double reverbBright = 0.5;
  double reverbBloom = 0.5;
  double reverbEarly = 0.5;
  double reverbAir = 0.3;
  double reverbVolley = 0.4;
  double reverbBass = 0.6;
  double reverbBuild = 0.6;
  double reverbSpace = 0.7;
  double reverbLoCut = 0.0;
  // Spring Reverb block (EffectKind::SpringReverb): 10 controls, all stored 0..1
  // (fraction01); the engine derives real units internally.
  double springSize = 0.5;
  double springResonance = 0.65;
  double springDamping = 0.4;
  double springCoupling = 0.2;
  double springSpread = 0.2;
  double springPitch = 0.5;
  double springCoils = 0.167;
  double springStages = 0.12;
  double springModRate = 0.0;
  double springModDepth = 0.4;
  double springWidth = 0.5;
  int springReverbMode = 0;      // SpringReverb::Mode enum (kNumModes): 0 Standard,
                                 // 1 Tape, 2 Classic, 3 Lush (save contract: 0/1 stable)

  // Ocean Reverb block (EffectKind::OceanReverb): 10 controls, all stored 0..1
  // (fraction01); the engine derives real units internally.
  double oceanSize = 0.5;
  double oceanFeedback = 0.58;
  double oceanDamping = 0.3;
  double oceanLoCut = 0.1;
  double oceanPreDiffuse = 0.65;
  double oceanTankDiffuse = 0.53;
  double oceanModRate = 0.48;
  double oceanModDepth = 0.08;
  double oceanSpread = 0.5;   // M/S width (0 = mono, 0.5 = unity, 1 = extended)
  double oceanBloom = 0.5;    // decorrelation: even/odd line parity panning
  int oceanReverbMode = 0;    // OceanReverb::Mode enum (kNumModes): 0 Hall,
                              // 1 Tape, 2 Gated, 3 Shimmer (save contract:
                              // the numbers are never renumbered)

  // FET Compressor block (EffectKind::FetCompressor): 9 controls, all stored
  // 0..1 (fraction01); the engine derives real units internally.
  // Defaults = the canonical 4:1 pair (mirrors ChainBlock.h / ProcessorChain
  // BlockRow / the engine's Params -- lessons.md: the ratio/threshold
  // defaults must re-base together in ALL state sites; 0.25 and 5/9 were the
  // stale 8:1-era pair).
  double fetRatio = 0.2;
  double fetThreshold = 4.0 / 9.0;
  double fetAttack = 4.0 / 6.0;
  double fetRelease = 3.0 / 6.0;
  double fetSag = 0.0;
  double fetScHp = 0.393;
  double fetScLp = 1.0;
  double fetBody = 0.5;
  double fetMid = 0.5;
  double fetPresence = 0.5;
  double fetSat = 0.5;
  double fetDetect = 0.0;  // 0..1, 5 detents: the DETECT knob (Linked/Dual/
                           // Reversed/Mid/Side; snaps to k/4 via scales::fetDetect)
  int fetMode = 0;      // 0..7 circuit mode (FetCompressor::circuitModeName order:
                        // 0 Classic .. 7 Smooth; the save contract never renumbers)
  int fetPreset = 0;    // 0..5 factory preset (FetCompressor::presetName; the
                        // UI pushes the Preset11 values separately)

  // wrap it like every other effect block.         // 0..5 (spring character presets; index 4 is the default)    // 0..10 (preamp drive gain)  // 0..10 (higher = stiffer / brighter)    // 0..10 (feedback: tail length) // 0..40 ms (wet pre-delay)   // 0..10 (the "boing": soft-clip on attacks)    // 0..10 (0 = mono; one preset forces mono) // 0..10 (upper-mid lift, 0 = flat)  // 0..10 (compressor on the reverb tail)    // 40..4000 Hz (preamp high-pass) // 2000..18000 Hz (preamp low-pass)        // 0 = Tube, 1 = Germ, 2 = Clean, 3 = FET, 4 = HiFi // -12..+12 dB   // true = "Pre" mix (distortion only)

  // Per-mode TYPE (sub-model within a mode; the choice is remembered per
  // mode -- the 12-sig precedent). 0 = the mode's modeled/first type.
  // (Reverb::Params::type[]; plugin/docs/reverb-modes.md.)
  int reverbType0 = 0, reverbType1 = 0, reverbType2 = 0;
  int reverbType3 = 0, reverbType4 = 0, reverbType5 = 0;

  // Convolution block (EffectKind::Convolution): the five user controls plus
  // the loaded IR's name (display only; the IR data does not persist).
  double convGain = 0.5;
  double convDry = 0.5;        // dry-path level (the "Dry" knob), 0.5 = 0 dB
  double convWidth = 0.5;
  double convWidthMono = 0.0;   // stored width for mono IRs (off by default)
  double convWidthStereo = 0.5; // stored width for stereo IRs (native by default)
  int convIrChannels = 0;      // 0 = none, 1 = mono, 2 = stereo
  double convStartS = 0.0;
  double convEndS = 0.0;
  double convPitch = 0.5;
  // B-surface additions, all round-tripped.
  double convPreMs = 0.0;   // wet pre-delay, ms (0..100) -- the Pre knob
  double convFadeIn = 0.0;  // 0..1 fraction of the edited IR ramped in -- F In
  double convFadeOut = 0.0; // 0..1 ramped out -- F Out
  double convInCurve = 0.5; // 0 = linear, 1 = strongest -- InCrv
  double convOutCurve = 0.5;// -- OutCrv
  double convMod = 0.0;     // 0..1 wet-tail modulation -- Mod (0 = off)
  juce::String convIrName;

  // E-2: identity a block may carry without a live engine (file missing
  // here) — path feeds Load-IR recovery; seconds feed the time readout.
  juce::String convIrPath;
  bool convIrLoaded = false;
  double convSeconds = 0.0;
  double convRawSeconds = 0.0;  // the RAW IR length (Start/End face cap)

  // Cabinet block (EffectKind::Cabinet): two IR slots blended together.
  // Mirrors ChainBlock::cab* — the blend + per-IR gain (0.5 = 0 dB) + the two
  // phase-invert toggles, plus each slot's IR identity (name/path/loaded/seconds).
  double cabBlend = 0.5;       // m03705: 0 = slot A only, 1 = slot B only (default 50/50)
  bool cabAutoAlign = true;    // auto phase-align both slots on IR load
  // m04061 / m04652 per-IR controls: Level (±24 dB, 0.5 = 0 dB) / Pan (0..1,
  // 0.5 = centre) / Smooth (0..1, 1 = no smoothing) / Punch (0..1) /
  // PhaseTime (0..3 ms delay, the reference's "Phase Time", user-approved
  // latency exception m04652). Defaults are the NO-EFFECT positions (Level
  // 0.5 = 0 dB, Pan 0.5 = centre, Smooth 1.0 = no smoothing, Punch 0.0 = off,
  // PhaseTime 0.0 = no delay = true bypass = zero added latency).
  double cabLevelA = 0.5, cabLevelB = 0.5;
  double cabPanA = 0.5, cabPanB = 0.5;
  double cabSmoothA = 1.0, cabSmoothB = 1.0;
  double cabLpA = 1.0, cabLpB = 1.0;
  double cabHpA = 0.0, cabHpB = 0.0;
  double cabLowA = 0.5, cabLowB = 0.5;
  double cabMidA = 0.5, cabMidB = 0.5;
  double cabHighA = 0.5, cabHighB = 0.5;
  double cabPunchA = 0.0, cabPunchB = 0.0;
  double cabPhaseTimeA = 0.0, cabPhaseTimeB = 0.0;  // 0..3 ms
  juce::String cabIrNameA;
  juce::String cabIrNameB;
  juce::String cabIrPathA;
  juce::String cabIrPathB;
  bool cabIrLoadedA = false;
  bool cabIrLoadedB = false;
  double cabSecondsA = 0.0;
  double cabSecondsB = 0.0;

  // NAM Amp block (ChainBlockType::NAM_AMP): the amp control chain around a
  // NAM model. The 6-band BlockEq is unused here; these replace it.
  int ampFilterMode = 0;            // 0=Neutral,1=Warm,2=Bright
  int ampToneStackStyle = 0;        // 0..35 (AmpHeadToneStack::kNumStyles)
  bool ampToneStackPre = false;     // true = pre-amp, false = post-amp
  bool ampToneStackEnabled = true;
  bool ampToneStackStatic = false;  // Fitted/Static voicing mode (circuit styles only)
  double ampToneStackBass = 5.0;    // 0..10 (5 = flat)
  double ampToneStackMid = 5.0;
  double ampToneStackTreb = 5.0;
  double ampGraphicEqB0 = 0.0;      // -10..+10 dB @ 100 Hz
  double ampGraphicEqB1 = 0.0;      // 300 Hz
  double ampGraphicEqB2 = 0.0;      // 1 kHz
  double ampGraphicEqB3 = 0.0;      // 3 kHz
  double ampGraphicEqB4 = 0.0;      // 10 kHz
  double ampGraphicEqOn = 1.0;      // 0/1: graphic-EQ on/off (1 = on)
  double ampGraphicEqLoCut = 0.0;   // 0..1 -> 20..300 Hz log (0 = off / 20 Hz)
  double ampGraphicEqHiCut = 1.0;   // 0..1 -> 2k..20k Hz log (1 = off / 20 kHz)
  double ampPresence = 5.0;         // 0..10 (NFB presence, always post; 5 = noon)
  double ampDensity = 5.0;          // 0..10 (low-end resonance, always post; 5 = noon)
  double ampEnhancerDryWet = 0.0;   // 0..1 (0 = off)
  double ampEnhancerThickness = 0.5;
  double ampEnhancerBody = 0.5;
  double ampEnhancerBrilliance = 0.5;
  bool isNamAmp = false;          // true = ChainBlockType::NAM_AMP (amp control chain)

  bool isTone() const { return !isInsert && !isEffect; }
};

struct PresetInfo {
  juce::String id;
  juce::String name;
  bool factory = false;
};

struct ActivePreset {
  juce::String id;
  juce::String name;
};

// The rig's routing. A branched rig runs the blocks of `chainHead` once and
// feeds both chains from them; a merged rig joins the chains and runs the
// blocks of `chainTail` on the result. `mono`: the chains are summed to one
// signal at the merge (an amp in the tail, or a mono rig) instead of being
// placed on a stereo bus by the pans.
struct ChainBranch {};
struct ChainMerge {
  bool mono = false;
};

struct ChainState {
  int revision = 0;
  bool canUndo = false;
  bool canRedo = false;
  bool canPasteBlock = false;
  bool atDefault = false;
  // The tone block playing an auditioned tone, while one is up: in a lane
  // like any other, but not part of the chain until it is kept.
  std::string auditionBlockId;
  std::optional<ActivePreset> preset;
  bool stereoEnabled = false;
  ChainSide activeSide = ChainSide::left;
  bool stereoInput = false;
  bool stereoOutput = true;
  bool standalone = false;
  InputMode inputMode = InputMode::stereo;
  // Dual mono actually running (mode selected on a mono chain with a stereo
  // source and a stereo rig). The faceplate shows Balance and the stereo
  // output meter, and dims Spread, while this is set.
  bool dualMonoActive = false;
  // Spread's placement on a mono chain: before the chain (each side of the
  // double runs the chain on its own voice) or after it.
  bool spreadPre = false;
  // An enabled IR block is running in true stereo, so the output is stereo
  // even on a mono chain. The output meter splits while this is set.
  bool stereoIrActive = false;
  double namSlimSizeDefault = 0;
  bool multiCore = true;
  double sampleRate = 48000;
  std::vector<ChainItem> chain;
  std::optional<std::vector<ChainItem>> chainRight;
  // The shared lanes; each is empty unless its routing is set.
  std::vector<ChainItem> chainHead, chainTail;
  std::optional<ChainBranch> branch;
  std::optional<ChainMerge> merge;

  // The `{ revision, unchanged: true }` short reply.
  static bool isUnchanged(const juce::var& response);
  static ChainState parse(const juce::var& v);

  const ChainItem* findBlock(const std::string& blockId) const;
  // The auditioning block, if any.
  const ChainItem* auditionBlock() const { return auditionBlockId.empty() ? nullptr : findBlock(auditionBlockId); }
  // The lane holding a block or an empty slot.
  std::optional<ChainSide> sideOf(const std::string& blockId) const;
  // Whether a lane is part of the rig: left always, right in stereo mode, a
  // shared lane while its routing is set.
  bool live(ChainSide side) const;
  // More than one lane is live, so a position needs its lane named.
  bool severalLanes() const;
  // The lane's items (empty for a lane that is not live).
  const std::vector<ChainItem>& lane(ChainSide side) const;
  // Every tone block across the lanes, in signal order.
  std::vector<const ChainItem*> toneBlocks() const;
  // The tone blocks one chain's signal runs through: the head, that chain,
  // the tail. MIDI block-power mappings count positions along it.
  std::vector<const ChainItem*> pathBlocks(ChainSide chain) const;
};

// What the rig puts on the output bus: the one derivation every view uses
// (the processor's BusImage, Processor.h). `spreadEnabled` is the Spread
// power parameter, read live by the view so the plate follows the button
// without waiting for a chain-state pull. A chain merge keeps `twoChains`;
// views that care read `ChainState::merge`.
enum class OutputImage {
  mono,       // one signal on both channels
  spread,     // a mono chain doubled by Spread, on a rig that can play it
  spreadPre,  // the same with Spread before the chain: one voice per side
  twoVoices,  // a mono chain run once per channel (dual mono)
  twoChains,  // stereo chains
};
inline OutputImage outputImage(const ChainState& chain, bool spreadEnabled) {
  if (chain.stereoEnabled) return OutputImage::twoChains;
  if (chain.dualMonoActive) return OutputImage::twoVoices;
  if (!spreadEnabled || !chain.stereoOutput) return OutputImage::mono;
  return chain.spreadPre ? OutputImage::spreadPre : OutputImage::spread;
}

// Payload of `getMeterLevels` (dB, -60 floor).
struct MeterLevels {
  float input[2] = {-60, -60};
  float output[2] = {-60, -60};
  struct Block {
    std::string id;
    float in = -60, out = -60;
    float outLR[2] = {-60, -60};  // `out` per channel
    // Gain-reduction amount in dB (0 = idle, up to 60), Studio Compressor
    // + FET Compressor blocks; < 0 = the payload carried none.
    float gr = -1.0f;
  };
  std::vector<Block> blocks;
  float cpu = 0;
  float correlation = 1;

  static MeterLevels parse(const juce::var& v);
};

struct TunerReading {
  double frequency = 0;
  double confidence = 0;
  double level = -60;

  static TunerReading parse(const juce::var& v);
};

// pollAutoBalance / pollAutoOffset.
struct AutoMeasureResult {
  enum class State { idle, listening, done, timeout };
  State state = State::idle;
  std::optional<double> matchedDb;
  std::optional<double> matchedMs;
  bool polarityFlipped = false;
  double progress = 0;

  static AutoMeasureResult parse(const juce::var& v);
};

std::vector<PresetInfo> parsePresetList(const juce::var& v);

}  // namespace t3k::ui
