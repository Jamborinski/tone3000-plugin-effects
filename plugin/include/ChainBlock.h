#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "BlockEq.h"
#include "BlockSpectrum.h"
#include "ChainOversampler.h"
#include "IrTail.h"
#include "NamEngine.h"
#include "Delay.h"
#include "StudioDelay.h"
#include "Overdrive.h"
#include "RetroReverb.h"
#include "effects/studiocompressor/StudioCompressor.h"
#include "effects/studioreverb/StudioReverb.h"
#include "PresetCalibration.hpp"
#include "BbdDelay.h"
#include "effects/tapeecho/TapeEcho.h"
#include "effects/chorus/StudioChorus.h"
#include "effects/unimod/UniMod.h"
#include "effects/vibrato/Vibrato.h"
#include "effects/phaser/Phaser.h"
#include "effects/autowah/AutoWah.h"
#include "effects/imperator/Imperator.h"
#include "effects/timotheos/Timotheos.h"
#include "effects/echoboost/EchoBoost.h"
#include "effects/junechorus/JuneChorus.h"
#include "effects/bbdchorus/BbdChorus.h"
#include "effects/c1chorus/C1Chorus.h"
#include "effects/stress8/Stress8DSP.h"
#include "effects/ampspring/AmpSpringDSP.h"
#include "effects/eptape/EpTapeDSP.h"
#include "effects/rackdelay/RackDelay.h"
#include "effects/rackreverb/RackReverb.h"
#include "Chorus.h"
#include "SpringReverb.h"
#include "OceanReverb.h"
#include "Tremolo.h"
#include "effects/amptremolo/AmpTremolo.h"
#include "Compressor.h"
#include "FetCompressor.h"
#include "Reverb.h"
#include "ConvolutionReverb.h"
#include "IRCabinet.h"
#include "Wave.h"
#include "Volume.h"
#include "effects/amphead/AmpHeadInputFilter.h"
#include "effects/amphead/AmpHeadToneStack.h"
#include "effects/amphead/AmpHeadGraphicEq.h"
#include "effects/amphead/AmpHeadEnhancer.h"
#include "effects/amphead/AmpHeadPowerTone.h"

// Chain block types
enum class ChainBlockType { NAM, NAM_AMP, IR, INSERT, EFFECT };

// Which built-in effect a ChainBlockType::EFFECT block runs (see Delay.h /
// Chorus.h): one self-contained DSP module, no model to load or stream.
enum class EffectKind { Delay, Chorus, Tremolo, Compressor, FetCompressor, Reverb, Convolution, Cabinet, Wave, Volume, StudioDelay, Overdrive, RetroReverb, SpringReverb, OceanReverb, BbdDelay, StudioReverb, StudioCompressor, TapeEcho, JuneChorus, BbdChorus, RackDelay, RackReverb, StudioChorus, UniMod, Imperator, Timotheos, EchoBoost, AmpTremolo, Vibrato, Phaser, AutoWah, C1Chorus, Stress8, AmpSpring, EpTape };
inline juce::String effectKindToString(EffectKind kind) {
  if (kind == EffectKind::Chorus) return "chorus";
  if (kind == EffectKind::Tremolo) return "tremolo";
  if (kind == EffectKind::Compressor) return "compressor";
  if (kind == EffectKind::FetCompressor) return "fetCompressor";
  if (kind == EffectKind::Reverb) return "reverb";
  if (kind == EffectKind::Convolution) return "convolution";
  if (kind == EffectKind::Cabinet) return "cabinet";
  if (kind == EffectKind::Wave) return "wave";
  if (kind == EffectKind::Volume) return "volume";
  if (kind == EffectKind::StudioDelay) return "studioDelay";
  if (kind == EffectKind::Overdrive) return "overdrive";
  if (kind == EffectKind::RetroReverb) return "retroreverb";
  if (kind == EffectKind::SpringReverb) return "springReverb";
  if (kind == EffectKind::OceanReverb) return "oceanReverb";
  if (kind == EffectKind::BbdDelay) return "bbdDelay";
  if (kind == EffectKind::StudioReverb) return "studioreverb";
  if (kind == EffectKind::StudioCompressor) return "studioCompressor";
  if (kind == EffectKind::TapeEcho) return "tapeEcho";
  if (kind == EffectKind::JuneChorus) return "juneChorus";
  if (kind == EffectKind::BbdChorus) return "bbdChorus";
  if (kind == EffectKind::RackDelay) return "rackDelay";
  if (kind == EffectKind::RackReverb) return "rackreverb";
  if (kind == EffectKind::StudioChorus) return "studioChorus";
  if (kind == EffectKind::UniMod) return "uniMod";
  if (kind == EffectKind::Imperator) return "imperator";
  if (kind == EffectKind::Timotheos) return "timotheos";
  if (kind == EffectKind::EchoBoost) return "echoBoost";
  if (kind == EffectKind::AmpTremolo) return "ampTremolo";
  if (kind == EffectKind::Vibrato) return "vibrato";
  if (kind == EffectKind::Phaser) return "phaser";
  if (kind == EffectKind::AutoWah) return "autowah";
  if (kind == EffectKind::C1Chorus) return "c1Chorus";
  if (kind == EffectKind::Stress8) return "stress8";
  if (kind == EffectKind::AmpSpring) return "ampspring";
  if (kind == EffectKind::EpTape) return "eptape";
  return "delay";
}
inline EffectKind effectKindFromString(const juce::String& s) {
  if (s == "chorus") return EffectKind::Chorus;
  if (s == "tremolo") return EffectKind::Tremolo;
  if (s == "compressor") return EffectKind::Compressor;
  if (s == "fetCompressor") return EffectKind::FetCompressor;
  if (s == "reverb") return EffectKind::Reverb;
  if (s == "convolution") return EffectKind::Convolution;
  if (s == "cabinet") return EffectKind::Cabinet;
  if (s == "wave") return EffectKind::Wave;
  if (s == "volume") return EffectKind::Volume;
  if (s == "studioDelay") return EffectKind::StudioDelay;
  if (s == "overdrive") return EffectKind::Overdrive;
  if (s == "retroreverb") return EffectKind::RetroReverb;
  if (s == "springReverb") return EffectKind::SpringReverb;
  if (s == "oceanReverb") return EffectKind::OceanReverb;
  if (s == "bbdDelay") return EffectKind::BbdDelay;
  if (s == "studioreverb") return EffectKind::StudioReverb;
  if (s == "studioCompressor") return EffectKind::StudioCompressor;
  if (s == "tapeEcho") return EffectKind::TapeEcho;
  if (s == "juneChorus") return EffectKind::JuneChorus;
  if (s == "bbdChorus") return EffectKind::BbdChorus;
  if (s == "rackDelay") return EffectKind::RackDelay;
  if (s == "rackreverb") return EffectKind::RackReverb;
  if (s == "studioChorus") return EffectKind::StudioChorus;
  if (s == "uniMod") return EffectKind::UniMod;
  if (s == "imperator") return EffectKind::Imperator;
  if (s == "timotheos") return EffectKind::Timotheos;
  if (s == "echoBoost") return EffectKind::EchoBoost;
  if (s == "ampTremolo") return EffectKind::AmpTremolo;
  if (s == "vibrato") return EffectKind::Vibrato;
  if (s == "phaser") return EffectKind::Phaser;
  if (s == "autowah") return EffectKind::AutoWah;
  if (s == "c1Chorus") return EffectKind::C1Chorus;
  if (s == "stress8") return EffectKind::Stress8;
  if (s == "ampspring") return EffectKind::AmpSpring;
  if (s == "eptape") return EffectKind::EpTape;
  return EffectKind::Delay;
}

inline juce::String chainBlockTypeToString(ChainBlockType type) {
  switch (type) {
    case ChainBlockType::NAM: return "nam";
    case ChainBlockType::NAM_AMP: return "namamp";
    case ChainBlockType::INSERT: return "insert";
    case ChainBlockType::EFFECT: return "effect";
    case ChainBlockType::IR: break;
  }
  return "ir";
}

inline ChainBlockType chainBlockTypeFromString(const juce::String& s) {
  if (s == "nam") return ChainBlockType::NAM;
  if (s == "namamp") return ChainBlockType::NAM_AMP;
  if (s == "insert") return ChainBlockType::INSERT;
  if (s == "effect") return ChainBlockType::EFFECT;
  return ChainBlockType::IR;
}

// NAM Amp drives the exact same namEngine (identical load + process +
// normalization path) as a plain NAM block — it just wraps that engine in the
// amp control chain (input filter, tone stack, graphic EQ, enhancer). Every
// site that reasons about the engine itself therefore treats the two as one.
inline bool isNamLikeBlock(ChainBlockType type) {
  return type == ChainBlockType::NAM || type == ChainBlockType::NAM_AMP;
}

// The lanes of the chain, in signal order: Head, then Left and Right side by
// side, then Tail. Left and Right are the two chains of stereo mode (Left
// alone is the chain in mono mode). Head and Tail are the shared lanes of a
// stereo rig: Head holds the blocks ahead of a branch, which run once and
// feed both chains; Tail holds the blocks after a merge, which both chains
// run through once they have joined. A shared lane holds blocks only while
// its routing is set.
enum class ChainSide { Head, Left, Right, Tail };

constexpr int kNumLanes = 4;
inline constexpr ChainSide kChainSides[kNumLanes] = {ChainSide::Head, ChainSide::Left,
                                                     ChainSide::Right, ChainSide::Tail};
inline int laneIndex(ChainSide side) { return static_cast<int>(side); }
// The other of the two parallel chains (Left / Right only).
inline ChainSide otherSide(ChainSide side) {
  return side == ChainSide::Right ? ChainSide::Left : ChainSide::Right;
}
inline const char* chainSideName(ChainSide side) {
  switch (side) {
    case ChainSide::Head: return "head";
    case ChainSide::Tail: return "tail";
    case ChainSide::Right: return "right";
    case ChainSide::Left: break;
  }
  return "left";
}
// The lane a name from the UI or a snapshot refers to, if it is one.
inline std::optional<ChainSide> chainSideFromName(const juce::String& name) {
  for (const ChainSide side : kChainSides)
    if (name == chainSideName(side))
      return side;
  return std::nullopt;
}
// The child of a ChainSnapshot that stores the lane's blocks.
inline const char* chainSideTreeName(ChainSide side) {
  switch (side) {
    case ChainSide::Head: return "HeadChainBlocks";
    case ChainSide::Tail: return "TailChainBlocks";
    case ChainSide::Right: return "RightChainBlocks";
    case ChainSide::Left: break;
  }
  return "ChainBlocks";
}

// Two ramps cover every discontinuous transition, so none splices the
// waveform (audible click):
//
//  - Wet fade: a block glides its wet mix through bypass (power toggle,
//    block add/removal; see ChainBlock::wetFadeGain), and structural chain
//    edits mute-splice the chain output (reorder, cross-lane move, undo).
//  - Switch ramp: a handover between engines that are both ready, the
//    outgoing one playing and its replacement already built (a preset
//    switch; a model or tone switch inside a block, see
//    ChainBlock::swapWetMuteGain). Nothing is waited on under it, so its
//    two ramps are the whole audible gap: short enough to read as a cut
//    while playing, long enough not to click.
constexpr double kWetFadeSeconds = 0.025;
constexpr double kSwitchFadeSeconds = 0.006;

// Minimum tiles in a row of the chain view, and the free slot a row always
// ends in: the baseline of empty slots TONE3000Processor::normalizeLaneInserts
// keeps in the last lane of each row (see alignLaneLengths for which lanes
// carry it under each routing).
constexpr int kMinLaneSlots = 5;

// IR convolver block size cap. juce::dsp::Convolution's zero-latency engines
// size their FFT partition from ProcessSpec::maximumBlockSize and run a full
// forward + inverse FFT of that size on *every* process() call, however few
// samples it carries. Preparing from the host's promised maximum ties IR CPU
// to a number unrelated to the real callback size: Ardour advertises 8192 to
// every LV2 plugin whatever buffer it actually runs, and one cab IR at
// 64-sample callbacks then costs ~90% of a core instead of ~2%. So the
// convolver's prepared block size is the host's base block *capped* at this
// (irConvolverBlockSizeFor), and the RT path never feeds it more per call
// (processConvolverInChunks). Hosts at or below the cap get a partition of
// their own block size; hosts above it (or over-promising ones) get a 256
// partition and chunked input instead of an oversized FFT per callback.
constexpr int kIrConvolverMaxBlockSize = 256;

// The block size convolvers are prepared with for a chain whose base-rate
// block is `chainBaseBlockSize` frames (TONE3000Processor::chainBaseBlockSize).
inline int irConvolverBlockSizeFor(int chainBaseBlockSize) noexcept {
  return std::min(std::max(chainBaseBlockSize, 1), kIrConvolverMaxBlockSize);
}

// Feed `block` to a convolver prepared via irConvolverBlockSizeFor in pieces
// of at most kIrConvolverMaxBlockSize frames. When the base block is at or
// below the cap this is a single call (the island hands at most the base
// block per callback); above it, the convolver was prepared at the cap and
// the loop keeps every call within what it was prepared for.
inline void processConvolverInChunks(juce::dsp::Convolution& convolver,
                                     const juce::dsp::AudioBlock<float>& block,
                                     IrTail* tail = nullptr,
                                     bool offline = false) {
  const size_t numSamples = block.getNumSamples();
  const bool tailHere = offline || numSamples > IrTail::kMaxThreadedBlock;
  constexpr size_t chunkSize = static_cast<size_t>(kIrConvolverMaxBlockSize);
  for (size_t start = 0; start < numSamples; start += chunkSize) {
    auto chunk = block.getSubBlock(start, std::min(chunkSize, numSamples - start));
    if (tail != nullptr)
      tail->push(chunk, !tailHere);
    convolver.process(juce::dsp::ProcessContextReplacing<float>(chunk));
    if (tail != nullptr)
      tail->addTo(chunk);
  }
}

// StudioReverb voice-0 factory mod defaults in the ported 0..1 knob space —
// factory preset row 0's plain mod_rate/modDepth through the range math the
// knob mapping uses. Single source for ChainBlock's studioReverbModRate/
// ModDepth member initializers below AND for the mirrors that must agree with
// them (ProcessorChain's BlockRow; ChainState's ChainItem + parse fallbacks
// reach them through ChainState.cpp's forwarders, since ChainState.h must not
// include this header). The DSP side deliberately does not persist mod (it
// re-seeds from the voice via studioReverbSeedVoiceMod), so a mirror carrying
// its own literal drifts.
inline double srverbVoice0ModRate01() {
  return srverb::rangeTo01(
      srverb::paramDesc(srverb::paramIndexForId("mod_rate")),
      getFactoryPresets().front().modRate);
}
inline double srverbVoice0ModDepth01() {
  return srverb::rangeTo01(
      srverb::paramDesc(srverb::paramIndexForId("mod_depth")),
      getFactoryPresets().front().modDepth);
}

// Chain block data structure
struct ChainBlock {
  std::string id;  // Chain block UUID
  ChainBlockType type;

  // Tone metadata (full tone JSON stored for complete state persistence)
  int toneId;
  juce::String toneJson;  // Complete tone JSON from TONE3000 API
  int activeModelId;      // Currently active model ID (single source of truth)

  // Parsed-once copy of toneJson (full API payload; model switching needs
  // the model URLs) and the slim projection getChainState ships to the UI
  // (title/images/user/model names only). Both are ref-counted vars, so
  // serializing chain state is O(1) per block instead of a JSON re-parse.
  // Set together wherever toneJson is set; see setToneOnBlock.
  juce::var toneVar;
  juce::var toneSummary;

  // Model cache: stores downloaded model data by model ID
  std::map<int, std::vector<uint8_t>> modelCache;

  // Is this block the given tone's block? A restore keeps a live block (and
  // everything loaded on it) for a snapshot entry with the same id when this
  // holds; insert slots carry no tone.
  bool holdsTone(ChainBlockType otherType, int otherToneId) const {
    return type == otherType && (type == ChainBlockType::INSERT || toneId == otherToneId);
  }

  // True when the block's stored tone can still name this model: it is the
  // active model, or the toneVar models array lists it (local tones keep
  // their full list; catalog tones collapse to the active model on every
  // switch, see switchModel). This is the persistence boundary for
  // modelCache: saves embed bytes and restores re-seed them only for
  // referenced models (serializeChainToTree / reconcileChainFromTree).
  // Anything else in the cache is an in-memory audition convenience;
  // persisting those bytes would bloat DAW projects by hundreds of MB
  // (issue #127).
  bool referencesModel(int modelId) const {
    if (modelId == activeModelId)
      return true;
    if (const auto* models = toneVar["models"].getArray())
      for (const auto& model : *models)
        if (static_cast<int>(model["id"]) == modelId)
          return true;
    return false;
  }

  // State flags
  bool loaded;   // True when active model is loaded and ready
  bool enabled;  // True when block is enabled in processing chain

  // True when the last download/prepare of the active model failed (network
  // down, tone3000.com unreachable, bad model data). The UI swaps its loading
  // dots for a retry affordance targeting retryModelLoad. Runtime-only,
  // never persisted; cleared whenever a new load is queued.
  bool loadFailed{false};

  // True while a background download/prepare of the active model is in
  // flight. Split from `loaded` so a model switch/tone swap keeps the
  // previous engine processing (`loaded` stays true) while the replacement
  // downloads; the UI keys its loading affordances off this flag.
  // Runtime-only, never persisted.
  bool modelLoading{false};

  // One-shot: armed by loadTone (Select-flow) so the block's first
  // successful load sets the default mix from the actual model (long IR =
  // half wet, only known once the file arrives). Cleared on first apply;
  // never set by swaps/switches/restores, which keep the user's mix.
  // Runtime-only, never persisted.
  bool applyDefaultMixOnLoad{false};

  // Click-free wet-path fade (audio thread) + swap handshake.
  // `wetFadeGain` multiplies the block's wet mix and is the smoothing path
  // for every transition whose end state is bypass: the audio thread targets
  // it at 1 while the block wants to be heard (`enabled` and no swap
  // pending) and 0 otherwise, so power toggles glide through bypass, fresh
  // blocks fade in from bypass, and removals fade out before detaching.
  //
  // The handshake: another thread raises `swapFadePending` (engine swap,
  // failure drop, removal), the audio thread fades to silence and raises
  // `swapFadeDone`, and the requester then applies its change under the
  // chain lock (see requestSwapFadeAndWait: bounded wait; when no
  // callbacks are running the change applies directly, nothing is audible).
  //
  // Two fade shapes, picked by `swapMuteWet`:
  //  - false (bypass fade): wetFadeGain rides the mix and glides the
  //    post-mix Out Gain to unity in step, so the output crossfades toward
  //    the block's dry input at pass-through level. Right for transitions
  //    that END at bypass (power off, removal, failure drop, fresh-block
  //    fade-in; unity dry is what plays afterwards anyway).
  //  - true (wet mute): engine swaps end back at wet, and their dry input
  //    was never audible; at 100% mix crossfading through it blasts the
  //    un-cabbed/un-ampped signal (a raw amp head into no cab is a loud
  //    bright burst). `swapWetMuteGain` mutes just the wet term over the
  //    switch ramp while the dry share of the user's mix holds steady: the
  //    old engine dips to silence, engines swap, the new one fades in from
  //    silence. wetFadeGain stays at 1 throughout.
  // Both gains are plain multipliers in the mix loop, so the shapes compose
  // (a power toggle mid-swap still glides to bypass through wetFadeGain).
  std::atomic<bool> swapFadePending{false};
  std::atomic<bool> swapFadeDone{false};
  std::atomic<bool> swapMuteWet{false};
  juce::LinearSmoothedValue<float> wetFadeGain;
  juce::LinearSmoothedValue<float> swapWetMuteGain{1.0f};

  // Set by the audio thread when NAM processing throws (the block is disabled
  // in the same breath). The message thread drains it in getChainState and
  // writes the log line there; string building/logging is not RT-safe.
  std::atomic<bool> rtProcessingFailed{false};

  // Test seam (see the declaration in Processor.h): audio-thread fault
  // injection for the IR processing branch. Set it and the next processLane
  // through this block throws inside the IR try, proving the branch's RT-safe
  // catch (rtProcessingFailed + dry passthrough). Never set in production.
  std::atomic<bool> rtTestThrowInIr{false};

  // NAM-specific processing (runs at the chain rate; see ChainDomain.h)
  std::unique_ptr<NamEngine> namEngine;
  juce::LinearSmoothedValue<float> namNormalizationSmoother;

  // ---- NAM baked latency / polarity (Q-F1; plugin/docs/model-latency.md
  // follow-up #1) ----
  // Measured once per load by the loader-thread sweep probe
  // (NamEngine::runLatencyProbe, called from prepareBlockModelOffThread)
  // and gated per the doc (NamEngine::latencyProbePassesGate: peakRatio
  // >= 2 and lobeRatio >= 1.1). latencySamples is the GATED value the
  // audio path consumes: zero (== nothing applied, the dry path renders
  // bit-identically to an uncompensated chain) when the probe failed or
  // the gate rejected it. polarityInverted flips the wet term's sign
  // (exact negation) right after the model. The ratios ride along raw,
  // for the load log and tests. Runtime-only, never serialized: the
  // state blob is size-pinned (state_size_tests), and every load or
  // restore re-derives these — a restore rebuilds the engine from the
  // block's model cache, so the probe runs again there.
  int latencySamples{0};
  bool polarityInverted{false};
  double latencyPeakRatio{0.0};
  double latencyLobeRatio{0.0};
  bool latencyAmbiguous{false};

  // The dry delay line behind latencySamples: a ring of this block's dry
  // input history that the Mix's dry term reads from, so dry and the
  // model's baked-in delay stay aligned at any mix (below 100% Mix the
  // unaligned dry combs against the late wet — the doc's follow-up #1).
  // Layout: one row of `dryDelayRingCapacity` frames per channel,
  // row 0 at [0, capacity), row 1 at [capacity, 2*capacity).
  // Sized and (re)armed on the message/loader thread — the apply path and
  // prepareChain — never on the audio path, which only reads and writes
  // it: capacity spans the largest delay plus one chain-domain callback's
  // feed span (plus 8), so a callback's feed can never clobber history
  // its own reads need. dryDelayCurrent glides toward latencySamples at
  // dryDelayGlideStep frames per frame (<= 1) so a mid-session measurement
  // change (model swap) time-stretches the dry path across
  // ~kSwitchFadeSeconds instead of stepping it (a step is a click); the
  // glide is armed where the swap-fade handshake arms everything else,
  // so a mid-session change always rides it. dryDelayFill counts frames
  // fed since the line was primed and reads never reach past it: a fresh
  // or re-primed line starts undelayed and slides up, continuous with the
  // bypassed pass-through. dryDelayNeedsReprime is raised by
  // processLane's skip branch (a skipped block's history goes stale) and
  // by a channel-count change; the first processed callback re-primes.
  std::vector<float> dryDelayRing;
  size_t dryDelayRingCapacity{0};   // frames per channel row
  size_t dryDelayWritePos{0};       // next write slot (mod capacity)
  int dryDelayFill{0};              // frames fed since the last prime
  float dryDelayCurrent{0.0f};      // gliding read delay (chain frames)
  float dryDelayGlideStep{0.0f};    // delay change per frame toward the target
  float dryDelayGlideSamples{0.0f}; // frames a glide spans (armed with the rate)
  int dryDelayFedChannels{0};       // channel count the ring was fed with
  bool dryDelayNeedsReprime{true};

  /** Signed per-frame delay change that spans (latencySamples -
      dryDelayCurrent) over the armed glide window, clamped to <= 1 frame
      per frame so the read delay never runs ahead of the frames fed
      (dryDelayFill). Message/loader thread and the re-prime path only. */
  float armDryDelayGlideStep() const {
    const float delta = static_cast<float>(latencySamples) - dryDelayCurrent;
    if (delta == 0.0f || dryDelayGlideSamples <= 0.0f)
      return 0.0f;
    return juce::jlimit(-1.0f, 1.0f, delta / dryDelayGlideSamples);
  }

  /** (Re)arm the dry delay line for a (re)applied measurement. Called on
      the message/loader thread under chainMutex — the ring is heap and the
      audio path must never allocate. `carryHistory` keeps the warm ring
      when the block was already processing this measurement's predecessor
      (a model swap): the glide then starts from the outgoing delay and
      the preserved history instead of re-priming from zero. `laneBlockFrames`
      is the chain-domain block size the ring must span one callback of.
      A gated-out or absent measurement (latency == 0) with nothing to
      carry retires the line's duty: latencySamples reads 0 and the RT
      stage's gate stays false once the glide-down finishes. */
  void reprepareDryDelayLine(int latency, bool carryHistory, int laneBlockFrames,
                             double chainRate) {
    latencySamples = latency;
    dryDelayGlideSamples = static_cast<float>(kSwitchFadeSeconds * chainRate);
    const int carryDelay = carryHistory ? static_cast<int>(std::ceil(dryDelayCurrent)) : 0;
    const size_t needed = static_cast<size_t>(juce::jmax(latency, carryDelay)) +
                          static_cast<size_t>(juce::jmax(1, laneBlockFrames)) + 8;
    if (dryDelayRingCapacity < needed) {
      std::vector<float> next(needed * 2, 0.0f);
      if (carryHistory && !dryDelayRing.empty()) {
        // Preserve the most recent history (the glide's starting point and
        // the reads around it) into the new ring's tail; the next write
        // slot becomes 0.
        const size_t h = juce::jmin(dryDelayRingCapacity, needed);
        const size_t wOld = dryDelayWritePos;
        for (size_t j = 0; j < h; ++j) {
          const size_t src =
              (wOld + dryDelayRingCapacity - h + j) % dryDelayRingCapacity;
          const size_t dst = needed - h + j; // position within a row
          next[dst] = dryDelayRing[src];
          next[needed + dst] = dryDelayRing[dryDelayRingCapacity + src];
        }
        dryDelayFill = juce::jmin(dryDelayFill, static_cast<int>(h));
      } else {
        dryDelayCurrent = 0.0f;
        dryDelayFill = 0;
        dryDelayFedChannels = 0;
      }
      dryDelayRing = std::move(next);
      dryDelayRingCapacity = needed;
      dryDelayWritePos = 0;
    } else if (!carryHistory) {
      // Fresh prime on an already-large-enough ring: zero it and restart
      // from undelayed (the reads stay inside dryDelayFill until it slides
      // up, so the zeroed region is never heard).
      std::fill(dryDelayRing.begin(), dryDelayRing.end(), 0.0f);
      dryDelayCurrent = 0.0f;
      dryDelayFill = 0;
      dryDelayWritePos = 0;
      dryDelayFedChannels = 0;
    }
    // carryHistory on a large-enough ring keeps everything as it is.
    dryDelayGlideStep = armDryDelayGlideStep();
  }

  /** Retire the line (a NAM measurement no longer applies: a type swap
      away from NAM, or the compensation seam off): frees the ring, and
      the RT stage's gate then costs one false branch. */
  void retireDryDelayLine() {
    latencySamples = 0;
    polarityInverted = false;
    latencyPeakRatio = 0.0;
    latencyLobeRatio = 0.0;
    latencyAmbiguous = false;
    dryDelayRing.clear();
    dryDelayRing.shrink_to_fit();
    dryDelayRingCapacity = 0;
    dryDelayWritePos = 0;
    dryDelayFill = 0;
    dryDelayCurrent = 0.0f;
    dryDelayGlideStep = 0.0f;
    dryDelayFedChannels = 0;
    dryDelayNeedsReprime = true;
  }

  /** Audio thread: replace `dry` (this block's dry copy in processLane) in
      place with the version delayed by the measured baked latency, so the
      Mix below blends dry against the late wet in phase instead of into a
      comb. Feed-then-read: the callback's frames go into the ring first,
      so a read at delay d takes both this callback's frames (i >= d) and
      history (i < d) from one place; the capacity invariant (>= d + n)
      keeps the feed from clobbering the history its own reads need, and
      d <= dryDelayFill keeps reads out of the never-fed region. With the
      glide settled (the common case) this is one gather per sample per
      channel; during a glide it is a two-tap linear interpolation that
      lands exactly on integer taps whenever the fraction is zero. */
  void processDryLatency(juce::AudioBuffer<float>& dry, int numChannels, int numSamples) {
    if (dryDelayNeedsReprime || numChannels != dryDelayFedChannels) {
      // History from before a skip gap (or fed with another channel count)
      // is stale: restart undelayed and glide back up — continuous with
      // the pass-through the block just came from.
      dryDelayNeedsReprime = false;
      dryDelayFill = 0;
      dryDelayCurrent = 0.0f;
      dryDelayGlideStep = armDryDelayGlideStep();
    }
    const size_t capacity = dryDelayRingCapacity;
    if (capacity == 0 || numSamples <= 0)
      return; // defensive: no line armed

    // Feed (two-segment copies span the wrap).
    const size_t w = dryDelayWritePos;
    const size_t first = juce::jmin<size_t>(static_cast<size_t>(numSamples), capacity - w);
    for (int ch = 0; ch < numChannels; ++ch) {
      const float* src = dry.getReadPointer(ch);
      float* row = dryDelayRing.data() + static_cast<size_t>(ch) * capacity;
      std::copy(src, src + first, row + w);
      if (numSamples > first)
        std::copy(src + first, src + numSamples, row);
    }
    dryDelayWritePos = (w + static_cast<size_t>(numSamples)) % capacity;
    dryDelayFill = juce::jmin(dryDelayFill + numSamples, static_cast<int>(capacity));
    dryDelayFedChannels = numChannels;

    // Read back, delayed.
    const float latencyF = static_cast<float>(latencySamples);
    const float capacityF = static_cast<float>(capacity);
    const float wF = static_cast<float>(w);
    float d = dryDelayCurrent;
    const float step = dryDelayGlideStep;
    float* outL = dry.getWritePointer(0);
    float* outR = numChannels > 1 ? dry.getWritePointer(1) : nullptr;
    const float* row0 = dryDelayRing.data();
    const float* row1 = numChannels > 1 ? row0 + capacity : nullptr;

    if (step == 0.0f && d == latencyF) {
      // Settled: integer delay, one gather per sample.
      for (int i = 0; i < numSamples; ++i) {
        long pos = static_cast<long>(w) + i - latencySamples;
        if (pos < 0)
          pos += static_cast<long>(capacity);
        else if (pos >= static_cast<long>(capacity))
          pos -= static_cast<long>(capacity);
        const size_t p = static_cast<size_t>(pos);
        outL[i] = row0[p];
        if (outR != nullptr)
          outR[i] = row1[p];
      }
    } else {
      // Gliding: fractional read delay, two-tap interpolation. Clamping on
      // arrival zeroes the step so the next callback takes the settled
      // path; d stays <= dryDelayFill throughout (both start together and
      // the step is clamped to <= 1 frame per fed frame).
      for (int i = 0; i < numSamples; ++i) {
        d += step;
        if ((step > 0.0f && d >= latencyF) || (step < 0.0f && d <= latencyF)) {
          d = latencyF;
          dryDelayGlideStep = 0.0f;
        }
        float pos = wF + static_cast<float>(i) - d;
        if (pos < 0.0f)
          pos += capacityF;
        else if (pos >= capacityF)
          pos -= capacityF;
        const int i0 = static_cast<int>(pos);
        const float frac = pos - static_cast<float>(i0);
        int i1 = i0 + 1;
        if (i1 == static_cast<int>(capacity))
          i1 = 0;
        const float a0 = row0[i0];
        outL[i] = a0 + (row0[i1] - a0) * frac;
        if (outR != nullptr) {
          const float b0 = row1[i0];
          outR[i] = b0 + (row1[i1] - b0) * frac;
        }
      }
    }
    dryDelayCurrent = d;
  }

  // IR-specific processing.
  // convolverMono: IR channel 0 loaded with Stereo::no; applies the same (left) kernel to
  //   every audio channel. Always present for a loaded IR; used as the mono fallback.
  // convolverStereo: IR loaded with Stereo::yes; audio ch0 ⊗ IR ch0, audio ch1 ⊗ IR ch1.
  //   Only created when the IR file actually has >= 2 channels (true stereo IR).
  // The convolution engine is picked at load time by IR length: cab IRs use
  // JUCE's uniform zero-latency engine, reverb-length IRs the same for their
  // head plus an irTail for the rest; see prepareBlockModelOffThread.
  std::unique_ptr<juce::dsp::Convolution> convolverMono;
  std::unique_ptr<juce::dsp::Convolution> convolverStereo;
  std::unique_ptr<IrTail> irTailMono, irTailStereo;
  // Convolution always runs at kChainBaseSampleRate: when the chain is
  // oversampled this island decimates the block's wet path to the base rate
  // around the convolver and interpolates back (linear processing gains
  // nothing from oversampling; its CPU scales ~quadratically with the rate).
  // Bypass (zero-cost) at factor 1. See ChainOversampler.h.
  ChainOversampler irBaseRateIsland;
  int irNumChannels{1};  // channels in the loaded IR file (1 or 2)
  // Off: a stereo IR runs its left channel on both sides. Chain state, on by
  // default; inert for mono IRs and NAM blocks.
  bool irStereoEnabled{true};
  // Loaded IR length in base-rate samples (post trim + resample, read off
  // the built engine). Feeds refreshIrTailLength / getTailLengthSeconds so
  // hosts render real reverb tails.
  int irLengthBaseSamples{0};
  // The single cab-like / reverb-like classification. Short = cab-like:
  // -18 dB output pad (spectrally concentrated kernels play back hot at
  // unit energy), 100% default mix. Long = reverb-like: no pad (diffuse
  // kernels sit at ≈ dry level at unit energy), 50% default mix. Decided by
  // the tone's gear when it is unambiguous ("cab" / "space"), else by the
  // kernel length against the cutoff in ProcessorModelLoader.cpp (see
  // irIsLongFor there). Runtime-only: recomputed on every load. Shipped to
  // the UI as `irLong`.
  bool irIsLong{false};
  juce::LinearSmoothedValue<float> irNormalizationSmoother;
  float irNormalizationGainLinear{1.0f};

  // Per-block loudness normalization toggle, NAM only (off = the capture's
  // true level, which is real information; IR normalization is always on
  // because an IR file's absolute level means nothing). On by default; part
  // of the chain state so presets carry their own gain staging. The UI
  // exposes it as an optional (=) header control behind an advanced
  // preference.
  bool normalizeEnabled{true};

  // Per-block NAM A2 size, stored in NAM's own slimmable-size domain (0..1;
  // 0.0 = lite, 1.0 = full, and the tier boundary belongs to the tier above,
  // so 0.5 already selects full). The value feeds
  // NamEngine::setSlimmableSize verbatim. Inert for IR blocks, like
  // normalizeEnabled. Part of the chain state so presets carry each block's
  // size; new blocks start at the machine-wide default
  // (TONE3000Processor::setNamSlimSizeDefault) and setBlockSlimSize retiers
  // the loaded engine in place.
  double namSlimSize{0.0};

  // Per-block controls (normalized 0..1)
  float inputGainNormalized{0.5f};  // 0.5 = unity gain; drives the block harder/softer
  juce::LinearSmoothedValue<float> inputGainSmoother;
  float outputGainNormalized{0.5f};  // 0.5 = unity gain
  juce::LinearSmoothedValue<float> outputGainSmoother;
  float mixNormalized{1.0f};  // 0 = dry, 1 = wet
  juce::LinearSmoothedValue<float> mixSmoother;
  // Conv "Dry" control: a gain on the dry path only (the DRY term of the Mix
  // crossfade), 0.5 = unity, +/-24 dB. Convolution blocks only; click-free via its smoother.
  float convDryNormalized{0.5f};
  juce::LinearSmoothedValue<float> convDrySmoother;
  // Reverb "Dry" control: same law as convDry (0.5 = unity, +/-24 dB on the
  // DRY term of the Mix crossfade), reverb blocks only; click-free via smoother.
  juce::LinearSmoothedValue<float> reverbDrySmoother;

  // Per-block meter levels (dB, -60 floor). Written by the audio thread every
  // block, read by the UI via getMeterLevels(). Input is measured post
  // input-gain (what the model actually receives), output post mix + Out
  // Gain. The output is kept per channel (equal on a one-channel lane) so
  // the card can show a stereo IR's two sides.
  std::atomic<float> inputMeterDb{-60.0f};
  std::atomic<float> outputMeterDbL{-60.0f};
  std::atomic<float> outputMeterDbR{-60.0f};
  // Studio Compressor gain reduction, shipped as REDUCTION AMOUNT in dB
  // (0 = idle, up to 60) — the negated engine GR (which is -60..0). Amount
  // domain keeps the UI meter store's 0-dB clip latch from firing on a
  // perfectly ordinary reduction reading. Written by the audio thread right
  // after StudioCompressor::process(), read by the UI via getMeterLevels()
  // (the "gr" field of a block's payload). Inert for every other kind.
  std::atomic<float> studioCompGrMeterDb{0.0f};

  // FET Compressor gain reduction -- the same REDUCTION-AMOUNT domain and
  // plumbing as studioCompGrMeterDb above (0 = idle, up to 60; the negated
  // engine GR, which is -60..0). Written by the audio thread right after
  // FetCompressor::process(), read by the UI via getMeterLevels() (the "gr"
  // field of a block's payload). Inert for every other kind.
  std::atomic<float> fetGrMeterDb{0.0f};

  // Stress-8 gain reduction -- the same REDUCTION-AMOUNT domain and plumbing
  // as studioCompGrMeterDb above (0 = idle, up to 60; the negated engine GR,
  // which is -60..0). Written by the audio thread right after Stress8DSP::
  // process(), read by the UI via getMeterLevels() (the "gr" field of a
  // block's payload). Inert for every other kind.
  std::atomic<float> stress8GrMeterDb{0.0f};

  // Per-block 6-band EQ: on the wet signal after the model by default
  // (before Out Gain and the mix), or between the input gain and the model
  // when its pre flag is on. Flat by default, in which case processing is
  // skipped entirely (single branch per audio block).
  BlockEq eq;

  // NAM Amp (type == NAM_AMP) control chain — the wrappers around
  // the shared namEngine. The block's input gain / mix / out gain are reused;
  // these four modules add the input filter, the style-selectable pre/post
  // tone stack, the post-amp 5-band graphic EQ, and the enhancer. See
  // plugin/include/effects/amphead/. Inert for every other block type.
  AmpHeadInputFilter ampFilter;
  AmpHeadToneStack ampToneStack;
  AmpHeadGraphicEq ampGraphicEq;
  AmpHeadPowerTone ampPowerTone;
  AmpHeadEnhancer ampEnhancer;

  // Built-in effect (type == EFFECT): a self-contained DSP block with no
  // model, so it is loaded from the moment it is created (see Delay.h /
  // Chorus.h). effectKind picks the engine; the scalars are the user-facing
  // settings, mirrored into the engine by setParams. The surrounding
  // input-gain / EQ / Mix / Out-Gain machinery treats it exactly like a
  // NAM/IR wet source.
  EffectKind effectKind = EffectKind::Delay;
  double delayTimeMs = 250.0;   // 5..1000 ms
  double delaySpread = 0.0;     // 0 = L/R same time; 1 = L 0.5x, R 1.5x (stereo width)
  double delayFeedback = 0.35;  // 0..0.9 (echo decay per pass)
  double delayDamping = 0.0;    // 0..1 (low-pass on the feedback path)
  // Delay five-character mode set (see Delay.h class comment + plugin/docs/
  // research/delay-modes.md): the mode + one signature control per mode, stored
  // normalised, inert except when their mode is active.
  int delayMode = 0;            // 0=Digital,1=Tape,2=BBD,3=Mod,4=MemGuy (Delay::kNumModes)
  double delayPing = 0.0;       // Digital signature: parallel->chained L<R morph (0..1)
  double delayHeads = 0.0;      // Tape signature: 0..1 -> 1..4 heads (Delay::headsFromNormalized)
  double delayChip = 0.0;       // BBD signature: drive + per-pass loss + time-coupled tone (0..1)
  double delayMod = 0.0;        // Mod signature: vibrato/duo depth (0..1)
  double delayMmRateHz = Delay::kRateMmDefaultHz;    // MemGuy (5) RATE Hz (0.5..30) -- Memory Man chorus pot, stock 0.8
  double delayMagRateHz = Delay::kRateWobbleDefaultHz; // Magnetic (4) WOBBLE Hz (0.5..30), stock 1.0 slow wow
  double delayRateHz = Delay::kRateModDefaultHz;     // Mod (3) wobble SPEED Hz (0.5..30), stock 1.5
  /** Mirror the delay block's full mode set into the engine in one call (the
      production chain arms the scaffold DC blocker via dcBlock = true). */
  Delay::Params delayParams() const {
    // ORDER MUST MATCH the Delay::Params aggregate exactly (positional)
    // -- 6th..12th: sigPing sigHeads sigChip sigMod sigRate sigMagRate sigMmRate.
    // (2026-10-07: the list was misaligned -- MemGuy/Mod rate knobs stored
    // fine but the engine read the WRONG field, so the knobs went dead.)
    return {delayTimeMs, delayFeedback, delayDamping, delaySpread,
            delayMode, delayPing, delayHeads, delayChip, delayMod, delayRateHz,
            delayMagRateHz, delayMmRateHz, true};
  }
  // Studio Delay (EffectKind::StudioDelay): 17-mode modelled delay (see
  // StudioDelay.h). Params normalised 0..1 except timeMs (ms) + the mod-rate
  // Hz knob. ORDER MUST MATCH StudioDelay::Params (positional).
  int studioDelayMode = 0;            // 0..16 (StudioDelay::kNumModes)
  double studioDelayTimeMs = 320.0;   // 5..10000 ms
  double studioDelayFeedback = 0.35;  // 0..0.9 (echo decay per pass)
  double studioDelayTone = 0.5;       // 0..1 (feedback low-cut: 0 bright, 1 dark)
  double studioDelaySpread = 0.0;     // 0..1 (stereo L/R time offset)
  double studioDelayMod = 0.0;        // 0..1 (tap modulation depth)
  double studioDelayDensity = 0.0;    // 0..4 (sub-variant; 4 = wide)
  double studioDelayDucking = 0.0;    // 0..1 (side-chain duck depth)
  double studioDelayModRate = 0.5;    // 0..1 -> Hz via modRateHz()
  double studioDelayEqLow = 0.0;      // 0..1 (EQ Low high-pass blend)
  double studioDelayDiffSize = 0.5;   // 0..1 (DIFF Size: 4-state .. 13-stage)
  double studioDelayColorDrive = 0.0; // 0..1 (COLOR Drive soft-clip)
  double studioDelayColorAge = 0.0;   // 0..1 (COLOR Age darkening)
  int studioDelayStyle = 1;          // 0=Single, 1=Stereo, 2=MS
  bool studioDelayTapA = false;      // Taps A-D (4-tap multi-tap)
  bool studioDelayTapB = false;
  bool studioDelayTapC = false;
  bool studioDelayTapD = false;
  bool studioDelayDcBlock = true;     // DC blocker on the loop (armed)
  double studioDelayWidth = 0.5;      // 0..1 stereo width of the wet (M/S fold,
                                      // scheme (a)): 0 = mono mid, 0.5 = native,
                                      // 1 = extended (2x side gain)
  double studioDelayAir = 0.0;        // 0..1 wet-side high-shelf sparkle on the
                                      // repeats (Air): 0 = off, 1 = +6 dB shelf
  StudioDelay::Params studioDelayParams() const {
    // ORDER MUST MATCH StudioDelay::Params exactly (positional):
    // {timeMs, feedback, tone, spread, mod, modRate, mode, density, ducking,
    //  eqLow, diffSize, colorDrive, colorAge, style, tapA-D, dcBlock, width,
    //  air}.
    return {studioDelayTimeMs, studioDelayFeedback, studioDelayTone,
            studioDelaySpread, studioDelayMod, studioDelayModRate,
            studioDelayMode, studioDelayDensity, studioDelayDucking,
            studioDelayEqLow, studioDelayDiffSize, studioDelayColorDrive,
            studioDelayColorAge, studioDelayStyle, studioDelayTapA,
            studioDelayTapB, studioDelayTapC, studioDelayTapD,
            studioDelayDcBlock, studioDelayWidth, studioDelayAir};
  }
  // Overdrive (EffectKind::Overdrive): 12-pedal overdrive/fuzz/booster
  // multimeter (see Overdrive.h). All params normalised 0..1 except mode.
  // ORDER MUST MATCH Overdrive::Params (positional).
  int overdriveMode = 0;          // 0..12 (Overdrive::kNumModes)
  double overdriveDrive = 0.5;    // 0..1 (DRIVE / DISTORTION / FUZZ)
  double overdriveTone = 0.5;     // 0..1 (TONE: 0 bright, 1 dark)
  double overdriveLevel = 0.5;    // 0..1 (LEVEL / OUTPUT)
  Overdrive::Params overdriveParams() const {
    // ORDER MUST MATCH Overdrive::Params exactly (positional): {mode, drive,
    //  tone, level}.
    return {overdriveMode, overdriveDrive, overdriveTone, overdriveLevel};
  }
  // RetroReverb (EffectKind::RetroReverb): the 28-program modelled retro reverb
  // (see RetroReverb.h). All params normalised 0..1 except mode.
  int retroReverbMode = 0;          // 0..27 (RetroReverb::kNumModes)
  double retroReverbDecay = 0.5;    // 0..1 (tail length / depth)
  double retroReverbPre = 0.2;      // 0..1 (pre-delay within the program's span)
  double retroReverbDiffusion = 0.15; // 0..1 (diffusion density)
  double retroReverbCrossover = 0.5; // 0..1 (bass/mid/treble crossover point)
  double retroReverbTreble = 0.5;   // 0..1 (high-band level)
  double retroReverbMid = 0.5;      // 0..1 (mid-band level)
  double retroReverbBass = 0.5;     // 0..1 (low-band level)
  double retroReverbModRate = 0.25; // 0..1 (modulation period, fast..slow)
  double retroReverbModDepth = 0.4; // 0..1 (modulation step depth)
  double retroReverbDirt = 0.0;     // 0..1 (output dirt / darkening)
  double retroReverbWidth = 0.5;    // 0..1 (M/S width: 0=mono, 0.5=unity, 1=extended)
  double retroReverbAlt = 0.0;      // 0/1 (alternate voicing; XL modes 6..27 only -- base modes ignore it until the base wave)
  RetroReverb::Params retroReverbParams() const {
    // Designated initializers bind by NAME, not position: a field added or
    // reordered in RetroReverb::Params cannot silently swap values here (the
    // positional-aggregate hazard that swapped rack-reverb's dark/bits pair).
    // A renamed/removed field fails to compile.
    return RetroReverb::Params{
        .mode = retroReverbMode,
        .decay = retroReverbDecay,
        .pre = retroReverbPre,
        .diffusion = retroReverbDiffusion,
        .crossover = retroReverbCrossover,
        .treble = retroReverbTreble,
        .mid = retroReverbMid,
        .bass = retroReverbBass,
        .modRate = retroReverbModRate,
        .modDepth = retroReverbModDepth,
        .dirt = retroReverbDirt,
        .width = retroReverbWidth,
        .alt = retroReverbAlt};
  }
  // StudioCompressor (EffectKind::StudioCompressor): the 8-character studio
  // compressor (see effects/studiocompressor/StudioCompressor.h). All params
  // normalised 0..1 except mode.
  // ORDER MUST MATCH StudioCompressor::Params (positional).
  int studioCompressorMode = 0;            // 0..7 (StudioCompressor::kNumModes)
  double studioCompressorThreshold = 0.5;  // 0..1 -> the mode's threshold range
  // The block starts in OPTO (mode 0): ratio/attack/release are the additive
  // OPTO controls whose factory default is the RIGHT end (1.0) = the original
  // opto behaviour (bit-identical). A mode change re-seeds the character's
  // voicing (StudioCompressor::defaultsForMode, ProcessorChain); threshold
  // stays 0.5.
  double studioCompressorRatio = 1.0;      // 0..1 -> the mode's ratio range
  double studioCompressorAttack = 1.0;     // 0..1 -> the mode's attack range
  double studioCompressorRelease = 1.0;    // 0..1 -> the mode's release range
  double studioCompressorMakeup = 0.5;     // 0..1 -> the mode's makeup gain range
  double studioCompressorMix = 1.0;       // 0..1 -> LEGACY NO-OP (persisted for
                                           // saved-state compatibility; the engine Mix
                                           // is hardwired 100 % and this block's
                                           // mixNormalized is the authoritative
                                           // wet/dry control)
  double studioCompressorKnee = 0.0;       // 0..1 -> 0..20 dB soft knee (0 = hard;
                                           // DIGITAL's factory default is 0.5 via defaultsForMode)
  double studioCompressorDrive = 0.0;      // 0..1 -> mode input gain (FET/Studio VCA)
  double studioCompressorSag = 0.0;        // 0..1 -> 0..3 dB gain-reduction-dependent droop (0 = off)
  double studioCompressorZeroLatency = 1.0; // 1.0 = legacy additive pad OFF (default), 0.0 = ON
  double studioCompressorScHp = 0.0;        // 0 = Off, (0..1] -> 20..500 Hz log (detector only)
  double studioCompressorEqLowFreq = 0.465; // 0..1 -> 30..400 Hz log (~100 Hz)
  double studioCompressorEqLowGain = 0.5;   // 0..1 -> -12..+12 dB
  double studioCompressorEqMidFreq = 0.5;   // 0..1 -> 200..5000 Hz log (1 kHz)
  double studioCompressorEqMidGain = 0.5;   // 0..1 -> -12..+12 dB
  double studioCompressorEqMidQ = 0.143;    // 0..1 -> 0.5..4.0 linear (~1.0)
  double studioCompressorEqHighFreq = 0.667;// 0..1 -> 2000..16000 Hz log (~8 kHz)
  double studioCompressorEqHighGain = 0.5;  // 0..1 -> -12..+12 dB
  // High-quality mode: LEGACY NO-OP (kept for saved-state compatibility;
  // superseded by studioCompressorLatencyMode below -- never read).
  double studioCompressorHighQuality = 0.0;
  // The latency mode, three-way cycle: 0 = None (zero-latency path), 1 = Stan
  // (DEFAULT: near-zero AA -- Opto output-stage local AA + distortion
  // Local2xStage), 2 = HQ (the classic oversampled path). Appended LAST:
  // the positional aggregate order mirrors StudioCompressor::Params.
  double studioCompressorLatencyMode = 1.0;
  StudioCompressor::Params studioCompressorParams() const {
    // ORDER MUST MATCH StudioCompressor::Params exactly (positional):
    // {mode, threshold, ratio, attack, release, makeup, mix, knee, drive, sag,
    //  zeroLatency, scHp, eqLowFreq, eqLowGain, eqMidFreq, eqMidGain, eqMidQ,
    //  eqHighFreq, eqHighGain, highQuality, latencyMode}.
    return {studioCompressorMode, studioCompressorThreshold, studioCompressorRatio,
            studioCompressorAttack, studioCompressorRelease, studioCompressorMakeup,
            studioCompressorMix, studioCompressorKnee, studioCompressorDrive,
            studioCompressorSag,
            studioCompressorZeroLatency, studioCompressorScHp, studioCompressorEqLowFreq,
            studioCompressorEqLowGain, studioCompressorEqMidFreq, studioCompressorEqMidGain,
            studioCompressorEqMidQ, studioCompressorEqHighFreq, studioCompressorEqHighGain,
            studioCompressorHighQuality, studioCompressorLatencyMode};
  }
  // StudioReverb (EffectKind::StudioReverb): the modelled studio reverb
  // (see effects/studioreverb/StudioReverb.h). All params normalised 0..1
  // except mode.
  // ORDER MUST MATCH StudioReverb::Params (positional).
  int studioReverbMode = 0;          // 0..24 (StudioReverb::kNumModes)
  double studioReverbDecay = 0.5;    // 0..1 (tail length / depth)
  double studioReverbPre = 0.2;      // 0..1 (pre-delay)
  double studioReverbSize = 0.5;     // 0..1 (room size)
  double studioReverbDiffusion = 0.5; // 0..1 (diffusion density)
  double studioReverbLoCut = 0.0;    // 0..1 (low-frequency cut)
  double studioReverbHiCut = 1.0;    // 0..1 (high-frequency cut)
  double studioReverbTone = 0.5;     // 0..1 (overall tone / air)
  double studioReverbWidth = 0.5;    // 0..1 (M/S width: 0=mono, 0.5=unity, 1=extended)
  // Mod defaults: voice 0's (Plate's) built-in factory mod in the ported 0..1
  // knob space (the ported range math, not the plain Hz/depth), so a fresh
  // chain starts at its voice's mod. A voice change (the ProcessorChain
  // studioReverbMode branch) and every state restore (applyBlockSettings)
  // re-seed both via studioReverbSeedVoiceMod(), so a stale wild value from a
  // pre-voicing save can't survive a voice change or a load.
  double studioReverbModRate = srverbVoice0ModRate01();   // 0..1 (modulation period, fast..slow)
  double studioReverbModDepth = srverbVoice0ModDepth01(); // 0..1 (modulation depth)
  double studioReverbDuck = 0.0;     // 0..1 (side-chain duck depth)
  double studioReverbSpace = 1.0;   // 0/1/2 (0 = Tight, 1 = Normal, 2 = Lush)
  StudioReverb::Params studioReverbParams() const {
    // ORDER MUST MATCH StudioReverb::Params exactly (positional): {mode,
    //  decay, pre, size, diffusion, loCut, hiCut, tone, width, modRate,
    //  modDepth, duck, space}.
    return {studioReverbMode, studioReverbDecay, studioReverbPre, studioReverbSize,
            studioReverbDiffusion, studioReverbLoCut, studioReverbHiCut, studioReverbTone,
            studioReverbWidth, studioReverbModRate, studioReverbModDepth, studioReverbDuck,
            studioReverbSpace};
  }
  // The voice's built-in mod in 0..1 knob space (the ported range math the
  // knob mapping uses): the mode-change branch and the state-restore path
  // both re-seed the block's mod knobs to the selected voice's factory row.
  void studioReverbSeedVoiceMod() {
    const auto& voice = srverb::factoryVoices()[static_cast<size_t>(
        juce::jlimit(0, StudioReverb::kNumModes - 1, studioReverbMode))];
    studioReverbModRate =
        srverb::rangeTo01(srverb::paramDesc(srverb::paramIndexForId("mod_rate")),
                          voice.modRate);
    studioReverbModDepth =
        srverb::rangeTo01(srverb::paramDesc(srverb::paramIndexForId("mod_depth")),
                          voice.modDepth);
  }
  // BbdDelay (EffectKind::BbdDelay): the analog bucket-brigade delay (see
  // BbdDelay.h). All params normalised 0..1 except mode.
  // ORDER MUST MATCH BbdDelay::Params (positional).
  // FACTORY DEFAULTS (user-specified wave-3 set) MUST stay equal to the
  // BbdDelay::Params defaults, the ChainState parse defaults and the
  // ProcessorState load fallbacks (house rule: engine-defaults ==
  // chain-defaults). Time law: ms(t) = t*2000 (scales::bbdDelayTimeMs;
  // engine maxDelay = 2*sampleRate) -> 270 ms is t = 270/2000 = 0.135.
  int bbdDelayMode = 0;              // 0..kNumModes-1 (BbdDelay::kNumModes = 9 mode wave)
  double bbdDelayTime = 0.135;       // 0..1 -> delay ms: 270 ms @ ms(t)=t*2000
  double bbdDelayFeedback = 0.3;     // 0..1 -> loop gain: 30%
  double bbdDelayTone = 0.5;         // 0..1 -> damping
  double bbdDelayModRate = 0.5;      // 0..1 -> BBD warble rate
  double bbdDelayModDepth = 0.5;     // 0..1 -> BBD warble depth
  double bbdDelayWidth = 0.5;        // 0..1 -> stereo width
  double bbdDelayGrain = 0.0;        // 0..1 -> allpass coloration (0 = clean digital default)
  double bbdDelayDirt = 0.0;         // 0..1 -> saturation
  // Tap spine (the 2026-12 wave; appended AFTER dirt -- the positional packer
  // order below must match BbdDelay::Params). T1 is the MAIN read term (gated
  // into the wet sum by bbdDelayTap1, default ON); taps 2/3 are gated reads on
  // the same kernel, never feeding back.
  double bbdDelayTime2 = 0.2;        // 0..1 -> tap 2 delay (same ms law as Time)
  double bbdDelayTime3 = 0.3;        // 0..1 -> tap 3 delay
  double bbdDelayLevel2 = 1.0;       // 0..1 -> tap 2 read level
  double bbdDelayLevel3 = 1.0;       // 0..1 -> tap 3 read level
  double bbdDelayTap2 = 0.0;         // 0/1: tap 2 into the wet sum (default off)
  double bbdDelayTap3 = 0.0;         // 0/1: tap 3 into the wet sum (default off)
  double bbdDelayTap1 = 1.0;         // 0/1: the MAIN read into the wet sum (default ON)
  BbdDelay::Params bbdDelayParams() const {
    // ORDER MUST MATCH BbdDelay::Params exactly (positional): {mode, time,
    //  feedback, tone, modRate, modDepth, width, grain, dirt, time2, time3,
    //  level2, level3, tap2, tap3, tap1}.
    return {bbdDelayMode, bbdDelayTime, bbdDelayFeedback, bbdDelayTone,
            bbdDelayModRate, bbdDelayModDepth, bbdDelayWidth, bbdDelayGrain,
            bbdDelayDirt, bbdDelayTime2, bbdDelayTime3, bbdDelayLevel2,
            bbdDelayLevel3, bbdDelayTap2, bbdDelayTap3, bbdDelayTap1};
  }

  // BbdDelay per-mode output trim (the kTapeEchoModeTrimDb pattern): a level
  // parity band for the 2026-12 BBD mode wave. LAW: every entry is EXACTLY
  // 0.0f or a real trim <= -3.0 dB (no cosmetic/positive trims); 0 dB entries
  // are load-bearing -- x * 1.0f is bit-identical, so in-band modes pass
  // through untouched (pinned by BbdDelayModeTest.ModeTrimTableIsSurgical).
  // MEASURED at the factory dials vs Standard (ModeLevelParityAtFactoryDials
  // printfs); entries are set from data, not taste.
  static constexpr float kBbdDelayModeTrimDb[BbdDelay::kNumModes] = {
      0.0f,  // kStandard -- the reference level (0 dB by definition)
      0.0f,  // kChip
      0.0f,  // kWarped
      0.0f,  // kPump
      0.0f,  // kDoubler
      0.0f,  // kGrit
      0.0f,  // kSplice
      0.0f,  // kLoFi
      0.0f,  // kWarm
  };
  static constexpr double kBbdDelayTrimTauSec = 0.05;

  // Live trim gain: the tapeEchoModeTrimGain idiom (a 50 ms ramp,
  // snap-on-prepare in prepareChainBlock, per-block retarget from the
  // persisted mode). Snapped so a created/restored block starts at its own
  // mode's level; mode changes glide click-free through the ramp.
  juce::LinearSmoothedValue<float> bbdDelayModeTrimGain{1.0f};

  // Apply the per-mode output trim right after bbdDelay.process (Processor.cpp;
  // the processTapeEchoModeTrim pattern): at rest the gain is a hoisted
  // constant multiply; while the 50 ms ramp moves it, per-sample steps are
  // click-free (the TapeEcho ModeTrimGlideIsClickFree law).
  void processBbdDelayModeTrim(juce::AudioBuffer<float>& buffer, int numChannels,
                               int numSamples) {
    const int mode = juce::jlimit(0, BbdDelay::kNumModes - 1, bbdDelayMode);
    bbdDelayModeTrimGain.setTargetValue(
        juce::Decibels::decibelsToGain(kBbdDelayModeTrimDb[mode]));
    float* const pL = buffer.getWritePointer(0);
    float* const pR = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;
    if (!bbdDelayModeTrimGain.isSmoothing()) {
      const float g = bbdDelayModeTrimGain.getNextValue();
      for (int i = 0; i < numSamples; ++i) {
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    } else {
      for (int i = 0; i < numSamples; ++i) {
        const float g = bbdDelayModeTrimGain.getNextValue();
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    }
  }

  // TapeEcho (EffectKind::TapeEcho): three-head tape delay + spring reverb
  // (see TapeEcho.h). All params normalised 0..1 except age (0..2).
  // ORDER MUST MATCH TapeEcho::Params (positional).
  double tapeEchoHead1 = 1.0;       // 0/1: read head 1 (1x) into playback
  double tapeEchoHead2 = 0.0;       // 0/1: read head 2 (1.9x) into playback
  double tapeEchoHead3 = 0.0;       // 0/1: read head 3 (2.75x) into playback
  double tapeEchoRev = 0.0;         // 0/1: spring tank return on/off
  double tapeEchoRate = 0.5;        // 0..1 tape speed; sync mode = detent 0..10
  double tapeEchoIntensity = 0.3;   // 0..1 regeneration
  double tapeEchoInput = 0.8;       // 0..1 record/spring drive
  double tapeEchoRecord = 1.0;      // 0/1 record feed toggle
  double tapeEchoAge = 0.0;         // 0..2: 0=New, 1=Used, 2=Old
  double tapeEchoNoise = 0.0;       // 0..1 noise bed level
  double tapeEchoHum = 0.0;         // 0/1: 0=60 Hz, 1=50 Hz
  double tapeEchoWow = 0.25;        // 0..1 wow & flutter depth
  double tapeEchoBass = 0.5;        // 0..1 echo return bass
  double tapeEchoTreble = 0.5;      // 0..1 echo return treble
  double tapeEchoEchoLevel = 0.7;   // 0..1 echo return level
  double tapeEchoReverbLevel = 0.5; // 0..1 spring return level
  double tapeEchoSpring = 1.0;      // 0/1 spring type (0 Standard, 1 Tape)
  double tapeEchoSync = 0.0;        // 0/1 tempo sync
  double tapeEchoEchoPan = 0.5;     // 0..1
  double tapeEchoReverbPan = 0.5;   // 0..1
  double tapeEchoDwell = 0.7;       // 0..1 spring/reverb drive
  double tapeEchoSpringSize = 0.8;  // 0..1 -> SpringReverb size (tank delay length)
  double tapeEchoSpringDecay = 0.8; // 0..1 -> SpringReverb resonance (decay/feedback)
  double tapeEchoSpringDark = 0.65;    // 0..1 -> SpringReverb damping (return brightness)
  double tapeEchoSpringDiffuse = 0.60; // 0..1 -> SpringReverb dispersion stages
  double tapeEchoWidth = 0.5;        // 0..1 stereo WIDTH of the wet (M/S fold; 0 = mono, 0.5 = native, 1 = extended)
  double tapeEchoDetune = 0.5;         // 0..1 tape speed DETUNE: 0.5 = 0 %, 0 = -3 % (fast), 1 = +3 % (slow)
  int tapeEchoMode = 0;        // 0..kNumModes-1 (TapeEcho::Mode; APPEND-ONLY save contract -- never renumber). Missing key defaults to 0 (Standard); clamped jlimit(0, kNumModes-1) on every load path.
  double tapeEchoPingPong = 0.0; // 0/1 ping-pong toggle (the rackDelayPingPong precedent, adapted to the tape wet sum). Missing key defaults to 0 (off); clamped jlimit(0,1) on every load path; PP-off is bit-identical to the pre-PP engine.
  TapeEcho::Params tapeEchoParams() const {
  // ORDER MUST MATCH TapeEcho::Params exactly (positional): {head1, head2,
  //  head3, rev, rate, intensity, input, record, age, noise, hum, wow, bass,
  //  treble, echoLevel, reverbLevel, spring, sync, echoPan, reverbPan,
  //  dwell, springSize, springDecay, springDark, springDiffuse, width, detune,
  //  mode, pingPong}.
  return {tapeEchoHead1, tapeEchoHead2, tapeEchoHead3, tapeEchoRev,
      tapeEchoRate, tapeEchoIntensity, tapeEchoInput,
      tapeEchoRecord, tapeEchoAge, tapeEchoNoise, tapeEchoHum,
      tapeEchoWow, tapeEchoBass, tapeEchoTreble, tapeEchoEchoLevel,
      tapeEchoReverbLevel, tapeEchoSpring, tapeEchoSync, tapeEchoEchoPan,
      tapeEchoReverbPan, tapeEchoDwell, tapeEchoSpringSize,
      tapeEchoSpringDecay, tapeEchoSpringDark, tapeEchoSpringDiffuse,
      tapeEchoWidth, tapeEchoDetune, tapeEchoMode,
      static_cast<int>(tapeEchoPingPong)};  // the rackDelayPingPong cast idiom (ChainBlock.h:1260 precedent)
  }
  // StudioChorus (EffectKind::StudioChorus): the studio chorus block (see
  // effects/chorus/StudioChorus.h). All params normalised 0..1.
  // ORDER MUST MATCH StudioChorus::Params (positional).
  int studioChorusMode = 0;        // 0..9 (StudioChorus::kNumModes); preset loader
  double studioChorusRate = 0.30;    // 0..1 LFO rate
  double studioChorusDepth = 0.5;    // 0..1 modulation depth
  double studioChorusOffset = 0.5;   // 0..1 base delay offset
  double studioChorusWidth = 0.70;   // 0..1 stereo width
  double studioChorusColor = 0.5;    // 0..1 tone color
  double studioChorusTone = 0.5;     // 0..1 brightness/tone
  double studioChorusInput = 0.5;    // 0..1 input gain
  double studioChorusOutput = 0.5;   // 0..1 output gain
  double studioChorusPan = 0.5;      // 0..1 pan
  double studioChorusDelay = 0.50;   // 0..1 -> 2..35 ms (log) base/centre delay
  double studioChorusHpf = 0.0;      // 0..1 -> 20..500 Hz (log) wet HPF (0 = bypass)
  StudioChorus::Params studioChorusParams() const {
    // ORDER MUST MATCH StudioChorus::Params exactly (positional): {mode, rate,
    //  depth, offset, width, color, tone, input, output, pan, delay, hpf}.
    return {studioChorusMode, studioChorusRate, studioChorusDepth,
            studioChorusOffset, studioChorusWidth, studioChorusColor,
            studioChorusTone, studioChorusInput, studioChorusOutput,
            studioChorusPan, studioChorusDelay, studioChorusHpf};
  }
  // UniMod (EffectKind::UniMod): the ensemble-style opto phase-modulation
  // block (see effects/unimod/UniMod.h). All params normalised 0..1.
  // ORDER MUST MATCH UniMod::Params (positional).
  double uniModSpeed = 0.5;       // 0..1 -> 0.05..7.6 Hz (log-ish, noon ~1 Hz)
  double uniModIntensity = 0.65;  // 0..1 LFO depth into the lamp drive
  double uniModSwirl = 0.25;      // 0..1 STATIC lamp drive bias
  double uniModDrive = 0.5;       // 0..1 clipper amount (0 = transparent)
  double uniModMatch = 0.5;       // 0..1 internal dry/wet trim (notch depth)
  double uniModTone = 0.5;        // 0..1 (0.5 = noon = bit-transparent)
  double uniModFeedback = 0.0;    // 0..1 resonance (loop gain capped < 1)
  double uniModSpread = 0.5;      // 0..1 L/R LDR mismatch (0 = bit-identical)
  double uniModWidth = 0.5;       // 0..1 M/S side gain (0.5 = noon = transparent)
  int uniModMode = 0;             // 0 = Chorus, 1 = Vibrato
  int uniModSpeedDiv2 = 0;        // 0 = /1, 1 = /2 sub-octave
  int uniModBig = 0;              // 0 = normal, 1 = Big (greatly strengthened)
  UniMod::Params uniModParams() const {
    // ORDER MUST MATCH UniMod::Params exactly (positional): {speed,
    //  intensity, swirl, drive, match, tone, feedback, spread, width,
    //  mode, speedDiv2, big}.
    return {uniModSpeed, uniModIntensity, uniModSwirl, uniModDrive,
            uniModMatch, uniModTone, uniModFeedback, uniModSpread,
            uniModWidth, uniModMode, uniModSpeedDiv2, uniModBig};
  }
  // Vibrato (EffectKind::Vibrato): the dedicated pitch-vibrato block (see
  // effects/vibrato/Vibrato.h). All params normalised 0..1; the rate face is a
  // two-segment log law (0.1..1.6..10 Hz, noon 1.6), time 2..14 ms linear,
  // tone a wet LP 2..20 kHz log (HIGH = BRIGHTER -- the OPPOSITE of June's
  // pole-side tone law), spread 0..1 -> 0..180 degrees of LFO phase offset,
  // feedback 0..0.9 loop gain (no clip inside the loop).
  // ORDER MUST MATCH Vibrato::Params (positional).
  double vibratoRate = 0.5;       // 0..1 -> LFO Hz (two-segment log 0.1..1.6..10)
  double vibratoDepth = 0.5;      // 0..1 -> 0..+-1.2 ms excursion @48k (additive around the base)
  double vibratoTime = 0.4;       // 0..1 -> 2..14 ms base delay (0.4 = 6.8 ms, the ~7 ms anchor)
  double vibratoSpread = 0.0;     // 0..1 -> L/R LFO phase offset 0..180 degrees (0 = dual-mono)
  double vibratoTone = 0.5;       // 0..1 -> wet LP 2..20 kHz log; HIGH = BRIGHTER (user ruling)
  double vibratoFeedback = 0.0;   // 0..1 -> loop gain 0..0.9 (capped < 1; off by default)
  int vibratoMode = 0;            // 0..Vibrato::kNumModes-1 (the mode axis; appended LAST -- matches Vibrato::Params order)
  Vibrato::Params vibratoParams() const {
    // ORDER MUST MATCH Vibrato::Params exactly (positional): {rate, depth,
    //  time, spread, tone, feedback, mode}.
    return {vibratoRate, vibratoDepth, vibratoTime, vibratoSpread,
            vibratoTone, vibratoFeedback, vibratoMode};
  }
  // Phaser (EffectKind::Phaser): the dedicated phaser block (see
  // effects/phaser/Phaser.h). All params normalised 0..1; the rate face is a
  // two-segment log law (0.05..0.5..5.0 Hz, x the mode rate scale), depth the
  // octave sweep width (whole-term per-mode floor), feedback BIPOLAR (face
  // 0..1 -> +-0.9 loop gain, noon 0.5 = 0 = purest notches), tone the sweep
  // CEILING (HIGH = BRIGHTER, the geometric law from 800 Hz).
  // ORDER MUST MATCH Phaser::Params (positional).
  double phaserRate = 0.5;       // 0..1 -> LFO Hz (two-segment log 0.05..0.5..5.0)
  double phaserDepth = 0.55;     // 0..1 -> octave sweep width (per-mode floor)
  double phaserFeedback = 0.5;   // 0..1 -> BIPOLAR loop gain +-0.9 (noon = 0)
  double phaserTone = 0.6;       // 0..1 -> sweep ceiling; HIGH = BRIGHTER
  int phaserMode = 0;            // 0..Phaser::kNumModes-1 (appended LAST -- matches Phaser::Params order)
  Phaser::Params phaserParams() const {
    // ORDER MUST MATCH Phaser::Params exactly (positional): {rate, depth,
    // feedback, tone, mode}.
    return {phaserRate, phaserDepth, phaserFeedback, phaserTone, phaserMode};
  }
  // AutoWah (EffectKind::AutoWah): the dedicated envelope filter (auto-wah)
  // block (see effects/autowah/AutoWah.h). All params normalised 0..1; the
  // attack/release/min/max/resonance faces are single-segment log laws (the
  // KnobScale makeLogScale faces MUST stay identical or the readouts snap):
  // attack 1..100 ms, release 20..800 ms, min 120..1200 Hz, max 800..5000 Hz,
  // resonance Q 0.7..12. The mode/direction ints are appended LAST, in
  // Params order (mode SECOND-to-last, direction LAST).
  // ORDER MUST MATCH AutoWah::Params (positional).
  double autoWahSensitivity = 0.60;                 // 0..1 -> env->cutoff drive
  double autoWahAttack = 0.5;                       // 0..1 -> 1..100 ms (log)
  double autoWahRelease = 0.4621316888892222;       // 0..1 -> 20..800 ms (log)
  double autoWahMinFreq = 0.4259687322722811;       // 0..1 -> 120..1200 Hz (log)
  double autoWahMaxFreq = 0.6431664947275296;        // 0..1 -> 800..5000 Hz (log)
  double autoWahResonance = 0.7560699358096267;     // 0..1 -> Q 0.7..12 (log)
  int autoWahMode = 2;            // 0..AutoWah::kNumModes-1 (Vowel/Throat/Quack/Swell); DEFAULT Quack -- the 2026-12-15 audition ruling (ints never move)
  int autoWahDirection = 0;       // 0..AutoWah::kNumDirections-1 (Up/Down)
  AutoWah::Params autowahParams() const {
    // ORDER MUST MATCH AutoWah::Params exactly (positional): {sensitivity,
    // attack, release, minFreq, maxFreq, resonance, mode, direction}.
    return {autoWahSensitivity, autoWahAttack, autoWahRelease, autoWahMinFreq,
            autoWahMaxFreq, autoWahResonance, autoWahMode, autoWahDirection};
  }
  // Imperator (EffectKind::Imperator): single-channel dual-stage overdrive
  // (see effects/imperator/Imperator.h). All params normalised 0..1 except
  // the two 3-pos selects; volume stores the AUDIO-TAPER gain (not the knob
  // position -- the UI scale owns the taper conversion).
  // ORDER MUST MATCH Imperator::Params (positional).
  double imperatorDrive = 0.5;     // 0..1 stage-1 feedback drive
  double imperatorTone = 0.5;      // 0..1 passive tone stack (1 = full treble)
  double imperatorPresence = 0.0;  // 0..1 hi-cut RELEASE (0 CCW = darkest stock voicing)
  double imperatorVolume = 0.126;  // audio-taper stored gain (~-18 dB at noon)
  double imperatorClipMode = 1;    // 0..2: clipper off / soft / hard
  double imperatorSupply = 0;      // 0..2: 9 V / 12 V / 18 V
  Imperator::Params imperatorParams() const {
    // ORDER MUST MATCH Imperator::Params exactly (positional): {drive,
    //  tone, presence, volume, clipMode, supply}.
    return {imperatorDrive, imperatorTone, imperatorPresence, imperatorVolume,
            imperatorClipMode, imperatorSupply};
  }
  // Timotheos (EffectKind::Timotheos): transparent overdrive with a coupled
  // Drive/Bass feedback network and a 3-pos diode clipper (see
  // effects/timotheos/Timotheos.h). All params normalised 0..1; the clip and
  // supply selects are 0..2 ints and level stores the knob POSITION (the
  // engine applies the audio-taper law internally).
  // ORDER MUST MATCH Timotheos::Params (positional).
  double timotheosDrive = 0.40;  // 0..1 feedback-leg drive
  double timotheosBass = 0.55;   // 0..1 bass CUT (up = more cut)
  double timotheosTone = 0.45;   // 0..1 treble CUT (up = darker)
  double timotheosLevel = 0.65;  // 0..1 knob position (engine owns the taper)
  double timotheosClip = 1;      // 0..2: Hard / Open / Soft
  double timotheosSupply = 0;    // 0..2: 9 V / 12 V / 18 V
  Timotheos::Params timotheosParams() const {
    // ORDER MUST MATCH Timotheos::Params exactly (positional): {drive,
    //  bass, tone, level, clip, supply}.
    return {timotheosDrive, timotheosBass, timotheosTone, timotheosLevel,
            timotheosClip, timotheosSupply};
  }
  // Echo Boost (EffectKind::EchoBoost): high-headroom single-JFET clean boost
  // with a 3-pos source-degeneration tone switch, a non-monotonic bridged
  // volume law and an output-load selector (see effects/echoboost/EchoBoost.h).
  // All params normalised 0..1; volume stores the KNOB POSITION (the engine
  // owns the bridged-pot law); mode/trimLink/outputLoad are small-int selects.
  // ORDER MUST MATCH EchoBoost::Params (positional).
  double echoBoostVolume = 0.5;     // 0..1 knob position (engine owns the law)
  double echoBoostMode = 2;         // 0..2: Bright / Mid / Dark
  double echoBoostInputTrim = 0.5;  // 0..1: -12..+12 dB
  double echoBoostOutputTrim = 0.5; // 0..1: -12..+12 dB (mirrored when linked)
  double echoBoostTrimLink = 0;     // 0/1: output trim mirrors input trim
  double echoBoostOutputLoad = 0;   // 0..2: 68 k / 1 M / none
  EchoBoost::Params echoBoostParams() const {
    // ORDER MUST MATCH EchoBoost::Params exactly (positional): {volume,
    // mode, inputTrim, outputTrim, trimLink, outputLoad}.
    return {echoBoostVolume, echoBoostMode, echoBoostInputTrim,
            echoBoostOutputTrim, echoBoostTrimLink, echoBoostOutputLoad};
  }
  // JuneChorus (EffectKind::JuneChorus): the dual-voice studio chorus (see
  // JuneChorus.h). All params normalised 0..1; the rates are a straight-Hz
  // face (stored value = LFO Hz, floored at 0.05) so the defaults 0.5/0.83
  // sit on the reference 0.5/0.83 Hz voices. depth/time/tone/feedback/width
  // reproduce the original constants at their defaults.
  // ORDER MUST MATCH JuneChorus::Params (positional).
  double juneChorusC1Enable = 1.0;   // 0/1: voice 1 on/off
  double juneChorusC2Enable = 0.0;   // 0/1: voice 2 on/off (off by default)
  double juneChorusC1Rate = 0.5;     // 0..1 -> LFO Hz (0.5 = 0.5 Hz)
  double juneChorusC2Rate = 0.83;    // 0..1 -> LFO Hz (0.83 = 0.83 Hz)
  double juneChorusDepth = 0.5;      // 0..1 modulation depth (0.5 = the original 0.3 amount)
  double juneChorusC1Time = 0.35;    // 0..1 M1 base delay (0.35 = 7.0 ms)
  double juneChorusC2Time = 0.35;    // 0..1 M2 base delay (0.35 = 7.0 ms)
  double juneChorusC1Tone = 0.87;    // 0..1 M1 LP cutoff (0.87 = 0.95)
  double juneChorusC2Tone = 0.87;    // 0..1 M2 LP cutoff (0.87 = 0.95)
  double juneChorusFeedback = 0.0;   // 0..1 (0 = off)
  double juneChorusWidth = 0.5;      // 0..1 -> house M/S side gain on the 2ch WET (0=mono, 0.5=stock/unity, 1=extended); decorrelates the two anti-phase voices on the averaged input (see JuneChorus.h)
  double juneChorusC1Level = 0.5;    // 0..1 per-voice gain (0.5 = 0 dB)
  double juneChorusC2Level = 0.5;    // 0..1 per-voice gain (0.5 = 0 dB)
  int juneChorusMode = 0;            // 0..JuneChorus::kNumModes-1 (the mode axis; appended LAST -- matches JuneChorus::Params order)
  JuneChorus::Params juneChorusParams() const {
    // ORDER MUST MATCH JuneChorus::Params exactly (positional):
    // {chorus1Enable, chorus2Enable, chorus1Rate, chorus2Rate,
    //  depth, c1Time, c2Time, c1Tone, c2Tone, feedback, width, c1Level, c2Level, mode}.
    return {juneChorusC1Enable, juneChorusC2Enable, juneChorusC1Rate, juneChorusC2Rate,
            juneChorusDepth, juneChorusC1Time, juneChorusC2Time, juneChorusC1Tone, juneChorusC2Tone,
            juneChorusFeedback, juneChorusWidth, juneChorusC1Level, juneChorusC2Level,
            juneChorusMode};
  }

  // JuneChorus per-mode output trim (the kBbdDelayModeTrimDb pattern): a level
  // parity band for the 2026-12 June Chorus mode wave. LAW: every entry is
  // EXACTLY 0.0f or a real trim <= -3.0 dB (no cosmetic/positive trims -- a
  // quiet mode is fixed by retuning the engine law); 0 dB entries are
  // load-bearing -- x * 1.0f is bit-identical, so in-band modes pass through
  // untouched (pinned by JuneChorusModeTest.ModeTrimTableIsSurgical).
  // MEASURED at the factory dials vs Standard (ModeLevelParityAtFactoryDials
  // printfs; mean-rectified/crest-corrected loudness for Grit/Throb);
  // entries are set from data, not taste.
  static constexpr float kJuneChorusModeTrimDb[JuneChorus::kNumModes] = {
      0.0f,   // kStandard -- the reference level (0 dB by definition)
      0.0f,   // kEnsemble -- measured +2.98 dB at factory dials (the forced
              //             second voice removes the anti-phase cancellation):
              //             inside the +-3 dB band, so NO trim (a trim entry
              //             must be exactly 0 or <= -3 dB -- the surgical law)
      -4.0f,  // kWide -- measured +3.91 dB (the boosted M/S side gain adds
              //         level; loud mode -> surgical trim, engine law untouched)
      0.0f,   // kWarped
      0.0f,   // kDoubler -- measured +1.69 dB at factory dials after the
              //            2026-12-14 static-double-track retune (the forced
              //            second voice adds body): inside the +-3 dB band,
              //            so NO trim (surgical law)
      0.0f,   // kThrob -- the bus pump's mean is normalized to 1.0 in the
              //         engine (kThrobMakeup), measured in-band at factory
              //         dials after the 2026-12-14 retune: no trim needed
      0.0f,   // kWarm -- the 2026-12-14 Grit->Warm replacement: measured
              //        -2.10 dB at factory dials (the warmth wet blend + the
              //        unit-gain write saturation shave a little level):
              //        inside the +-3 dB band, so NO trim (surgical law)
      0.0f,   // kDark -- the 2026-12-14 LoFi->Dark replacement: measured
              //        -1.95 dB at factory dials (the tone floors + fb damper;
              //        the old +5.22 dB quantiser-grid lift DIED with the
              //        mode): inside the +-3 dB band, so NO trim (surgical law)
      -3.0f,  // kSub -- measured +3.02 dB at factory dials after the
              //        2026-12-14 static-spread retune (the forced second
              //        voice adds body): surgical trim to the band edge
  };
  static constexpr double kJuneChorusTrimTauSec = 0.05;

  // Live trim gain: the bbdDelayModeTrimGain idiom (a 50 ms ramp,
  // snap-on-prepare in prepareChainBlock, per-block retarget from the
  // persisted mode). Snapped so a created/restored block starts at its own
  // mode's level; mode changes glide click-free through the ramp.
  juce::LinearSmoothedValue<float> juneChorusModeTrimGain{1.0f};

  // Apply the per-mode output trim right after juneChorus.process (Processor.cpp;
  // the processBbdDelayModeTrim pattern): at rest the gain is a hoisted
  // constant multiply; while the 50 ms ramp moves it, per-sample steps are
  // click-free (the TapeEcho ModeTrimGlideIsClickFree law).
  void processJuneChorusModeTrim(juce::AudioBuffer<float>& buffer, int numChannels,
                                 int numSamples) {
    const int mode = juce::jlimit(0, JuneChorus::kNumModes - 1, juneChorusMode);
    juneChorusModeTrimGain.setTargetValue(
        juce::Decibels::decibelsToGain(kJuneChorusModeTrimDb[mode]));
    float* const pL = buffer.getWritePointer(0);
    float* const pR = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;
    if (!juneChorusModeTrimGain.isSmoothing()) {
      const float g = juneChorusModeTrimGain.getNextValue();
      for (int i = 0; i < numSamples; ++i) {
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    } else {
      for (int i = 0; i < numSamples; ++i) {
        const float g = juneChorusModeTrimGain.getNextValue();
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    }
  }
  // BbdChorus (EffectKind::BbdChorus): the BBD Chorus effect block — a
  // 3-line port of the jpcima/ensemble-chorus DAFX-2010 bucket-brigade
  // chorus model (see effects/bbdchorus/BbdChorus.h). All params are
  // normalised 0..1 and passed straight through; the engine's setParams()
  // does the real-unit mapping (delay 4-100 ms, regen 0-0.5, stages/wave 5
  // detents, rates 0.01-2 / 2-10 Hz, AA 5-22 kHz, LPF 0.5-20 kHz, Q 0.05-1).
  // ORDER MUST MATCH BbdChorus::Params (positional).
  double bbdChorusMix = 0.5;       // 0..1 -> wet gain sqrt(mix) (0.5 = 0.707)
  // 0..1 -> delay line length. Default 0.12 (not 0.25): clock_rate =
  // stages/(2*delay), so a shorter delay raises the BBD clock rate (~16 kHz
  // vs ~12 kHz) which cuts the sample-and-hold grain (the "staticy" texture) in
  // half and tightens the 3-line spread toward a clean chorus rather than a lag.
  // RANGE LAW (improvement-wave item 4, verified against upstream
  // jpcima/ensemble-chorus @ 59baeb86b — bbd.tcc hz_rate_for_delay = stages/(2·
  // delay) and bbd.cc reads a full nstages-tick lap per sample, the SAME /2
  // convention as this port): the knob maps a DESIGN delay D from
  // nstages/44100 s up to min(nstages/3000, 100 ms); the audible line delay is
  // one read-lap ≈ 2×D. Actual ranges per Stages detent: 512: 23-200 ms;
  // 1024: 46-200; 2048: 93-200; 4096: 186-200 (travel collapses to ~14 ms);
  // 8192: 372->200 (inverted — both quirks are inherited upstream behavior,
  // documented not "fixed" per the item-4 evidence).
  double bbdChorusDelay = 0.12;    // 0..1 -> design delay (actual line delay ≈ 2×, see above)
  double bbdChorusRegen = 0.08;    // 0..1 -> BBD line regen 0..0.2 engine cap (line feedback; the stabilization deviation documented in BbdChorus.cpp applyParams)
  double bbdChorusStages = 0.25;   // 0..1 -> 5 detents 512/1024/2048/4096/8192 capacitor stages
  double bbdChorusWave = 0.0;      // 0..1 -> 5 detents Sine/Square/Saw/Ramp/Triangle LFO wave
  double bbdChorusSlowRate = 0.35; // 0..1 -> 0.01..2 Hz "chorus" clock LFO rate
  double bbdChorusFastRate = 0.3;  // 0..1 -> 2..10 Hz "vibrato" clock LFO rate
  double bbdChorusDepth = 0.5;     // 0..1 -> clock-mod depth range scale
  double bbdChorusDetune = 0.0;    // 0..1 -> per-LFO ensemble detune ±2%·r (redrawn 50-200 ms, slewed)
  // AA + output LPF defaults: AA was lowered (0.55 -> 0.40) to cut the BBD's
  // "staticy" S&H grain hiss; the output LPF was lowered with it (0.4 -> 0.3)
  // but 2026-12-14 RAISED it back to 0.40 per the user ruling -- at 0.3 the
  // 6.35 kHz LPF masked the AA knob almost entirely (measured AA-high/AA-low
  // HF ratio 1.10x), at 0.40 (8.3 kHz) the AA knob is clearly audible (4.29x)
  // while the top stays vintage-dark. The AA/LPF knobs on the face row 2 let
  // the user open them further if they want more air.
  double bbdChorusAA = 0.4;        // 0..1 -> AA cutoff 5k..22 kHz
  double bbdChorusLpfFreq = 0.4;   // 0..1 -> output LPF 500..20000 Hz
  double bbdChorusLpfQ = 0.65;     // 0..1 -> output LPF Q 0.05..1.0
  double bbdChorusWidth = 0.5;     // 0..1 -> M/S side gain on the WET (0=mono, 0.5=stock/unity, 1=extended)
  double bbdChorusClarity = 0.0;   // 0..1 -> wet grain-cleanup LPF 24k..6 kHz exponential (0=full grain, 1=clean); always live, Clean does not override it
  double bbdChorusClean = 1.0;     // 0/1 toggle (default ON) -> gain-stage down into the grain stage + make up after + shaper 0 + noise 0 (cleaner); Clarity stays independently live
  int bbdChorusMode = 0;           // 0..BbdChorus::kNumModes-1 (the mode axis; appended LAST -- matches BbdChorus::Params order)
  BbdChorus::Params bbdChorusParams() const {
    // ORDER MUST MATCH BbdChorus::Params exactly (positional):
    // {mix, delay, regen, stages, wave, slowRate, fastRate, depth, detune,
    //  aa, lpfFreq, lpfQ, width, clarity, clean, mode}.
    return {bbdChorusMix, bbdChorusDelay, bbdChorusRegen, bbdChorusStages,
            bbdChorusWave, bbdChorusSlowRate, bbdChorusFastRate, bbdChorusDepth,
            bbdChorusDetune, bbdChorusAA, bbdChorusLpfFreq, bbdChorusLpfQ,
            bbdChorusWidth, bbdChorusClarity, bbdChorusClean, bbdChorusMode};
  }
  // BbdChorus mode wave (2026-12): the per-mode output trim table -- the
  // JuneChorus/BbdDelay parity band for the wave. LAW: every entry is
  // EXACTLY 0.0f or a real trim <= -3.0 dB (no cosmetic/positive trims -- a
  // quiet mode is fixed by retuning the engine law); 0 dB entries are
  // load-bearing -- x * 1.0f is bit-identical, so in-band modes pass through
  // untouched (pinned by BbdChorusModeTest.ModeTrimTableIsSurgical).
  // MEASURED at the factory dials vs Standard (ModeLevelParityAtFactoryDials
  // printfs; mean-rectified/crest-corrected loudness for Grit/Throb);
  // entries are set from data, not taste.
  static constexpr float kBbdChorusModeTrimDb[BbdChorus::kNumModes] = {
      0.0f,   // kStandard -- the reference level (0 dB by definition)
      0.0f,   // kEnsemble -- measured -1.64 dB sine / +0.92 dB pluck at factory
              //             dials AFTER the +4.0 dB engine makeup
              //             (kEnsembleMakeup): inside the +-3 dB band, so NO
              //             trim (surgical law -- a quiet mode is fixed
              //             engine-side, never by a positive trim)
      0.0f,   // kWide -- measured +0.96 dB sine / +1.53 dB pluck: inside the
              //         +-3 dB band, so NO trim (the M/S side-gain add lifts
              //         the wet level only slightly at the wet-unity default)
      0.0f,   // kWarped -- measured -1.05 dB sine / -1.17 dB pluck: inside the
              //           +-3 dB band, so NO trim
      0.0f,   // kDoubler -- measured +2.22 dB sine / +2.08 dB pluck at factory
              //            dials AFTER the +3.5 dB engine makeup
              //            (kDoublerMakeup) + the {0,5,10}-stage static
              //            read-offset spacing (constructive -> adds body):
              //            inside the +-3 dB band, so NO trim (surgical law)
      0.0f,   // kThrob -- the bus pump's mean is normalized to unity in the
              //         engine (kThrobMakeup = 1/(1-depth/2)); measured
              //         -0.09 dB sine / +0.20 dB pluck: in-band, no trim
      0.0f,   // kGrit -- measured -1.91 dB sine / -2.18 dB pluck: inside the
              //         +-3 dB band, so NO trim (the write-path saturation +
              //         coarse wet stage colour without lifting the mean)
      0.0f,   // kLoFi -- measured -0.003 dB sine / -0.11 dB pluck: essentially
              //         unity, no trim
      0.0f,   // kChip -- measured +0.004 dB sine / +0.007 dB pluck: essentially
              //         unity, no trim
  };
  static constexpr double kBBdChorusTrimTauSec = 0.05;

  // Live trim gain: the juneChorusModeTrimGain idiom (a 50 ms ramp,
  // snap-on-prepare in prepareChainBlock, per-block retarget from the
  // persisted mode). Snapped so a created/restored block starts at its own
  // mode's level; mode changes glide click-free through the ramp.
  juce::LinearSmoothedValue<float> bbdChorusModeTrimGain{1.0f};

  // Apply the per-mode output trim right after bbdChorus.process (Processor.cpp;
  // the processJuneChorusModeTrim pattern): at rest the gain is a hoisted
  // constant multiply; while the 50 ms ramp moves it, per-sample steps are
  // click-free (the TapeEcho ModeTrimGlideIsClickFree law).
  void processBbdChorusModeTrim(juce::AudioBuffer<float>& buffer, int numChannels,
                                int numSamples) {
    const int mode = juce::jlimit(0, BbdChorus::kNumModes - 1, bbdChorusMode);
    bbdChorusModeTrimGain.setTargetValue(
        juce::Decibels::decibelsToGain(kBbdChorusModeTrimDb[mode]));
    float* const pL = buffer.getWritePointer(0);
    float* const pR = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;
    if (!bbdChorusModeTrimGain.isSmoothing()) {
      const float g = bbdChorusModeTrimGain.getNextValue();
      for (int i = 0; i < numSamples; ++i) {
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    } else {
      for (int i = 0; i < numSamples; ++i) {
        const float g = bbdChorusModeTrimGain.getNextValue();
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    }
  }
  // C-1 Chorus (EffectKind::C1Chorus): the 'C-1 Chorus' effect block -- a
  // classic 512-stage bucket-brigade chorus ensemble (see
  // effects/c1chorus/C1Chorus.h). All params normalised 0..1; the engine's
  // setParams() does the real-unit mapping (preamp drive, LFO rate 0.5-5 Hz
  // (Chorus family -- intensity scales rate AND depth together) / 0.5-8 Hz
  // (Vibrato family, the vibRate face), total delay 3-10 ms, stereo spread
  // dry-left/wet-right). The 2026-12 eight-mode wave: Chorus family
  // 0/2/3/4, Vibrato family 1/5/6/7 (C1Chorus::isVibratoFamily).
  // ORDER MUST MATCH C1Chorus::Params (positional).
  // NO per-mode trim table: the eight-mode wave's level-affecting modes
  // (Ensemble's second voice, Warped's summed second LFO) carry their own
  // MEASURED engine-side mix constants (kEnsembleVoiceGain / kWarpedMix,
  // C1Chorus.h) pinned to ±3 dB parity with mode 0 by
  // c1_chorus_tests.cpp's LevelParityEnsembleAndWarpedWithin3dB; the
  // vibrato-family dry-mute is the mode's CHARACTER (a dry gate, not a level
  // imbalance). Documented per the surgical-trim law.
  double c1ChorusLevel = 0.5;        // 0..1 -> preamp drive into the asym soft clip
  double c1ChorusIntensity = 0.5;    // 0..1 -> Chorus-family single-knob law: LFO rate 0.5..5 Hz AND depth together
  double c1ChorusVibDepth = 0.5;     // 0..1 -> Vibrato-family depth (delay-line swing)
  double c1ChorusVibRate = 0.5;      // 0..1 -> Vibrato-family LFO rate face 0.5..8 Hz
  double c1ChorusStereoSpread = 1.0; // 0..1 -> 1 = hard-panned dry-left/wet-right, 0 = summed dry+wet
  int c1ChorusMode = 0;              // 0..C1Chorus::kNumModes-1 (Chorus family 0/2/3/4, Vibrato family 1/5/6/7); appended LAST -- matches C1Chorus::Params order
  C1Chorus::Params c1ChorusParams() const {
    // ORDER MUST MATCH C1Chorus::Params exactly (positional):
    // {level, mode, intensity, vibDepth, vibRate, stereoSpread}. The
    // double->float / int->float narrowing is explicit per field.
    return {static_cast<float>(c1ChorusLevel),
            static_cast<float>(c1ChorusMode),
            static_cast<float>(c1ChorusIntensity),
            static_cast<float>(c1ChorusVibDepth),
            static_cast<float>(c1ChorusVibRate),
            static_cast<float>(c1ChorusStereoSpread)};
  }
  // Stress-8 (EffectKind::Stress8): the 'Stress-8' stereo compressor -- a
  // driven input stage into an always-on soft clipper, a level detector with
  // eight detector shapes, five dynamics laws, a soft-knee gain law (eight
  // ratios up to a brickwall), a tunable audio-path HPF, six saturation
  // colors and a three-band post EQ (see effects/stress8/Stress8DSP.h). All
  // params normalised 0..1 faces; the engine's setParams() does the real-unit
  // mapping (input trim -24..+24 dB, drive 0..+30 dB, threshold -40..0 dBFS,
  // attack 0.05..30 ms, release 50..3500 ms, HPF 20..500 Hz, makeup -24..+24
  // dB, EQ bands +/-12 dB). The stereo detector is linked by default (the
  // M/S detector shape is the per-side exception). Defaults are the 2026-12
  // input redesign's: the Input trim centres on 0 dB, the Gain drive inserts
  // at +14 dB (kS8GainDefaultFace -- loudness at defaults is deliberately not
  // pinned to unity). ORDER MUST MATCH Stress8DSP::Params (positional).
  double stress8InputGain = stress8::kS8GainDefaultFace;  // 0..1 -> drive 0..+30 dB (factory default +14 dB; the "Gain" knob)
  double stress8Threshold = 0.55;   // 0..1 -> threshold -40..0 dBFS (0.55 = -18 dBFS)
  double stress8Attack = 0.5;       // 0..1 -> attack 0.05..30 ms (log)
  double stress8Release = 0.5;      // 0..1 -> release 50..3500 ms (log)
  int stress8Ratio = 0;             // 0..Stress8DSP::kNumRatios-1 (1:1 .. NUKE)
  int stress8DetectorMode = 0;      // 0..Stress8DSP::kNumDetectorModes-1
  int stress8AudioMode = 0;         // 0..Stress8DSP::kNumAudioModes-1 (header COLOR axis)
  int stress8DynamicsMode = 0;      // 0..Stress8DSP::kNumDynamicsModes-1 (header DYNAMICS axis)
  double stress8Hpf = 0.0;          // 0..1 -> audio HPF: 0 = Off, (0..1] -> 20..500 Hz log
  double stress8OutputGain = 0.5;   // 0..1 -> makeup -24..+24 dB
  double stress8EqLowGain = 0.5;    // 0..1 -> low shelf -12..+12 dB
  double stress8EqLowFreq = 0.465;  // 0..1 -> 30..400 Hz log (~100 Hz)
  double stress8EqMidGain = 0.5;    // 0..1 -> mid peak -12..+12 dB
  double stress8EqMidFreq = 0.5;    // 0..1 -> 200..5000 Hz log (1 kHz)
  double stress8EqMidQ = 0.143;     // 0..1 -> 0.5..4.0 (~1.0)
  double stress8EqHighGain = 0.5;   // 0..1 -> high shelf -12..+12 dB
  double stress8EqHighFreq = 0.667; // 0..1 -> 2000..16000 Hz log (~8 kHz)
  // The input trim (the "Input" knob): applied FIRST, ahead of the drive --
  // append-only tail mirroring Stress8DSP::Params::inputTrim.
  double stress8InputTrim = stress8::kS8InputTrimDefaultFace;  // 0..1 -> trim -24..+24 dB (0.5 = 0 dB)
  // LEGACY state: the engine links the stereo detector by default (the Link
  // control left the product in the 2026-12 testing wave). The field stays so
  // older saved states load; nothing feeds it to the engine.
  double stress8StereoLink = 1.0;
  Stress8DSP::Params stress8Params() const {
    // ORDER MUST MATCH Stress8DSP::Params exactly (positional):
    // {inputGain, threshold, attack, release, ratio, detectorMode, audioMode,
    //  hpf, outputGain, eqLowGain, eqLowFreq, eqMidGain, eqMidFreq, eqMidQ,
    //  eqHighGain, eqHighFreq, inputTrim, dynamicsMode}.
    return {stress8InputGain, stress8Threshold, stress8Attack,
            stress8Release, stress8Ratio, stress8DetectorMode,
            stress8AudioMode, stress8Hpf, stress8OutputGain,
            stress8EqLowGain, stress8EqLowFreq, stress8EqMidGain,
            stress8EqMidFreq, stress8EqMidQ, stress8EqHighGain,
            stress8EqHighFreq, stress8InputTrim, stress8DynamicsMode};
  }
  // AmpSpring (EffectKind::AmpSpring): the 'Amp Spring' stereo spring
  // reverb -- a preamp drive stage feeding a spring-tank recirculation loop
  // (per-model tank cascades), with excitation, tension, decay, width,
  // ducking, mid, presence and output volume controls (see
  // effects/ampspring/AmpSpringDSP.h). All params normalised 0..1 faces;
  // the engine's setParams() does the real-unit mapping (drive 0..+24 dB,
  // HPF 20..800 Hz, LPF 300..18000 Hz, pre-delay 0..40 ms, volume +/-12 dB,
  // mid -12..+12 dB, presence 0..+6 dB). Defaults are the quiet/unity
  // operating point (the loudness regression test pins the RMS ratio). ORDER
  // MUST MATCH AmpSpringDSP::Params (positional).
  double ampSpringDrive = 0.5;        // 0..1 -> Dwell -24..+24 dB (0.5 = 0 dB clean; display name "Dwell", key kept for save-compat)
  double ampSpringHpf = 0.0;          // 0..1 -> preamp HPF: 0 = Off, (0..1] -> 20..800 Hz log
  double ampSpringLpf = 1.0;          // 0..1 -> preamp LPF: 1 = Off, [0..1) -> 300..18000 Hz log
  int ampSpringPreampType = ampspring::kASPreampTypeDefault;  // 0..AmpSpringDSP::kNumPreampTypes-1 (factory voice: Clean)
  double ampSpringPredelay = 0.0;     // 0..1 -> pre-delay 0..40 ms
  double ampSpringTension = 0.5;      // 0..1 -> spring tension 0..10 (loop length + brightness)
  double ampSpringDecay = 0.5;        // 0..1 -> tank decay 0..10 (the loop-damping control)
  double ampSpringExcitation = 0.35;  // 0..1 -> attack-excitation boost 0..10
  double ampSpringWidth = 1.0;        // 0..1 -> stereo width 0..10 (10 = widest)
  double ampSpringDucking = 0.0;      // 0..1 -> duck depth 0..100 % (Duck mode)
  double ampSpringMid = 0.5;          // 0..1 -> midrange bell -12..+12 dB (800 Hz; 0.5 = 0 dB)
  double ampSpringPresence = 0.0;     // 0..1 -> presence peak 0..+6 dB (2.8 kHz)
  double ampSpringVolume = 0.5;       // 0..1 -> output volume -12..+12 dB (0.5 = 0 dB)
  int ampSpringModel = ampspring::kASModelDefault; // 0..AmpSpringDSP::kNumModels-1 (tank model axis; factory: Surf)
  int ampSpringMixMode = 1;           // 0..AmpSpringDSP::kNumMixModes-1 (Pre / Verb / Duck)
  // The user MODULATOR (the mod wave; append-only tail): a slow drift/warble
  // LFO on the tank read. BOTH default OFF (rate 0 = frozen LFO, depth 0 = no
  // travel) so the factory sound is untouched (ModOffIsByteIdentical pins it).
  double ampSpringModRate = 0.0;      // 0..1 -> drift rate 0..8 Hz (face^2 skew; 0 = off)
  double ampSpringModDepth = 0.0;     // 0..1 -> drift travel 0..2 ms (linear; 0 = off)
  AmpSpringDSP::Params ampSpringParams() const {
    // ORDER MUST MATCH AmpSpringDSP::Params exactly (positional):
    // {drive, hpf, lpf, preampType, predelay, tension, decay, excitation,
    //  width, ducking, mid, presence, volume, model, mixMode, modRate,
    //  modDepth}.
    return {ampSpringDrive, ampSpringHpf, ampSpringLpf, ampSpringPreampType,
            ampSpringPredelay, ampSpringTension, ampSpringDecay,
            ampSpringExcitation, ampSpringWidth, ampSpringDucking,
            ampSpringMid, ampSpringPresence, ampSpringVolume, ampSpringModel,
            ampSpringMixMode, ampSpringModRate, ampSpringModDepth};
  }
  // EpTape (EffectKind::EpTape): the 'EP Tape' stereo tape echo (see
  // effects/eptape/EpTapeDSP.h) -- a preamp drive stage feeding a
  // variable-speed tape delay line with feedback/sustain, a sound-on-sound
  // second loop, varispeed wobble, tape-age brightness loss, an echo-tone
  // shelf pair and a hum/noise bed. All params normalised 0..1 faces; the
  // engine's setParams() does the real-unit mapping (delay 10..1500 ms,
  // sustain 0..10, record 0..1, echo volume 0..1, tone shelves +/-15 dB,
  // varispeed 3..15 IPS, in/out +/-48 dB). Defaults are the quiet/unity
  // operating point (270 ms, sustain 0, record -3 dB, 6.2 IPS). ORDER MUST
  // MATCH EpTapeDSP::Params (positional).
  // HOUSE RULE: these defaults MUST stay equal to the EpTapeDSP.h defaults.
  double epTapeDelay = eptape::kEpDelayDefaultFace;         // 0..1 -> echo delay 10..1500 ms (270 ms factory)
  double epTapeSustain = eptape::kEpSustainDefaultFace;     // 0..1 -> sustain 0..10 (self-oscillates near 5)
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
  double epTapeMix = eptape::kEpMixDefaultFace;             // 0..1 -> engine wet/dry mix 0..100 %
  int epTapeMode = eptape::kEpModeDefault;                  // 0..EpTapeDSP::kNumModes-1 (Echo / Off / SoundOnSound + the character voicings; APPEND-only)
  int epTapePreampType = eptape::kEpPreampTypeDefault;      // 0..EpTapeDSP::kNumPreampTypes-1 (Early / Late / FET / Tube / Clean / Grit / Modern / Fat / Air; APPEND-only)
  double epTapeMid = eptape::kEpMidDefaultFace;             // 0..1 -> echo tone mid bell -12..+12 dB (0.5 = 0 dB flat)
  double epTapeWow = eptape::kEpWowDefaultFace;             // 0..1 -> wow depth scale 0..100 % (1.0 = the full wear wobble law)
  double epTapeFlutter = eptape::kEpFlutterDefaultFace;     // 0..1 -> read-path flutter depth 0..100 % (0.25 = subtle factory shimmer)
  // The playback-head routing toggles (the TapeEcho head precedent; APPEND-only
  // after flutter -- the save contract). Pure 0/1 routing: H1 = the base
  // delay law, H2 = 1.9x, H3 = 2.75x (the eptape::kEpHeadMult law); the
  // active heads' reads sum NORMALIZED by the active-head count (the
  // head-count loop-gain law -- the shared feedback path stays calibrated
  // at any head count). Defaults H1 on / H2+H3 off keep the pre-heads
  // rendering bit-identical.
  double epTapeHead1 = eptape::kEpHead1Default;       // 0/1: playback head 1 (1x the base time) into the sum
  double epTapeHead2 = eptape::kEpHead2Default;       // 0/1: playback head 2 (1.9x the base time) into the sum
  double epTapeHead3 = eptape::kEpHead3Default;       // 0/1: playback head 3 (2.75x the base time) into the sum
  EpTapeDSP::Params epTapeParams() const {
    // ORDER MUST MATCH EpTapeDSP::Params exactly (positional):
    // {delay, sustain, record, volume, bass, treble, varispeed, noise,
    //  ducking, age, inGain, outGain, mix, mode, preampType, mid, wow,
    //  flutter, head1, head2, head3} (the head wave APPENDED the three
    //  routing toggles after flutter -- the save contract is append-only).
    return {epTapeDelay, epTapeSustain, epTapeRecord, epTapeVolume,
            epTapeBass, epTapeTreble, epTapeVarispeed, epTapeNoise,
            epTapeDucking, epTapeAge, epTapeInGain, epTapeOutGain,
            epTapeMix, epTapeMode, epTapePreampType,
            epTapeMid, epTapeWow, epTapeFlutter,
            epTapeHead1, epTapeHead2, epTapeHead3};
  }
  // RackDelay (EffectKind::RackDelay): the 80s studio rack delay (see
  // RackDelay.h). A continuous 10..1500 ms time plus feedback, drive, HP/Dark
  // tonal pair and 8/12/16-bit A/D depth. 100% wet send/parallel, no dry path.
  // ORDER MUST MATCH RackDelay::Params (positional).
  // HOUSE RULE: these defaults MUST stay equal to the RackDelay::Params
  // defaults (RackDelay.h) -- a fresh block is armed by RackDelay::prepare()
  // with the ENGINE defaults before any ChainBlock push (UniMod precedent,
  // ProcessorChain.cpp). The Vint latch's re-seed set (rate48/bits/high --
  // noise is NOT in the set, 2026-12 user design ruling: solely a user-dialled
  // control) is part of the default set too: vint = 1 boots the block fully in
  // the vintage preset, so the engine latch is a no-op at boot and the UI knobs
  // already show what the DSP runs.
  double rackDelayTime = 260.0 / 1490.0; // 0..1 -> 10..1500 ms (default = 270 ms)
  double rackDelayLevel1 = 1.0;        // 0..1 -> the FIRST tap's level (1 = 100%; 0 = silent / tap 1 off)
  double rackDelayFeedback = 0.30;     // 0..1 -> feedback gain 0..0.95 (0 = single repeat; default 0.30 = gentle tail)
  double rackDelayDrive = 0.0;         // 0..1 -> +0..+12 dB input gain
  double rackDelayHigh = 1.0 / 3.0;    // 0..1 -> HP cutoff 20..200 Hz (=80 Hz vintage floor, the Vint latch set)
  double rackDelayDark = 0.7;          // 0..1 -> LP cutoff 2000..12000 Hz (=9 kHz)
  double rackDelayBits = 1.0;          // 0..3 detent -> 8/12/16/24-bit (1 = 12-bit, the Vint latch set)
  double rackDelayWidth = 0.5;        // 0..1 stereo WIDTH of the wet (M/S fold; 0 = mono, 0.5 = native, 1 = extended)
  double rackDelayTime2 = 503.0 / 1490.0; // 0..1 -> 10..1500 ms, the SECOND tap's time (default = 513 ms; old 304 ms x the 160->270 ratio 1.6875)
  double rackDelayLevel2 = 1.0;        // 0..1 -> the SECOND tap's level (default 100%; T2 is OFF by default so sonically inert until enabled)
  double rackDelayTap1 = 1.0;          // 0/1: Tap 1 enable button (1 = on; 0 = output silenced)
  double rackDelayTap2 = 0.0;          // 0/1: Tap 2 enable button (0 = gated, default; 1 = on at level2)
  double rackDelayTime3 = 733.0 / 1490.0; // 0..1 -> 10..1500 ms, the THIRD tap's time (default = 743 ms; old 440 ms x 1.6875 = 742.5, rounded up)
  double rackDelayLevel3 = 1.0;        // 0..1 -> the THIRD tap's level (default 100%; T3 is OFF by default so sonically inert until enabled)
  double rackDelayTap3 = 0.0;          // 0/1: Tap 3 enable button (0 = gated, default; 1 = on at level3)
  double rackDelayTime2x = 0.0;        // 0/1: the 2x button (1 = double the delay time, 10-1500 -> 20-3000 ms)
  double rackDelayRate48 = 0.0;        // 0/1: the 24k/48k button (0 = 24 kHz vintage default, the Vint latch set; 1 = 48 kHz hi-fi)
  double rackDelayModRate = 0.05;      // Hz: LFO wobble speed (0.01..1.0)
  double rackDelayModDepth = 0.05;     // 0..1: LFO wobble depth (0 = OFF, bit-identical; default 0.05 = a barely-there wobble)
  double rackDelayNoise = 0.0;         // 0..1: dither noise (0 = OFF, generates nothing; 1 = pure TPDF, bit-identical)
  double rackDelayVint = 1.0;          // 0/1: the Vint latch (1 = 24k/12-bit/80 Hz vintage floor, the factory default; 0 = 48k/24-bit/clean/20 Hz hi-fi)
  // 0/1: the PP (ping-pong) toggle -- the hard-L/R bounce routing of the wet
  // (the summed taps' mid routes hard L/R once per longest-active-tap period,
  // equal-power crossfaded click-free; the static crosstalk law is REPLACED
  // while PP is on -- the 2026-12 topology fix: the old L/R-swap law was a
  // no-op on the dual-mono material the default chain fold produces). On a
  // MONO lane PP runs the mono law instead (the user decision m00106):
  // alternate-repeat polarity inversion folded through the feedback -- the
  // classic mono ping-pong feel (see RackDelay.h's pingPong comment).
  // Default 0: the boot path with PP off is bit-identical to the pre-PP
  // engine.
  double rackDelayPingPong = 0.0;
  // 0..8: the mode wave axis (RackDelay::Mode; APPEND-ONLY save contract --
  // the ints never move, the names are pinned by rack_delay_tests). Default
  // 0 = kStandard, the bit-identical original law. The Smooth entry preset
  // (vint=0/rate48=1/bits=3/high=0) fires ONLY on a live transition INTO
  // mode 1: the ProcessorChain setter mirrors it onto the fidelity fields
  // above before the engine push (the Vint latch branch is the same mirror).
  int rackDelayMode = 0;
  RackDelay::Params rackDelayParams() const {
    // ORDER MUST MATCH RackDelay::Params exactly (positional):
    // {time, level1, feedback, drive, high, dark, bits, width, time2,
    //  level2, tap1, tap2, time3, level3, tap3, time2x, rate48, modRate,
    //  modDepth, noise, vint, pingPong, mode}.
    return {rackDelayTime, rackDelayLevel1, rackDelayFeedback, rackDelayDrive,
            rackDelayHigh, rackDelayDark, rackDelayBits, rackDelayWidth,
            rackDelayTime2, rackDelayLevel2, rackDelayTap1, rackDelayTap2,
            rackDelayTime3, rackDelayLevel3, rackDelayTap3,
            rackDelayTime2x, rackDelayRate48, rackDelayModRate, rackDelayModDepth,
            rackDelayNoise, rackDelayVint,
            static_cast<int>(rackDelayPingPong), rackDelayMode};
  }

  // RackDelay mode-wave level parity (the OceanReverb kOceanModeTrimDb
  // pattern, the M6a house rule): the wrapper-side per-mode output trim.
  // The ENGINE renders stay bit-identical (the pinned golden digests never
  // see the trim -- Processor.cpp applies this post-engine / pre-mix).
  // Measurement (RackDelayModeTest.ModeLevelParityAtFactoryDials -- factory
  // dials, the deterministic 0x5EED1234 noise stimulus, 1 s, engine-level
  // RMS; every entry re-measured on the same pass, post entry-seed + BBD/Grit
  // tuning waves + the crunch-amplify / tape-presence pass + the grit pass):
  //   Standard -19.93 dBFS (the reference, 0 dB by definition)
  //   Smooth   -17.96 (+1.97)   Drift  -19.01 (+0.92)   Tape   -19.95 (-0.02)
  //   BBD      -20.41 (-0.48)   Doubler -16.53 (+3.40)  FET    -15.97 (+3.96)
  //   Opto     -17.74 (+2.19)   Grit -14.22 (+5.71 -- the kCrunchDriveMakeup
  //                              x2 drive law + the fold-band grit chain; the
  //                              fold band caps the line, so the grit pass
  //                              cost ~0.6 dB of level)
  // Doubler, FET and Grit exceed the +/-3 dB parity band, so those three
  // carry trims (-3.5 / -4.0 / -6.5 dB); every other entry is 0 BY DESIGN and
  // load-bearing: 0 dB is exactly 1.0f, and x * 1.0f is bit-identical, so the
  // in-band modes pass through untouched (pinned by
  // RackDelayModeTest.ModeTrimTableIsSurgical).
  static constexpr float kRackDelayModeTrimDb[RackDelay::kNumModes] = {
      0.0f,    // kStandard -- the reference level (0 dB by definition)
      0.0f,    // kSmooth   -- +1.97 dB measured: inside the band
      0.0f,    // kDrift    -- +0.92 dB measured: inside the band
      0.0f,    // kTape     -- -0.02 dB measured: inside the band
      0.0f,    // kBbd      -- -0.48 dB measured: inside the band (the floor +
              // makeup pump law moved the factory RMS only -0.55 -> -0.48)
      -3.5f,   // kDoubler  -- raw +3.40 dB over Standard; -3.5 lands it at
              // -0.10 ~= the reference
      -4.0f,   // kFet      -- raw +3.96 dB; -4.0 lands it at -0.04
      0.0f,    // kOpto     -- +2.19 dB measured: inside the band
      -6.5f,   // kCrunch   -- raw -14.22 dBFS = +5.71 over Standard at
              // the factory dials (the grit pass); -6.5 lands it at -20.72
              // (-0.79, inside the band -- no retune needed)
  };
  static constexpr double kRackDelayTrimTauSec = 0.05;

  // Live trim gain: the oceanModeTrimGain idiom (a 50 ms ramp, snap-on-
  // prepare in prepareChainBlock, per-block retarget from the persisted
  // mode; JUCE's setTargetValue early-outs when unchanged, so per-block
  // retargeting is free). Snapped so a created/restored block starts at its
  // own mode's level; mode changes glide click-free through the ramp.
  juce::LinearSmoothedValue<float> rackDelayModeTrimGain{1.0f};

  // Apply the per-mode output trim to the block's wet buffer. Processor.cpp
  // calls this right after rackDelay.process (the processOceanModeTrim
  // pattern): at rest the gain is a hoisted constant multiply; while the
  // 50 ms ramp moves it, per-sample steps (click-free -- the OceanReverb
  // ModeTrimGlideIsClickFree law).
  void processRackDelayModeTrim(juce::AudioBuffer<float>& buffer, int numChannels,
                                int numSamples) {
    const int mode = juce::jlimit(0, RackDelay::kNumModes - 1, rackDelayMode);
    rackDelayModeTrimGain.setTargetValue(
        juce::Decibels::decibelsToGain(kRackDelayModeTrimDb[mode]));
    float* const pL = buffer.getWritePointer(0);
    float* const pR = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;
    if (!rackDelayModeTrimGain.isSmoothing()) {
      const float g = rackDelayModeTrimGain.getNextValue();
      for (int i = 0; i < numSamples; ++i) {
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    } else {
      for (int i = 0; i < numSamples; ++i) {
        const float g = rackDelayModeTrimGain.getNextValue();
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    }
  }
  // TapeEcho per-mode output trim (the kRackDelayModeTrimDb pattern): a level
  // parity band for the 2026-12 mode wave. LAW: every entry is EXACTLY 0.0f
  // or a real trim <= -3.0 dB (no cosmetic/positive trims); 0 dB entries are
  // load-bearing -- x * 1.0f is bit-identical, so in-band modes pass through
  // untouched (pinned by TapeEchoModeTest.ModeTrimTableIsSurgical).
  static constexpr float kTapeEchoModeTrimDb[TapeEcho::kNumModes] = {
      0.0f,    // kStandard -- the reference level (0 dB by definition)
      0.0f,    // kWarped   -- measured -0.45 dB over Standard: inside the band
      // Doubler measures +0.41 dB raw at the factory dials after the T1 head
      // auto-set removal (the +4.08 dB of the pre-tuning wave was the seed,
      // not the law): inside the band, no trim.
      0.0f,    // kDoubler
      // Dirty measures -1.91 dB raw (the driven record path compresses the
      // return): inside the band thanks to kDirtyRecDrive = 1.5 (the brief's
      // 2.0 landed -3.85 dB out of band and the no-positive-trim law cannot
      // lift a quiet mode).
      0.0f,    // kDirty
      // Chrome measures +3.70 dB raw (the chrome-knee record saturation lifts
      // the loop level): a real trim lands it -0.30 dB under Standard.
      -4.0f,   // kChrome
      0.0f,    // kSpliced  -- measured +0.31 dB: inside the band
      0.0f,    // kPump     -- measured -0.09 dB: inside the band
      0.0f,    // kClean    -- measured +0.61 dB: inside the band (T4)
      // Warm measures -2.67 dB raw (the record warmth LPF + grain dull the
      // return): inside the band, no trim.
      0.0f,    // kWarm
  };
  static constexpr double kTapeEchoTrimTauSec = 0.05;

  // Live trim gain: the rackDelayModeTrimGain idiom (50 ms ramp,
  // snap-on-prepare in prepareChainBlock, per-block retarget from the
  // persisted mode).
  juce::LinearSmoothedValue<float> tapeEchoModeTrimGain{1.0f};

  // Apply the per-mode output trim right after tapeEcho.process (Processor.cpp).
  void processTapeEchoModeTrim(juce::AudioBuffer<float>& buffer, int numChannels,
                               int numSamples) {
    const int mode = juce::jlimit(0, TapeEcho::kNumModes - 1, tapeEchoMode);
    tapeEchoModeTrimGain.setTargetValue(
        juce::Decibels::decibelsToGain(kTapeEchoModeTrimDb[mode]));
    float* const pL = buffer.getWritePointer(0);
    float* const pR = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;
    if (!tapeEchoModeTrimGain.isSmoothing()) {
      const float g = tapeEchoModeTrimGain.getNextValue();
      for (int i = 0; i < numSamples; ++i) {
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    } else {
      for (int i = 0; i < numSamples; ++i) {
        const float g = tapeEchoModeTrimGain.getNextValue();
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    }
  }
  // RackReverb (EffectKind::RackReverb): the 80s studio-rack reverb (see
  // effects/rackreverb/RackReverb.h). The 21-mode selector is a preset LOADER:
  // switching it re-seeds the nine continuous fields (decay/damp/pre/diffuse/
  // early/late/size/dark/hp); the character controls (bits/noise/drive/width/
  // rate48/mod/vint) keep bit-identity defaults. Defaults = the mode-5 (Hall)
  // preset values (audit B2: lastMode_ now starts at -1 so the first
  // setParams actually loads the Hall preset, and these literals match
  // presetForMode(5) exactly -- five fields previously drifted from it).
  int rackReverbMode = 5;       // 0..20 (RackReverb::kNumModes); default = Hall
  double rackReverbDecay = 0.7571;      // 0..1 -> feedback 0.25..0.95 (Hall: 0.78)
  double rackReverbDamp = 0.5;   // 0..1 -> hfDampHz 5000..10000 (Hall: 7500)
  double rackReverbPre = 0.3125;        // 0..1 -> preDelayMs 0..80 (Hall: 25)
  double rackReverbDiffuse = 0.55;    // 0..1 -> allpassFeedback 0.50..0.90 (Hall: 0.72)
  double rackReverbEarly = 0.22;             // 0..1 -> earlyLevel (Hall: 0.22)
  double rackReverbLate = 0.2;              // 0..1 -> lateLevel (Hall: 0.20)
  double rackReverbSize = 0.3714;        // 0..1 -> baseDelayMs 5..40 + numCombs 4..12 (Hall: 18 ms / 10)
  double rackReverbBits = 3.0;               // 0..3 detent -> 8/12/16/24-bit (3 = 24-bit hi-fi default)
  double rackReverbNoise = 0.0;              // 0..1 dither floor, 0 = OFF, generates nothing (default), 1 = full TPDF
  double rackReverbDark = 0.16667;         // 0..1 -> out LP 6..12 kHz (Hall: 0.16667 = 7.0 kHz)
  double rackReverbHp = 0.15;               // 0..1 -> out HP 20..500 Hz (Hall preset: 92 Hz)
  double rackReverbDrive = 0.0;              // 0..1 -> +0..+12 dB
  double rackReverbWidth = 0.5;              // 0..1 M/S fold (0 = mono, 0.5 = native stereo, 1 = extended)
  double rackReverbRate48 = 1.0;             // 0/1 -> 24k/48k internal (1 = 48 kHz hi-fi default)
  double rackReverbModRate = 0.05;           // 0.01..1.0 Hz (real-unit)
  double rackReverbModDepth = 0.0;           // 0..1, 0 = off (stock)
  double rackReverbVint = 0.0;               // 0/1: the Vint latch (1 = 24k/12-bit/80 Hz vintage floor, 0 = 48k/24-bit/clean/20 Hz hi-fi)
  double rackReverbFreeze = 0.0;             // 0/1: the Freeze latch (Wave D; transient -- NOT serialized state, released by rate/Vint flips and reset(); a state restore lands live). Param plumbing only; no UI surface yet.
  RackReverb::Params rackReverbParams() const {
    // ORDER MUST MATCH RackReverb::Params exactly (positional):
    // {mode, decay, damp, pre, diffuse, early, late, size, dark, hp, bits,
    //  noise, drive, width, rate48, modRate, modDepth, vint, frozen}.
    return {rackReverbMode, rackReverbDecay, rackReverbDamp, rackReverbPre,
            rackReverbDiffuse, rackReverbEarly, rackReverbLate, rackReverbSize,
            rackReverbDark, rackReverbHp, rackReverbBits, rackReverbNoise,
            rackReverbDrive, rackReverbWidth, rackReverbRate48,
            rackReverbModRate, rackReverbModDepth, rackReverbVint,
            rackReverbFreeze};
  }
  double chorusRateHz = 0.8;    // 0.05..5 Hz (LFO speed)
  double chorusDepthMs = 1.5;   // 0..5 ms (modulation depth)
  double chorusSpread = 1.0;    // 0..1 (stereo spread / LFO phase offset)
  double chorusTone = 0.5;      // REAL dB: -18 (dark) .. 0 (flat) .. +18 (bright); fresh 0.5 dB ~ flat
  int chorusWave = 0;           // LFO shape: 0=sine, 1=triangle, 2=saw, 3=saw (down), 4=square
  double delayBpm = 120.0;      // sync-mode tempo (BPM), 60..240
  int delaySubdivision = 6;     // Quarter (index into Delay::kSubdivisionFraction)
  bool delaySynced = false;     // Time knob in note mode (delayTimeMs = noteDurationMs)
  double tremoloRateHz = 5.0;   // 0.1..10 Hz (LFO rate)
  double tremoloDepth = 0.5;    // 0..1 (modulation depth)
  int tremoloWave = 0;          // LFO shape: 0=sine, 1=triangle, 2=saw, 3=saw (down), 4=square
  double tremoloTone = 0.0;     // REAL dB: -18 (dark) .. 0 (flat) .. +18 (bright), like the Chorus tone
  double tremoloSpread = 0.0;   // 0 = L/R in phase (mono pulse), 1 = 180 deg offset (auto-pan)
  // Amp Tremolo (EffectKind::AmpTremolo): vintage amp tremolo, 3 styles (see
  // AmpTremolo.h). Real units: rate Hz, depth 0..1, makeup gain dB.
  int ampTremoloStyle = 0;       // 0 = Optical (Blackface), 1 = Bias (Tweed), 2 = Harmonic (Brownface)
  double ampTremoloRateHz = 4.0; // 0.5..12 Hz (LFO rate; the UI knob skews it)
  double ampTremoloDepth = 0.5;  // 0..1 (0 = exact pass-through)
  double ampTremoloGainDb = 0.0; // -24..+24 dB output makeup (In/Out window)
  AmpTremolo::Params ampTremoloParams() const {
    // ORDER MUST MATCH AmpTremolo::Params exactly (positional):
    // {style, rateHz, depth, outputGainDb}.
    return {ampTremoloStyle, ampTremoloRateHz, ampTremoloDepth, ampTremoloGainDb};
  }
  // Wave (EffectKind::Wave): test-tone generator (see Wave.h). Source block:
  // replaces the buffer with a 440 Hz tone of the selected shape.
  double waveLevel = 0.25;      // 0..1 output level (-12 dBFS audition level; 0.5 was -6 dBFS and read as "really loud")
  int waveShape = 0;            // 0=sine, 1=triangle, 2=saw up, 3=saw down, 4=square
  int waveMode = 1;             // 0=constant, 1=burst (the new default)
  double waveBurstRate = 2.0;   // 0.5..10 Hz (how often a burst fires)
  double waveBurstMs = 200.0;   // 50..1000 ms (how long each burst lasts)
  // Volume (EffectKind::Volume): single-knob output gain, ±24 dB (see
  // Volume.h). Normalised 0..1, 0.5 = 0 dB (scales::gainDb()).
  double volume = 0.5;
  // Compressor (EffectKind::Compressor): the block's In/Out/Mix wrap it; these
  // are the compressor-specific settings (see Compressor.h).
  double compRatio = 4.0;       // 1..20
  double compAttackMs = 10.0;   // 0.1..500 ms
  double compReleaseMs = 150.0; // 20..2000 ms
  double compToneDb = 0.0;      // -12..+12 (treble shelf dB, 0 = flat)
  double compScHpHz = 100.0;    // 20..8000 Hz (side-chain high-pass)
  double compThresholdDb = -18.0; // -48..+6 dBFS (where GR starts; default = all modes)
  int compMode = 0;             // 0=VCA,1=Tube-STA,2=Opto,3=FET,4=Vari-Mu
  int compType = 0;             // per-mode TYPE (sub-model within the mode; 0 =
                                // the mode's own engine today -- see Compressor
                                // ::numTypes; engine clamps)
  bool compMbc = false;        // PUNCH: 50/50 parallel-blend (default off)
  double compClip = 1.0;       // CLIP [0..2]: 1 (noon) = that mode's normal breakup (modes 1-4)
  double compKnee = 6.0;       // KNEE [1..11] dB: VCA soft-knee width; 6 = the classic
  // FET Compressor (EffectKind::FetCompressor): a FET feedback
  // compressor (see FetCompressor.h).
  // All params stored 0..1 (detent scales quantise internally); the engine
  // derives the real units (ratio, ms, Hz, dB) itself. In/Out/Mix are the
  // block-level gains (the circuit's Input / MakeUp stage); the block is
  // inline (Mix starts at 100% wet). Zero host latency.
  double fetRatio = 0.2;           // 0..1, 6 detents: 1:1, 4:1, 8:1, 12:1, 20:1, All (default 4:1)
  double fetThreshold = 4.0/9.0;   // 0..1 -> -48..+6 dB (default 4:1 baseline -24)
  double fetAttack = 4.0 / 6.0;    // 0..1, 7 detents, default position 5
  double fetRelease = 3.0 / 6.0;   // 0..1, 7 detents, default position 4
  double fetSag = 0.0;        // 0..1 -> 0..+10 ms detector delay (0 = direct)
  double fetScHp = 0.393;          // 0..1 -> 20 Hz..1.2 kHz SC high-pass (log)
  double fetScLp = 1.0;            // 0..1 -> 3 kHz..20 kHz SC low-pass (log)
  double fetBody = 0.5;            // 0..1 -> -8..+8 dB low shelf @180 Hz (0.5 = 0 dB)
  double fetMid = 0.5;             // 0..1 -> -8..+8 dB peaking bell @850 Hz Q0.85 (0.5 = 0 dB)
  double fetPresence = 0.5;        // 0..1 -> -8..+8 dB high shelf @3.2 kHz (0.5 = 0 dB)
  double fetSat = 0.5;             // 0..1 -> -12..+12 dB saturation drive (0.5 = normal)
  double fetDetect = 0.0;          // 0..1, 5 detents: the DETECT knob (Linked/Dual/Reversed/Mid/Side; snaps to k/4 via scales::fetDetect)
  // The three-axis contract: fetMode is the CIRCUIT axis (FetCompressor::
  // circuitModeName order: 0 Classic .. 7 Smooth; pushed to the engine via
  // setCircuitMode at every contact site), fetDetect the DETECT knob (rides
  // fetCompressorParams()), fetPreset the factory-preset label
  // (FetCompressor::presetName; the UI pushes the Preset11 values
  // separately). All three are INDEPENDENT of the eleven knobs above.
  // Save contract: the numbers are never renumbered.
  int fetMode = 0;
  int fetPreset = 0;
  /** Mirror the FET Compressor block's controls into the engine in one call.
      ORDER MUST MATCH the FetCompressor::Params aggregate (positional). */
  FetCompressor::Params fetCompressorParams() const {
    FetCompressor::Params p{fetRatio, fetThreshold, fetAttack, fetRelease, fetSag,
                            fetScHp, fetScLp, fetBody, fetMid, fetPresence, fetSat};
    // The DETECT axis rides the builder (NOT the positional aggregate --
    // Params' hidden tail keeps its NSDMI for scBand/scBandGain).
    p.detect = fetDetect;
    return p;
  }
  /** Push the whole FET block state (params + circuit mode) into the engine.
      Every engine-contact site calls THIS -- setCircuitMode is a no-op when
      the mode is unchanged, so the knob drags never re-seed. (Non-const: the
      engine's setters mutate.) */
  void pushFetCompressor() {
    fetCompressor.setParams(fetCompressorParams());
    fetCompressor.setCircuitMode(fetMode);
  }
  // Reverb (EffectKind::Reverb): 8-knob digital comb bank (see Reverb.h).
  // reverbDry — a DRY-path gain on the reverb block (ALL modes):
  // 0.5 = 0 dB (unity), the -24..+24 dB face. Applied to the DRY term of the
  // Mix crossfade only (the wet/reverb path is untouched); the anchor law is
  // `reverbDry 0.5 == bit-identical to no Dry knob` (same class as Digital
  // Density 0 / Mod 0 in Reverb.h). Mirrors convDry exactly in semantics;
  // kept as a separate field so the convolution block never touches it.
  double reverbDry = 0.5;       // 0..1 stored; reverb DRY-path level, 0.5 = 0 dB
  double reverbDecayMs = 1200.0; // 50..3000 ms (tail length)
  double reverbPreMs = 0.0;      // 0..60 ms (pre-delay)
  double reverbTone = 0.4;       // 0..1 (0 bright, 1 dark; low-pass on feedback)
  double reverbSize = 0.6;       // 0..1 (scales all delay times)
  double reverbWidth = 1.0;       // 0..1 (stereo width, 0 mono, 1 wide)
  // Reverb mode (0 Plate, 1 Spring, 2 Room, 3 Chamber, 4 Hall, 5 Digital) +
  // the 12 per-mode signatures (2/mode, normalised 0..1). Only the active
  // mode's two sigs are live; `Springs` stores the normalised 1..6 count
  // (default 3 = 0.4). (Reverb::Params; plugin/docs/reverb-modes.md.)
  int reverbMode = 0;
  double reverbDensity = 0.0;
  double reverbMod = 0.0;
  // reverbSharedMod (R2, 2026-10-14) — the SHARED Mod knob (depth 0..1, 0 =
  // off / bit-identical to today, 1 = full), live on ALL six reverb modes:
  // a slow post-mix LFO swell (see Reverb.h processSharedModSmear). Distinct
  // from reverbMod above (Digital's read-tap waver depth) — a separate
  // mechanism, see DESIGN DECISION in docs/tickets/reverb-dry-mod-width-swing.md.
  double reverbSharedMod = 0.0;
  // reverbWave (R2) — the Mod LFO shape (0 = Sine bit-exact anchor, 1 Triangle,
  // 2 Saw-up, 3 Saw-down, 4 Square — the same 5-detent law as chorus/tremolo).
  // Drives BOTH the shared Mod smear (all modes) and Digital's read-tap waver
  // (the existing `mod` field still sets its depth; `wave` sets its shape).
  int reverbWave = 0;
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
  double reverbLoCut = 0.0;  // T-DAT-001: PLT LoCut (0 = bit-exact pass)
  // Per-mode TYPE (sub-model within a mode; see Reverb.h + reverb-modes.md).
  // One field per mode = the choice is remembered per mode (the 12-sig
  // precedent). 0 = the mode's modeled/first type (the only one today).
  int reverbType0 = 0, reverbType1 = 0, reverbType2 = 0;
  int reverbType3 = 0, reverbType4 = 0, reverbType5 = 0;
  // ORDER MUST MATCH the Reverb::Params aggregate (positional): the five shared
  // knobs, then mode, then the 12 sigs (2/mode), then the 6 per-mode types
  // (type[0..5] is an aggregate array member -- the six values fill it).
  // R2 (2026-10-14): the two SHARED fields (sharedMod, wave) sit right after
  // the Digital `mod` sig — matching the Reverb::Params append order — to
  // preserve every positional-init site (there are no brace-initializers in
  // the codebase; everything is member-wise assignment, but keep the order
  // matching anyway for any future aggregate uses).
  Reverb::Params reverbParams() const {
    // NOTE: positional aggregate — the order MUST match Reverb::Params member
    // order exactly (sharedMod/wave are declared AFTER type[6]; an earlier
    // draft of this list sat them after reverbMod and silently miswired the
    // 12 sigs — fixed 2026-10-14).
    return {reverbDecayMs, reverbPreMs, reverbTone, reverbSize, reverbWidth,
            reverbMode, reverbDensity, reverbMod, reverbSprings, reverbSag,
            reverbBright, reverbBloom, reverbEarly, reverbAir, reverbVolley,
            reverbBass, reverbBuild, reverbSpace,
            reverbType0, reverbType1, reverbType2, reverbType3, reverbType4, reverbType5,
            reverbSharedMod, reverbWave, reverbLoCut};
  }
  // SpringReverb (EffectKind::SpringReverb): the mechanical spring-tank
  // reverb (see SpringReverb.h). All params normalised 0..1; the engine
  // derives the human units (delay samples, Hz, semitones, counts) itself, so
  // the stored value never escapes the 0..1 clamp (round-trip gate).
  // ORDER MUST MATCH SpringReverb::Params (positional).
  double springSize = 0.5;        // 0..1 -> base delay length
  double springResonance = 0.65;  // 0..1 -> feedback
  double springDamping = 0.4;     // 0..1 -> HF loss
  double springCoupling = 0.2;    // 0..1 -> coil cross-coupling
  double springSpread = 0.2;      // 0..1 -> per-coil length spread
  double springPitch = 0.5;       // 0..1 -> -32..+32 semitones (0.5 = 0)
  double springCoils = 0.167;     // 0..1 -> 1..7 coils (0.167 = 2)
  double springStages = 0.12;     // 0..1 -> 1..256 dispersion stages
  double springModRate = 0.0;     // 0..1 -> wobble rate (Standard/Lush: 0..8 Hz
                                  // musical quadratic; Classic keeps the legacy
                                  // 0..100 Hz law). Default 0% = LFO off.
  double springModDepth = 0.4;    // 0..1 -> wobble depth; Standard/Lush cap the
                                  // tap travel at ~2 ms, Classic: fraction of base delay
  double springWidth = 0.5;       // 0..1 -> M/S width (0.5 = unity)
  int springReverbMode = 0;       // SpringReverb::Mode enum: 0 Standard, 1 Tape,
                                  // 2 Classic, 3 Lush (save contract: 0/1 stable)
  SpringReverb::Params springReverbParams() const {
    // ORDER MUST MATCH SpringReverb::Params exactly (positional). The trailing
    // engine-internal fields -- tapeClamps plus tapeDelayWindowMin/MaxSmp
    // (TapeEcho's Classic+clamps and real-tank-window requests) -- are
    // deliberately NOT positional -- the aggregate's NSDMI applies (false /
    // 0/0 = the shared 964db018 recipe), so springReverbMode stays the single
    // user-facing mode axis.
    return {springSize, springResonance, springDamping, springCoupling,
            springSpread, springPitch, springCoils, springStages,
            springModRate, springModDepth, springWidth, springReverbMode};
  }
  // OceanReverb (EffectKind::OceanReverb): the 16-line FDN reverb (see
  // OceanReverb.h). All params
  // normalised 0..1; the engine derives the real units (delay scale, Hz,
  // sample depths) itself, so the stored value never escapes the 0..1 clamp
  // (round-trip gate). ORDER MUST MATCH OceanReverb::Params (positional).
  double oceanSize = 0.5;        // 0..1 -> FDN base-delay scale (0.1..4x)
  double oceanFeedback = 0.58;   // 0..1 -> feedback (tail length)
  double oceanDamping = 0.3;     // 0..1 -> high-freq loss (0 bright, 1 dark)
  double oceanLoCut = 0.1;       // 0..1 -> low-freq cut (0..~2 kHz)
  double oceanPreDiffuse = 0.65; // 0..1 -> input diffusion density
  double oceanTankDiffuse = 0.53;// 0..1 -> per-line tank diffusion density
  double oceanModRate = 0.48;    // 0..1 -> mod rate (log, ~0.01..8 Hz)
  double oceanModDepth = 0.08;   // 0..1 -> mod depth (0..50 samples AT 48 kHz; rate-scaled)
  // Audit-wave-A defaults (must match OceanReverb::Params NSDMI, the
  // ProcessorChain BlockRow insert defaults, the ProcessorState load
  // fallbacks and the ChainState.h/.cpp parse defaults): spread sits ON the
  // M/S unity landmark, bloom is live decorrelation (the old 0.3/0.0 pair
  // rendered mono by construction -- spread*bloom = 0).
  double oceanSpread = 0.5;      // 0..1 -> M/S width (0 = mono, 0.5 = unity, 1 = extended)
  double oceanBloom = 0.5;       // 0..1 -> decorrelation: even/odd line parity panning
  int oceanReverbMode = 0;       // OceanReverb::Mode enum: 0 Hall, 1 Tape,
                                 // 2 Gated, 3 Shimmer, 4 SpringBed, 5 TankBed
                                 // (save contract: the numbers are never
                                 // renumbered)
  OceanReverb::Params oceanReverbParams() const {
    // ORDER MUST MATCH OceanReverb::Params exactly (positional); the mode
    // field is LAST in both -- append-only, never reorder.
    return {oceanSize, oceanFeedback, oceanDamping, oceanLoCut, oceanPreDiffuse,
            oceanTankDiffuse, oceanModRate, oceanModDepth, oceanSpread, oceanBloom,
            oceanReverbMode};
  }

  // ---- M6a per-mode output level trim (house multi-mode rule) -------------
  // StudioCompressor::kModeTrimDb precedent (StudioCompressor.h:219-227):
  // a named dB table applied POST-ENGINE as a smoothed gain multiply so
  // every mode lands on one level (the AGENTS.md multi-mode law: measure one
  // fixed reference through every mode, apply a per-mode trim in the
  // WRAPPER, post-engine / pre-user-gain, smoothed on mode switch; the
  // StudioCompLevelTest template pins it).
  // PLACEMENT is HERE (the chain layer), NOT inside OceanReverb::process:
  // the engine's renders are digest-pinned (the M1-M5 isolation goldens in
  // ocean_reverb_effect_tests.cpp), so the trim must stay wrapper-side.
  // Processor.cpp applies it right after oceanReverb.process(buffer) --
  // post-engine, pre-post-EQ, pre-mix, pre-user-gain (the StudioComp
  // trim-then-EQ order). Mode-driven from the persisted oceanReverbMode
  // (no new persisted param, no five-sources change). Wrapper-side trim
  // adds no engine CPU -- the reverb ceiling watch is unaffected.
  // PROVENANCE of the table values -- FINAL AUTHORITATIVE RE-PIN
  // (character-fix wave commit 4, 2026-12-13). PROTOCOL STATEMENT: every
  // entry was measured with the house sustained protocol -- the
  // StudioCompLevelTest template stimulus (first half 1 kHz sine at
  // -12 dBFS, second half an 800 Hz pluck train at -6 dBFS, 250 ms
  // period, tau 100 ms; continuous through the whole render), full-render
  // average RMS over BOTH channels, WET-ONLY (mix 1.0 so the common dry
  // term cannot dilute the deltas), through the REAL processor path
  // (TONE3000Processor processBlock, gateEnabled 0, defaults otherwise) --
  // OceanReverbTest.ModesLevelParityAfterTrim measures and re-pins them.
  // The wave's earlier prints used a DIFFERENT protocol (noise burst +
  // windowed tail RMS) and do NOT transfer (M1 tape -2.9 / M3 shimmer
  // -2.0 / M4 spring +1.87 / M5 tank +11.94 late-field excess -- all
  // superseded). Measured on this protocol at the wave head (trim table
  // zeroed for the measurement run):
  //   hall    raw RMS -10.98 dBFS (the reference, 0 by definition)
  //   tape    raw -13.66 -> delta -2.68 (wow/flutter time-warp + tape
  //           saturation cost 2.68 dB sustained; M1b wave pin confirmed)
  //   gated   raw -10.98 -> delta -0.00 (the M2 identity chain: the
  //           pre-gate wash is hall's wash; gate open on the continuous
  //           program)
  //   shimmer raw -11.72 -> delta -0.74 (M3c monotonic granular read;
  //           commit-2 pin confirmed)
  //   spring  raw  -8.08 -> delta +2.90 (M4 hybrid bank: 5 golden-fan
  //           lines, 16-stage additive dispersion, level 0.28; commit-3
  //           pin confirmed)
  //   tank    raw -11.01 -> delta -0.03 (M5 hybrid bank: 3-stage
  //           per-line dispersion, {92,121,148,184} ms lines, g 0.60,
  //           level 0.52, 3 ms LFO swell fan; commit-3 pin confirmed)
  // trim = -(delta) pulls every mode onto hall. Every entry re-verified
  // unchanged by the commit-4 authoritative pass -- the provisional pins
  // (M1b tape, M3c shimmer, commit-3 hybrids) all measured to the same
  // 0.01 dB.
  // kGated is TRIM 0 BY DESIGN, re-verified post-G1 (commit-4 measurement
  // print): on a CONTINUOUS program the gated delta vs hall is -0.0001 dB
  // (the G1 -30.5 dBFS threshold never trips and the 0.25 s hold bridges
  // the pluck gaps -- the gate stays open, the ungated wash IS hall's
  // wash); on a STOPPED program (50 ms burst, tail alive) the gate closes
  // ~0.3 s after the input stops and the late tail (1 s-end window) reads
  // -430 dBFS floor vs hall's -71.4 dBFS still ringing -- gate chopping
  // makes raw RMS comparisons on such programs duty-cycle measurements
  // (M4-reviewer rule), so a static trim would fight the gate's duty
  // cycle, not a level error. 0 remains right.
  static constexpr float kOceanModeTrimDb[OceanReverb::kNumModes] = {
      0.0f,     // kHall      -- the reference level (0 dB by definition)
      +2.68f,   // kTape      -- FINAL: tape raw -13.66 dBFS = -2.68 under
                // hall (commit-4 authoritative re-pin, wave head 64d2b50c)
      0.0f,     // kGated     -- by design (see above; commit-4 verified)
      +0.74f,   // kShimmer   -- FINAL: shimmer raw -11.72 dBFS = -0.74
                // under hall (commit-4 authoritative re-pin)
      -2.90f,   // kSpringBed -- FINAL: spring raw -8.08 dBFS = +2.90 over
                // hall (commit-4 authoritative re-pin)
      +0.03f,   // kTankBed   -- FINAL: tank raw -11.01 dBFS = 0.03 UNDER
                // hall (commit-4 authoritative re-pin)
  };
  // The ramp constant follows the StudioComp trim precedent (kTrimTau 50 ms)
  // and the chain's other per-block smoothers (0.05f in prepareChainBlock).
  static constexpr double kOceanTrimTauSec = 0.05;
  // Live trim gain. Follows the StudioCompressor::kModeTrimDb trim pattern
  // (same 50 ms ramp semantics, snap-on-prepare, per-block retarget), but
  // the smoother is the chain-layer juce::LinearSmoothedValue idiom (the
  // wetFadeGain/swapWetMuteGain members above), NOT studiocomp's one-pole
  // studiocomp::SmoothedValue -- same click-free law, different filter.
  // Snapped in prepareChainBlock, retargeted per block from the persisted
  // mode (JUCE's setTargetValue early-outs when unchanged, so per-block
  // retargeting is free). Hall's 0 dB entry is exactly 1.0f -> x * 1.0f is
  // bit-identical, so hall renders pass through the trim untouched.
  juce::LinearSmoothedValue<float> oceanModeTrimGain{1.0f};

  // Apply the per-mode output trim to the block's wet buffer. Processor.cpp
  // calls this right after oceanReverb.process. StudioComp process()
  // pattern: at rest the gain is a hoisted constant multiply; while the
  // 50 ms ramp moves it, per-sample steps (click-free -- pinned by
  // OceanReverbTest.ModeTrimGlideIsClickFree).
  void processOceanModeTrim(juce::AudioBuffer<float>& buffer, int numChannels,
                            int numSamples) {
    const int mode = juce::jlimit(0, OceanReverb::kNumModes - 1, oceanReverbMode);
    oceanModeTrimGain.setTargetValue(
        juce::Decibels::decibelsToGain(kOceanModeTrimDb[mode]));
    float* const pL = buffer.getWritePointer(0);
    float* const pR = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;
    if (!oceanModeTrimGain.isSmoothing()) {
      const float g = oceanModeTrimGain.getNextValue();
      for (int i = 0; i < numSamples; ++i) {
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    } else {
      for (int i = 0; i < numSamples; ++i) {
        const float g = oceanModeTrimGain.getNextValue();
        pL[i] *= g;
        if (pR != nullptr)
          pR[i] *= g;
      }
    }
  }

  // Convolution (EffectKind::Convolution): IR-driven convolution reverb (see
  // ConvolutionReverb.h). Five user controls, all normalised except the two
  // trim times (seconds of the raw IR). Pre-delay, fades and fade curves run
  // on the engine's own defaults (not persisted in v1). The IR itself is
  // session data loaded into `conv` (the block's IR data is NOT part of the
  // chain state: the house IR path keeps its IR on the tone/model machinery,
  // an effect block has no model slot to hang it on).
  double convGain = 0.5;    // 0..1 stored; conv WET level, 0.5 = 0 dB (hidden knob post
                            //    dry/wet split; driven only by state migration/presets)
  double convDry = 0.5;     // 0..1 stored; conv DRY-path level, 0.5 = 0 dB (the "Dry" knob)
  double convWidth = 0.5;   // 0..1 (the ACTIVE stereo width; scheme (a): 0 = mono,
                            //          0.5 = native, 1 = extended; seeded from
                            //          convWidthMono or convWidthStereo
                            //          on IR load based on the IR type)
  double convWidthMono = 0.0;   // stored width for MONO IRs -- "off" by default
  double convWidthStereo = 0.5; // stored width for STEREO IRs -- native by default
  // The IR's type (1 = mono, 2 = stereo, folded quad = 2). Seeded on IR
  // load from the engine's rawChannelCount(); the active width is read
  // from the matching stored slot (mono -> convWidthMono,
  // stereo -> convWidthStereo), and user changes are saved back to that slot.
  int convIrChannels = 0;   // 0 = no IR, 1 = mono, 2 = stereo
  double convStartS = 0.0;  // trim window start, seconds of raw IR (0 = 0).
  double convEndS = 0.0;    // trim window end (0 = to the end).
  double convPitch = 0.5;   // 0..1 stored; 0.5 = unity (0.25x..4x length)
  /** On IR load: determine the IR type and seed the active width from the
      matching stored slot. irCh: 0 = none, 1 = mono, 2 = stereo (the
      engine's rawChannelCount(), folded). */
  void convApplyIrType(int irCh) {
    convIrChannels = (irCh >= 2) ? 2 : (irCh >= 1 ? 1 : 0);
    if (convIrChannels == 2)
      convWidth = convWidthStereo;
    else if (convIrChannels == 1)
      convWidth = convWidthMono;
    else
      convWidth = 0.5; // no IR -> neutral/native (the engine is silenced anyway)
  }
  /** On user change: save the new width into BOTH the active slot (the UI)
      AND the storage slot matching the current IR type. */
  void convSaveWidth(double v) {
    v = juce::jlimit(0.0, 1.0, v);
    convWidth = v;
    if (convIrChannels == 2)
      convWidthStereo = v;
    else if (convIrChannels == 1)
      convWidthMono = v;
  }
  // The engine's live/creative params, all round-tripped: wet pre-delay +
  // peaking (0 = exactly flat).
  double convPreMs = 0.0;   // 0..100 wet pre-delay (ms) -- the "Pre" knob
  double convFadeIn = 0.0;  // 0..1 fraction of the edited IR ramped in -- "F In"
  double convFadeOut = 0.0; // 0..1 fraction ramped out -- "F Out"
  double convInCurve = 0.5; // 0 = linear, 1 = strongest -- "InCrv"
  double convOutCurve = 0.5;// 0 = linear, 1 = strongest -- "OutCrv"
  double convMod = 0.0;     // 0..1 wet-tail modulation -- "Mod" (0 = off)
  // Cabinet (EffectKind::Cabinet): two file-loaded IRs blended (see
  // IRCabinet.h). The per-slot chain is the cabinet's per-mic editing
  // (load -> resample -> normalise -> convolve -> gain) with a per-slot
  // phase invert (the zero-latency alignment; the delay form is not
  // ported). Blend 0 = slot A only, 1 = slot B only. The IRs are session
  // data loaded into `cab`; the paths (cabIrPathA/B) are the persisted
  // identity, restored via restoreConvIrsLocked.
  double cabBlend = 0.5;    // 0..1 (0 = A, 1 = B) — 50% (equal blend) by default (m03379)
  bool cabAutoAlign = true; // auto phase-align both slots on IR load
  // Per-IR post-chain params (user m04061/m04652): 5 controls per IR =
  // Level (±24 dB, 0.5 = 0 dB) / Pan (0..1, 0.5 = centre) / Smooth (0..1, 1 =
  // no smoothing) / Punch (0..1, 0 = off) / PhaseTime (0..3 ms delay, the
  // reference's "Phase Time", user-approved latency exception m04652). Defaults
  // are the NO-EFFECT positions (each band bypasses itself at its own
  // no-effect default in process(), so the block's DSP is unchanged; 0 ms =
  // true bypass = zero added latency).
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
  /** Mirror the convolution block's controls into the engine in one call.
      Starts from the engine's own default Params, so the non-persisted
      fields (preMs, the fades + curves) keep their documented defaults. */
  ConvolutionReverb::Params convParams() const {
    ConvolutionReverb::Params p;  // defaults below are overridden by state
    p.gain = convGain;
    p.width = convWidth;
    p.startS = convStartS;
    p.endS = convEndS;
    p.pitch = convPitch;
    p.preMs = convPreMs;
    p.fadeIn = convFadeIn;
    p.fadeOut = convFadeOut;
    p.fadeInCurve = convInCurve;
    p.fadeOutCurve = convOutCurve;
    p.mod = convMod;
    return p;
  }
  Delay delay;
  StudioDelay studioDelay;
  Overdrive overdrive;
  RetroReverb retroReverb;
  StudioCompressor studioCompressor;
  StudioReverb studioReverb;
  BbdDelay bbdDelay;
  TapeEcho tapeEcho;
  StudioChorus studioChorus;
  UniMod uniMod;
  Vibrato vibrato;
  Phaser phaser;
  AutoWah autowah;
  Imperator imperator;
  Timotheos timotheos;
  EchoBoost echoBoost;
  JuneChorus juneChorus;
  BbdChorus bbdChorus;
  C1Chorus c1Chorus;
  Stress8DSP stress8;
  AmpSpringDSP ampSpring;
  EpTapeDSP eptape;
  RackDelay rackDelay;
  RackReverb rackReverb;
  Chorus chorus;
  Tremolo tremolo;
  AmpTremolo ampTremolo;
  Compressor compressor;
  FetCompressor fetCompressor;
  Reverb reverb;
  SpringReverb springReverb;
  OceanReverb oceanReverb;
  ConvolutionReverb conv;
  IRCabinet cab;
  Wave wave;
  Volume vol;

  // E-2: the kernel's bytes live in the user's IR library; this is the path
  // the engine was (re)built from, so presets/app-restart/copy can
  // re-hydrate it (TONE3000Processor::restoreConvIrsLocked). Empty = none.
  juce::String convIrPath;
  // The source IR's bit depth, captured at load (reader->bitsPerSample); the
  // export matches it instead of a hardcoded 16/24. 16 = unknown/mono default.
  int convIrBits = 16;
  // Cabinet (EffectKind::Cabinet): the two slots' source files (same E-2
  // law as convIrPath; both restored in restoreConvIrsLocked). Empty = none.
  juce::String cabIrPathA;
  juce::String cabIrPathB;
  // The two source IRs' bit depths (captured at load); the export uses the
  // higher of the two so the better IR isn't downgraded.
  int cabIrBitsA = 16;
  int cabIrBitsB = 16;

  /** Spread-family lane hint (see Delay::setLane): tells the L/R engines
      which side of the pair this block's signal is, so the split is the same
      whether the block runs on a stereo buffer (mono-chain mode) or on a
      mono lane (stereo-chain mode). */
  void setSpreadLane(int lane) {
    delay.setLane(lane);
    chorus.setLane(lane);
    uniMod.setLane(lane);
    vibrato.setLane(lane);
    phaser.setLane(lane);
    autowah.setLane(lane);
    tremolo.setLane(lane);
    bbdDelay.setLane(lane);
    tapeEcho.setLane(lane);
    juneChorus.setLane(lane);
    bbdChorus.setLane(lane);
    rackDelay.setLane(lane);
    oceanReverb.setLane(lane);
    springReverb.setLane(lane);
    studioDelay.setLane(lane);
    reverb.setLane(lane);
    retroReverb.setLane(lane);
    studioCompressor.setLane(lane);
    studioReverb.setLane(lane);
    conv.setLane(lane);
  }

  // Spectrum analyzer for the EQ editor backdrop. Only fed by the audio thread
  // while the UI has this block's EQ view open (atomic enabled flag).
  BlockSpectrum spectrum;

  void resetIr() {
    for (auto* convolver : {convolverMono.get(), convolverStereo.get()})
      if (convolver != nullptr)
        convolver->reset();
    for (auto* tail : {irTailMono.get(), irTailStereo.get()})
      if (tail != nullptr)
        tail->reset();
  }

  ChainBlock(const std::string& blockId, ChainBlockType blockType)
      : id(blockId), type(blockType), toneId(0), activeModelId(0), loaded(false),
        enabled(true) {}
};


// One-time LFO-shape migration (2026-10-05): the set went 4 -> 5 when
// "Saw (Down)" was inserted at index 3; Square moved 3 -> 4. A raw value
// saved under the OLD key that equals 3 means Square (-> 4); a value under
// the newer *V2 key is already 5-shape and maps 1:1.
inline int lfoWaveLegacyFromStore(int raw) {
  const int v = juce::jlimit(0, 4, raw);
  return (v == 3) ? 4 : v;
}
inline int lfoWaveV2FromStore(int raw) { return juce::jlimit(0, 4, raw); }
