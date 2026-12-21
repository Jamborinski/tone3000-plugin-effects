#include "ChainState.h"

#include "ChainBlock.h"
#include "VarReader.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace t3k::ui {

using namespace var_reader;

// Forwarders for ChainState.h's declarations: the computation lives once in
// ChainBlock.h (ChainBlock's own member initializers call it). ::-qualified so
// the call binds to the global inline helpers, not back to these t3k::ui
// declarations (which would recurse).
double srverbVoice0ModRate01() { return ::srverbVoice0ModRate01(); }
double srverbVoice0ModDepth01() { return ::srverbVoice0ModDepth01(); }

juce::String toString(ChainSide side) {
  switch (side) {
    case ChainSide::head: return "head";
    case ChainSide::right: return "right";
    case ChainSide::tail: return "tail";
    case ChainSide::left: break;
  }
  return "left";
}
ChainSide chainSideFromString(const juce::String& s) {
  for (const auto side : kChainSides)
    if (s == toString(side)) return side;
  return ChainSide::left;
}
juce::String laneName(ChainSide side, bool stereo) {
  switch (side) {
    case ChainSide::head: return "Shared chain before the branch";
    case ChainSide::tail: return "Shared chain after the merge";
    case ChainSide::right: return "Right chain";
    case ChainSide::left: break;
  }
  return stereo ? "Left chain" : "Chain";
}

juce::String toString(InputMode mode) {
  switch (mode) {
    case InputMode::left: return "left";
    case InputMode::right: return "right";
    case InputMode::dualMono: return "dual";
    case InputMode::stereo: break;
  }
  return "stereo";
}
InputMode inputModeFromString(const juce::String& s) {
  if (s == "left") return InputMode::left;
  if (s == "right") return InputMode::right;
  if (s == "dual") return InputMode::dualMono;
  return InputMode::stereo;
}

IrImage irImageFromString(const juce::String& s) {
  if (s == "stereo") return IrImage::stereo;
  if (s == "mono-user") return IrImage::monoUser;
  if (s == "mono-file") return IrImage::monoFile;
  if (s == "mono-nam-after") return IrImage::monoNamAfter;
  if (s == "mono-stereo-chains") return IrImage::monoStereoChains;
  if (s == "mono-dual-mono") return IrImage::monoDualMono;
  if (s == "mono-output") return IrImage::monoOutput;
  return IrImage::none;
}

juce::String toString(EqBandType type) {
  switch (type) {
    case EqBandType::lowcut: return "lowcut";
    case EqBandType::lowshelf: return "lowshelf";
    case EqBandType::highshelf: return "highshelf";
    case EqBandType::highcut: return "highcut";
    case EqBandType::bell: break;
  }
  return "bell";
}
EqBandType eqBandTypeFromString(const juce::String& s) {
  if (s == "lowcut") return EqBandType::lowcut;
  if (s == "lowshelf") return EqBandType::lowshelf;
  if (s == "highshelf") return EqBandType::highshelf;
  if (s == "highcut") return EqBandType::highcut;
  return EqBandType::bell;
}

bool EqBand::isActive() const {
  if (type == EqBandType::lowcut || type == EqBandType::highcut)
    return true;
  return std::abs(gainDb) >= 0.05;
}

juce::var EqBand::toVar() const {
  auto* obj = new juce::DynamicObject();
  obj->setProperty("type", toString(type));
  obj->setProperty("freqHz", freqHz);
  obj->setProperty("gainDb", gainDb);
  obj->setProperty("q", q);
  return juce::var(obj);
}

std::vector<EqBandType> eqBandTypeOptions(int index) {
  if (index == 0) return {EqBandType::lowcut, EqBandType::lowshelf};
  if (index == kEqNumBands - 1) return {EqBandType::highshelf, EqBandType::highcut};
  return {EqBandType::bell};
}

bool BlockEqParams::isFlat() const {
  return std::none_of(bands.begin(), bands.end(), [](const EqBand& b) { return b.isActive(); });
}

int ToneSummary::catalogModelCount() const { return isNam() ? a2ModelsCount : modelsCount; }

namespace {

EqBand parseBand(const juce::var& v) {
  EqBand b;
  b.type = eqBandTypeFromString(str(v, "type", "bell"));
  b.freqHz = num(v, "freqHz", 1000);
  b.gainDb = num(v, "gainDb", 0);
  b.q = num(v, "q", 1);
  return b;
}

BlockParams parseParams(const juce::var& v) {
  BlockParams p;
  p.enabled = boolean(v, "enabled", true);
  p.normalize = boolean(v, "normalize", true);
  p.slimSize = num(v, "slimSize", 0);
  p.inputGain = num(v, "inputGain", 0.5);
  p.outputGain = num(v, "outputGain", 0.5);
  p.mix = num(v, "mix", 1);
  const auto& eq = v["eq"];
  p.eq.enabled = boolean(eq, "enabled", false);
  p.eq.pre = boolean(eq, "pre", false);
  p.eq.bands = list<EqBand>(eq, "bands", parseBand);
  return p;
}

ToneSummary parseTone(const juce::var& v) {
  ToneSummary t;
  t.id = integer(v, "id");
  t.title = str(v, "title");
  t.format = str(v, "format");
  t.gear = str(v, "gear");
  t.local = boolean(v, "local", false);
  if (const auto* images = v["images"].getArray(); images != nullptr && !images->isEmpty())
    t.image = images->getFirst().toString();
  t.localImage = str(v, "local_image");
  if (v["user"].isObject())
    t.user = ToneUserRef{str(v["user"], "username"), str(v["user"], "avatar_url")};
  t.publishedAt = str(v, "published_at");
  t.models = list<ToneModelRef>(v, "models", [](const juce::var& m) {
    return ToneModelRef{integer(m, "id"), str(m, "name"), str(m, "model_url"), str(m, "content_hash")};
  });
  t.modelsCount = integer(v, "models_count");
  t.a2ModelsCount = integer(v, "a2_models_count");
  t.downloadsCount = integer(v, "downloads_count");
  t.favoritesCount = integer(v, "favorites_count");
  t.isFavorite = optBool(v, "is_favorite");
  t.url = str(v, "url");
  return t;
}

ChainItem parseItem(const juce::var& v) {
  ChainItem item;
  item.blockId = str(v, "blockId").toStdString();
  const juce::String kind = str(v, "kind", "tone");
  item.isInsert = (kind == "insert");
  if (item.isInsert)
    return item;
  if (kind == "effect") {
    item.isEffect = true;
    item.effectKind = str(v, "effectKind", "delay");
    // The effect params live inside the block's `params` object (the same one
    // that carries mix / inputGain / outputGain), not at the block top level --
    // reading them top-level always returned their defaults, so the param knobs
    // applied sonically but snapped back to default on the next resync while
    // Mix (read from `params`) stayed put.
    item.delayTimeMs = num(v["params"], "delayTimeMs", 250.0);
    item.delayBpm = num(v["params"], "delayBpm", 120.0);
    item.delaySubdivision = num(v["params"], "delaySubdivision", 6);
    item.delaySynced = boolean(v["params"], "delaySynced", false);
    item.delayMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(Delay::kNumModes) - 1.0,
        num(v["params"], "delayMode", 0)));
    item.delayPing = num(v["params"], "delayPing", 0.0);
    item.delayHeads = num(v["params"], "delayHeads", 0.0);
    item.delayChip = num(v["params"], "delayChip", 0.0);
    item.delayMod = num(v["params"], "delayMod", 0.0);
    item.delayMmRateHz = num(v["params"], "delayMmRateHz", (double)Delay::kRateMmDefaultHz);
    item.delayMagRateHz = num(v["params"], "delayMagRateHz", (double)Delay::kRateWobbleDefaultHz);
    item.delayRateHz = num(v["params"], "delayRateHz", (double)Delay::kRateModDefaultHz);

    item.delayFeedback = num(v["params"], "delayFeedback", 0.35);
    item.delayDamping = num(v["params"], "delayDamping", 0.0);
    item.delaySpread = num(v["params"], "delaySpread", 0.0);
    item.studioDelayMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(StudioDelay::kNumModes) - 1.0,
        num(v["params"], "studioDelayMode", 0)));
    item.studioDelayTimeMs = num(v["params"], "studioDelayTimeMs", 320.0);
    item.studioDelayFeedback = num(v["params"], "studioDelayFeedback", 0.35);
    item.studioDelayTone = num(v["params"], "studioDelayTone", 0.5);
    item.studioDelaySpread = num(v["params"], "studioDelaySpread", 0.0);
    item.studioDelayMod = num(v["params"], "studioDelayMod", 0.0);
    item.studioDelayDensity = num(v["params"], "studioDelayDensity", 0.0);
    item.studioDelayDucking = num(v["params"], "studioDelayDucking", 0.0);
    item.studioDelayEqLow = num(v["params"], "studioDelayEqLow", 0.0);
    item.studioDelayDiffSize = num(v["params"], "studioDelayDiffSize", 0.5);
    item.studioDelayColorDrive = num(v["params"], "studioDelayColorDrive", 0.0);
    item.studioDelayColorAge = num(v["params"], "studioDelayColorAge", 0.0);
    item.studioDelayStyle = (int)num(v["params"], "studioDelayStyle", 1.0);
    item.studioDelayTapA = num(v["params"], "studioDelayTapA", 0.0) >= 0.5;
    item.studioDelayTapB = num(v["params"], "studioDelayTapB", 0.0) >= 0.5;
    item.studioDelayTapC = num(v["params"], "studioDelayTapC", 0.0) >= 0.5;
    item.studioDelayTapD = num(v["params"], "studioDelayTapD", 0.0) >= 0.5;
    item.studioDelayModRate = num(v["params"], "studioDelayModRate", 0.5);
    item.studioDelayWidth = num(v["params"], "studioDelayWidth", 0.5);
    item.studioDelayAir = num(v["params"], "studioDelayAir", 0.0);
    // BBD Delay block controls: mode int + 0..1 fractions (ChainBlock.h
    // defaults) so the displayed knob values survive UiClock resync.
    // Parse defaults == the factory set (Time 270 ms = 0.135 @ ms(t)=t*2000,
    // Fb 30%, Grain 0% clean-digital default, Dirt 0%).
    item.bbdDelayMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(BbdDelay::kNumModes) - 1.0,
        num(v["params"], "bbdDelayMode", 0)));
    item.bbdDelayTime = num(v["params"], "bbdDelayTime", 0.135);
    item.bbdDelayFeedback = num(v["params"], "bbdDelayFeedback", 0.3);
    item.bbdDelayTone = num(v["params"], "bbdDelayTone", 0.5);
    item.bbdDelayModRate = num(v["params"], "bbdDelayModRate", 0.5);
    item.bbdDelayModDepth = num(v["params"], "bbdDelayModDepth", 0.5);
    item.bbdDelayWidth = num(v["params"], "bbdDelayWidth", 0.5);
    item.bbdDelayGrain = num(v["params"], "bbdDelayGrain", 0.0);
    item.bbdDelayDirt = num(v["params"], "bbdDelayDirt", 0.0);
    // Tap spine: clamped 0..1 fractions (defaults == ChainBlock/ChainState).
    item.bbdDelayTime2 = juce::jlimit(0.0, 1.0, num(v["params"], "bbdDelayTime2", 0.2));
    item.bbdDelayTime3 = juce::jlimit(0.0, 1.0, num(v["params"], "bbdDelayTime3", 0.3));
    item.bbdDelayLevel2 = juce::jlimit(0.0, 1.0, num(v["params"], "bbdDelayLevel2", 1.0));
    item.bbdDelayLevel3 = juce::jlimit(0.0, 1.0, num(v["params"], "bbdDelayLevel3", 1.0));
    item.bbdDelayTap2 = juce::jlimit(0.0, 1.0, num(v["params"], "bbdDelayTap2", 0.0));
    item.bbdDelayTap3 = juce::jlimit(0.0, 1.0, num(v["params"], "bbdDelayTap3", 0.0));
    item.bbdDelayTap1 = juce::jlimit(0.0, 1.0, num(v["params"], "bbdDelayTap1", 1.0));
    // Tape Echo block controls: 0..1 fractions (age 0..2) so the
    // displayed knob values survive UiClock resync.
    item.tapeEchoHead1 = juce::jlimit(0.0, 1.0, num(v["params"], "tapeEchoHead1", 1.0));
    item.tapeEchoHead2 = juce::jlimit(0.0, 1.0, num(v["params"], "tapeEchoHead2", 0.0));
    item.tapeEchoHead3 = juce::jlimit(0.0, 1.0, num(v["params"], "tapeEchoHead3", 0.0));
    item.tapeEchoRev = juce::jlimit(0.0, 1.0, num(v["params"], "tapeEchoRev", 0.0));
    item.tapeEchoRate = num(v["params"], "tapeEchoRate", 0.5);
    item.tapeEchoIntensity = num(v["params"], "tapeEchoIntensity", 0.3);
    item.tapeEchoInput = num(v["params"], "tapeEchoInput", 0.8);
    item.tapeEchoRecord = num(v["params"], "tapeEchoRecord", 1.0);
    item.tapeEchoAge = num(v["params"], "tapeEchoAge", 0.0);
    item.tapeEchoNoise = num(v["params"], "tapeEchoNoise", 0.0);
    item.tapeEchoHum = num(v["params"], "tapeEchoHum", 0.0);
    item.tapeEchoWow = num(v["params"], "tapeEchoWow", 0.25);
    item.tapeEchoBass = num(v["params"], "tapeEchoBass", 0.5);
    item.tapeEchoTreble = num(v["params"], "tapeEchoTreble", 0.5);
    item.tapeEchoEchoLevel = num(v["params"], "tapeEchoEchoLevel", 0.7);
    item.tapeEchoReverbLevel = num(v["params"], "tapeEchoReverbLevel", 0.5);
    item.tapeEchoSpring = num(v["params"], "tapeEchoSpring", 1.0);
    item.tapeEchoSync = num(v["params"], "tapeEchoSync", 0.0);
    item.tapeEchoEchoPan = num(v["params"], "tapeEchoEchoPan", 0.5);
    item.tapeEchoReverbPan = num(v["params"], "tapeEchoReverbPan", 0.5);
    item.tapeEchoDwell = num(v["params"], "tapeEchoDwell", 0.7);
    item.tapeEchoSpringSize = num(v["params"], "tapeEchoSpringSize", 0.8);
    item.tapeEchoSpringDecay = num(v["params"], "tapeEchoSpringDecay", 0.8);
    item.tapeEchoSpringDark = num(v["params"], "tapeEchoSpringDark", 0.65);
    item.tapeEchoSpringDiffuse = num(v["params"], "tapeEchoSpringDiffuse", 0.60);
    item.tapeEchoWidth = num(v["params"], "tapeEchoWidth", 0.5);
    item.tapeEchoDetune = num(v["params"], "tapeEchoDetune", 0.5);
    // Back-compat: pre-mode-wave presets carry no key -> mode 0 (Standard,
    // the bit-identical original law). The mode clamps to the enum range on
    // EVERY load path (the APPEND-ONLY save contract).
    item.tapeEchoMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(TapeEcho::kNumModes) - 1.0,
        num(v["params"], "tapeEchoMode", 0)));
    // Back-compat: pre-PP presets carry no key -> 0 (off). Clamped 0..1 on
    // EVERY load path (the append-only save contract).
    item.tapeEchoPingPong = juce::jlimit(
        0.0, 1.0, num(v["params"], "tapeEchoPingPong", 0.0));
    // Imperator (all 0..1; clipMode/supply 0..2; volume = stored taper gain).
    item.imperatorDrive = num(v["params"], "imperatorDrive", 0.5);
    item.imperatorTone = num(v["params"], "imperatorTone", 0.5);
    item.imperatorPresence = num(v["params"], "imperatorPresence", 0.0);
    item.imperatorVolume = num(v["params"], "imperatorVolume", 0.126);
    item.imperatorClipMode = num(v["params"], "imperatorClipMode", 1);
    item.imperatorSupply = num(v["params"], "imperatorSupply", 0);
    // Timotheos (all 0..1; clip/supply 0..2; level = knob position).
    item.timotheosDrive = num(v["params"], "timotheosDrive", 0.40);
    item.timotheosBass = num(v["params"], "timotheosBass", 0.55);
    item.timotheosTone = num(v["params"], "timotheosTone", 0.45);
    item.timotheosLevel = num(v["params"], "timotheosLevel", 0.65);
    item.timotheosClip = num(v["params"], "timotheosClip", 1);
    item.timotheosSupply = num(v["params"], "timotheosSupply", 0);
    // Echo Boost (all 0..1; mode/outputLoad 0..2 selects; volume = knob
    // position).
    item.echoBoostVolume = num(v["params"], "echoBoostVolume", 0.5);
    item.echoBoostMode = num(v["params"], "echoBoostMode", 2);
    item.echoBoostInputTrim = num(v["params"], "echoBoostInputTrim", 0.5);
    item.echoBoostOutputTrim = num(v["params"], "echoBoostOutputTrim", 0.5);
    item.echoBoostTrimLink = num(v["params"], "echoBoostTrimLink", 0);
    item.echoBoostOutputLoad = num(v["params"], "echoBoostOutputLoad", 0);
    // Studio Chorus block controls: all 0..1 (mirrors ChainBlock.h) so the
    // displayed knob values survive UiClock resync.
    item.studioChorusMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(StudioChorus::kNumModes) - 1.0,
        num(v["params"], "studioChorusMode", 0)));
    item.studioChorusRate = num(v["params"], "studioChorusRate", 0.30);
    item.studioChorusDepth = num(v["params"], "studioChorusDepth", 0.5);
    item.studioChorusOffset = num(v["params"], "studioChorusOffset", 0.5);
    item.studioChorusWidth = num(v["params"], "studioChorusWidth", 0.70);
    item.studioChorusColor = num(v["params"], "studioChorusColor", 0.5);
    item.studioChorusTone = num(v["params"], "studioChorusTone", 0.5);
    item.studioChorusInput = num(v["params"], "studioChorusInput", 0.5);
    item.studioChorusOutput = num(v["params"], "studioChorusOutput", 0.5);
    item.studioChorusPan = num(v["params"], "studioChorusPan", 0.5);
    item.studioChorusDelay = num(v["params"], "studioChorusDelay", 0.50);
    item.studioChorusHpf = num(v["params"], "studioChorusHpf", 0.0);
    // Uni-Mod block controls: all 0..1 (mirrors ChainBlock.h) so the
    // displayed knob values survive UiClock resync.
    item.uniModSpeed = num(v["params"], "uniModSpeed", 0.5);
    item.uniModIntensity = num(v["params"], "uniModIntensity", 0.65);
    item.uniModSwirl = num(v["params"], "uniModSwirl", 0.25);
    item.uniModDrive = num(v["params"], "uniModDrive", 0.5);
    item.uniModMatch = num(v["params"], "uniModMatch", 0.5);
    item.uniModTone = num(v["params"], "uniModTone", 0.5);
    item.uniModFeedback = num(v["params"], "uniModFeedback", 0.0);
    item.uniModSpread = num(v["params"], "uniModSpread", 0.5);
    item.uniModWidth = num(v["params"], "uniModWidth", 0.5);
    item.uniModMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(UniMod::kNumModes) - 1.0,
        num(v["params"], "uniModMode", 0)));
    item.uniModSpeedDiv2 = juce::jlimit(0.0, 1.0, num(v["params"], "uniModSpeedDiv2", 0)) >= 0.5 ? 1 : 0;
    item.uniModBig = juce::jlimit(0.0, 1.0, num(v["params"], "uniModBig", 0)) >= 0.5 ? 1 : 0;
    // June Chorus block controls: 0..1 fractions (the rates are a straight-Hz
    // face, mirroring ChainBlock.h) so the displayed knob values survive
    // UiClock resync.
    item.juneChorusC1Enable = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC1Enable", 1.0));
    item.juneChorusC2Enable = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC2Enable", 0.0));
    item.juneChorusC1Rate = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC1Rate", 0.5));
    item.juneChorusC2Rate = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC2Rate", 0.83));
    item.juneChorusDepth = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusDepth", 0.5));
    item.juneChorusC1Time = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC1Time", 0.35));
    item.juneChorusC2Time = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC2Time", 0.35));
    item.juneChorusC1Tone = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC1Tone", 0.87));
    item.juneChorusC2Tone = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC2Tone", 0.87));
    item.juneChorusFeedback = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusFeedback", 0.0));
    item.juneChorusWidth = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusWidth", 0.5));
    item.juneChorusC1Level = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC1Level", 0.5));
    item.juneChorusC2Level = juce::jlimit(0.0, 1.0, num(v["params"], "juneChorusC2Level", 0.5));
    item.juneChorusMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(JuneChorus::kNumModes) - 1.0,
        num(v["params"], "juneChorusMode", 0)));
    item.vibratoRate = juce::jlimit(0.0, 1.0, num(v["params"], "vibratoRate", 0.5));
    item.vibratoDepth = juce::jlimit(0.0, 1.0, num(v["params"], "vibratoDepth", 0.5));
    item.vibratoTime = juce::jlimit(0.0, 1.0, num(v["params"], "vibratoTime", 0.4));
    item.vibratoSpread = juce::jlimit(0.0, 1.0, num(v["params"], "vibratoSpread", 0.0));
    item.vibratoTone = juce::jlimit(0.0, 1.0, num(v["params"], "vibratoTone", 0.5));
    item.vibratoFeedback = juce::jlimit(0.0, 1.0, num(v["params"], "vibratoFeedback", 0.0));
    item.vibratoMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(Vibrato::kNumModes) - 1.0,
        num(v["params"], "vibratoMode", 0)));
    item.phaserRate = juce::jlimit(0.0, 1.0, num(v["params"], "phaserRate", 0.5));
    item.phaserDepth = juce::jlimit(0.0, 1.0, num(v["params"], "phaserDepth", 0.55));
    item.phaserFeedback = juce::jlimit(0.0, 1.0, num(v["params"], "phaserFeedback", 0.5));
    item.phaserTone = juce::jlimit(0.0, 1.0, num(v["params"], "phaserTone", 0.6));
    item.phaserMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(Phaser::kNumModes) - 1.0,
        num(v["params"], "phaserMode", 0)));
    item.autoWahSensitivity = juce::jlimit(0.0, 1.0, num(v["params"], "autowahSensitivity", 0.60));
    item.autoWahAttack = juce::jlimit(0.0, 1.0, num(v["params"], "autowahAttack", 0.5));
    item.autoWahRelease = juce::jlimit(0.0, 1.0, num(v["params"], "autowahRelease", 0.4621316888892222));
    item.autoWahMinFreq = juce::jlimit(0.0, 1.0, num(v["params"], "autowahMinFreq", 0.4259687322722811));
    item.autoWahMaxFreq = juce::jlimit(0.0, 1.0, num(v["params"], "autowahMaxFreq", 0.6431664947275296));
    item.autoWahResonance = juce::jlimit(0.0, 1.0, num(v["params"], "autowahResonance", 0.7560699358096267));
    item.autoWahMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(AutoWah::kNumModes) - 1.0,
        num(v["params"], "autowahMode", 2)));  // fallback = the Quack default (2026-12-15 ruling)
    item.autoWahDirection = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(AutoWah::kNumDirections) - 1.0,
        num(v["params"], "autowahDirection", 0)));
    item.bbdChorusMix = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusMix", 0.5));
    item.bbdChorusDelay = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusDelay", 0.12));
    item.bbdChorusRegen = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusRegen", 0.08));
    item.bbdChorusStages = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusStages", 0.25));
    item.bbdChorusWave = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusWave", 0.0));
    item.bbdChorusSlowRate = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusSlowRate", 0.35));
    item.bbdChorusFastRate = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusFastRate", 0.3));
    item.bbdChorusDepth = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusDepth", 0.5));
    item.bbdChorusDetune = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusDetune", 0.0));
    item.bbdChorusAA = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusAA", 0.4));
    item.bbdChorusLpfFreq = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusLpfFreq", 0.4));
    item.bbdChorusLpfQ = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusLpfQ", 0.65));
    item.bbdChorusWidth = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusWidth", 0.5));
    item.bbdChorusClarity = juce::jlimit(0.0, 1.0, num(v["params"], "bbdChorusClarity", 0.0));
    item.bbdChorusClean = (num(v["params"], "bbdChorusClean", 1.0) > 0.5) ? 1.0 : 0.0;
    item.bbdChorusMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(BbdChorus::kNumModes) - 1.0,
        num(v["params"], "bbdChorusMode", 0)));
    // C-1 Chorus (EffectKind::C1Chorus): the defaults here MUST equal the
    // ChainBlock.h + C1Chorus.h NSDMI (house rule; the block Mix rides the
    // standard params.mix path, not a c1 key).
    item.c1ChorusLevel = juce::jlimit(0.0, 1.0, num(v["params"], "c1ChorusLevel", 0.5));
    item.c1ChorusIntensity = juce::jlimit(0.0, 1.0, num(v["params"], "c1ChorusIntensity", 0.5));
    item.c1ChorusVibDepth = juce::jlimit(0.0, 1.0, num(v["params"], "c1ChorusVibDepth", 0.5));
    item.c1ChorusVibRate = juce::jlimit(0.0, 1.0, num(v["params"], "c1ChorusVibRate", 0.5));
    // Continuous 0..1 since the spread-knob wave (spec spc-1797562717247):
    // parse the true fraction (the old >0.5 quantization was the On/Off
    // toggle's carrier law). Default 1 = hard dry-left/wet-right.
    item.c1ChorusStereoSpread =
        juce::jlimit(0.0, 1.0, num(v["params"], "c1ChorusStereoSpread", 1.0));
    // The 2026-12 eight-mode wave widened this clamp 0..1 -> 0..kNumModes-1
    // (the BbdChorus idiom above): the old-world values 0/1 load unchanged;
    // out-of-range ints clamp to the new envelope instead of silently folding
    // every mode > 1 back into Vibrato.
    item.c1ChorusMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(C1Chorus::kNumModes) - 1.0,
        num(v["params"], "c1ChorusMode", 0)));
    // Stress-8 (EffectKind::Stress8): the 17-carrier load (mirrors the
    // ChainBlock.h + Stress8DSP.h NSDMI defaults -- the 2026-12 input
    // redesign's trim 0 dB centre / drive +14 dB; the block Mix rides the
    // standard params.mix path, not a stress8 key).
    item.stress8InputGain = juce::jlimit(0.0, 1.0, num(v["params"], "stress8InputGain", stress8::kS8GainDefaultFace));
    item.stress8Threshold = juce::jlimit(0.0, 1.0, num(v["params"], "stress8Threshold", 0.55));
    item.stress8Attack = juce::jlimit(0.0, 1.0, num(v["params"], "stress8Attack", 0.5));
    item.stress8Release = juce::jlimit(0.0, 1.0, num(v["params"], "stress8Release", 0.5));
    item.stress8Hpf = juce::jlimit(0.0, 1.0, num(v["params"], "stress8Hpf", 0.0));
    item.stress8OutputGain = juce::jlimit(0.0, 1.0, num(v["params"], "stress8OutputGain", 0.5));
    item.stress8EqLowGain = juce::jlimit(0.0, 1.0, num(v["params"], "stress8EqLowGain", 0.5));
    item.stress8EqLowFreq = juce::jlimit(0.0, 1.0, num(v["params"], "stress8EqLowFreq", 0.465));
    item.stress8EqMidGain = juce::jlimit(0.0, 1.0, num(v["params"], "stress8EqMidGain", 0.5));
    item.stress8EqMidFreq = juce::jlimit(0.0, 1.0, num(v["params"], "stress8EqMidFreq", 0.5));
    item.stress8EqMidQ = juce::jlimit(0.0, 1.0, num(v["params"], "stress8EqMidQ", 0.143));
    item.stress8EqHighGain = juce::jlimit(0.0, 1.0, num(v["params"], "stress8EqHighGain", 0.5));
    item.stress8EqHighFreq = juce::jlimit(0.0, 1.0, num(v["params"], "stress8EqHighFreq", 0.667));
    // The input trim (append-only carrier): a pre-redesign save carries no key
    // -> it parses at the 0 dB centre face.
    item.stress8InputTrim = juce::jlimit(0.0, 1.0, num(v["params"], "stress8InputTrim", stress8::kS8InputTrimDefaultFace));
    // LEGACY carrier: the engine always links; loaded for state completeness.
    item.stress8StereoLink = juce::jlimit(0.0, 1.0, num(v["params"], "stress8StereoLink", 1.0));
    item.stress8Ratio = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(Stress8DSP::kNumRatios) - 1.0,
        num(v["params"], "stress8Ratio", 0)));
    item.stress8DetectorMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(Stress8DSP::kNumDetectorModes) - 1.0,
        num(v["params"], "stress8DetectorMode", 0)));
    item.stress8AudioMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(Stress8DSP::kNumAudioModes) - 1.0,
        num(v["params"], "stress8AudioMode", 0)));
    // The dynamics axis (append-only carrier): a pre-wave-2 save carries no
    // key -> it parses at Feed (the classic feedforward law).
    item.stress8DynamicsMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(Stress8DSP::kNumDynamicsModes) - 1.0,
        num(v["params"], "stress8DynamicsMode", 0)));
    // AmpSpring (EffectKind::AmpSpring): the 14-carrier pack; a save from
    // before the kind existed carries no keys -> every carrier parses at the
    // CURRENT factory default (house rule: match ChainBlock.h +
    // AmpSpringDSP.h -- the quiet/unity operating point).
    // In-law migration (the same ampSpringInLawV1 marker ProcessorState
    // stamps): JSON carrying the OLD unipolar 0..+24 drive face (key present,
    // marker absent) remaps affinely onto the bipolar -24..+24 In face
    // (f' = 0.5 + f/2 preserves every saved setting's dB; the old clean 0.0
    // lands on the new centre 0.5 = 0 dB). A MISSING key is the fresh-insert
    // fallback -- it seeds the current default, no remap.
    {
      const double storedIn = num(v["params"], "ampSpringDrive", -1.0);
      if (storedIn < 0.0) {
        item.ampSpringDrive = ampspring::kASDriveDefaultFace;
      } else {
        const bool legacyDrive = num(v["params"], "ampSpringInLawV1", 0.0) < 0.5;
        item.ampSpringDrive = legacyDrive
            ? juce::jlimit(0.0, 1.0, 0.5 + juce::jlimit(0.0, 1.0, storedIn) * 0.5)
            : juce::jlimit(0.0, 1.0, storedIn);
      }
    }
    item.ampSpringHpf = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringHpf", 0.0));
    item.ampSpringLpf = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringLpf", 1.0));
    item.ampSpringPreampType = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(AmpSpringDSP::kNumPreampTypes) - 1.0,
        num(v["params"], "ampSpringPreampType", ampspring::kASPreampTypeDefault)));
    item.ampSpringPredelay = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringPredelay", 0.0));
    item.ampSpringTension = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringTension", 0.5));
    item.ampSpringDecay = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringDecay", 0.5));
    item.ampSpringExcitation = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringExcitation", 0.35));
    item.ampSpringWidth = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringWidth", 1.0));
    item.ampSpringDucking = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringDucking", 0.0));
    item.ampSpringMid = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringMid", 0.5));
    item.ampSpringPresence = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringPresence", 0.0));
    item.ampSpringVolume = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringVolume", 0.5));
    item.ampSpringModel = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(AmpSpringDSP::kNumModels) - 1.0,
        num(v["params"], "ampSpringModel", ampspring::kASModelDefault)));
    item.ampSpringMixMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(AmpSpringDSP::kNumMixModes) - 1.0,
        num(v["params"], "ampSpringMixMode", 1)));
    // Back-compat: pre-mod projects carry no ampSpringModRate/Depth key ->
    // both parse to 0 (the mod OFF), so an old project's sound is unchanged.
    item.ampSpringModRate = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringModRate", 0.0));
    item.ampSpringModDepth = juce::jlimit(0.0, 1.0, num(v["params"], "ampSpringModDepth", 0.0));
    // EpTape (EffectKind::EpTape): the 18-carrier pack; a save from before
    // the kind existed carries no keys -> every carrier parses at the
    // CURRENT factory default (house rule: match ChainBlock.h +
    // EpTapeDSP.h -- the quiet/unity operating point). Without these reads
    // the knob display snaps back on every UiClock resync (the parse drops
    // unread params; lessons.md 2026-11-24).
    item.epTapeDelay = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeDelay", eptape::kEpDelayDefaultFace));
    item.epTapeSustain = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeSustain", eptape::kEpSustainDefaultFace));
    item.epTapeRecord = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeRecord", eptape::kEpRecordDefaultFace));
    item.epTapeVolume = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeVolume", eptape::kEpVolumeDefaultFace));
    item.epTapeBass = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeBass", eptape::kEpBassDefaultFace));
    item.epTapeTreble = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeTreble", eptape::kEpTrebleDefaultFace));
    item.epTapeVarispeed = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeVarispeed", eptape::kEpVarispeedDefaultFace));
    item.epTapeNoise = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeNoise", eptape::kEpNoiseDefaultFace));
    item.epTapeDucking = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeDucking", eptape::kEpDuckingDefaultFace));
    item.epTapeAge = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeAge", eptape::kEpAgeDefaultFace));
    item.epTapeInGain = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeInGain", eptape::kEpInDefaultFace));
    item.epTapeOutGain = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeOutGain", eptape::kEpOutDefaultFace));
    item.epTapeMix = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeMix", eptape::kEpMixDefaultFace));
    item.epTapeMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(EpTapeDSP::kNumModes) - 1.0,
        num(v["params"], "epTapeMode", eptape::kEpModeDefault)));
    item.epTapePreampType = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(EpTapeDSP::kNumPreampTypes) - 1.0,
        num(v["params"], "epTapePreampType", eptape::kEpPreampTypeDefault)));
    item.epTapeMid = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeMid", eptape::kEpMidDefaultFace));
    item.epTapeWow = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeWow", eptape::kEpWowDefaultFace));
    item.epTapeFlutter = juce::jlimit(0.0, 1.0, num(v["params"], "epTapeFlutter", eptape::kEpFlutterDefaultFace));
    item.epTapeHead1 = num(v["params"], "epTapeHead1", eptape::kEpHead1Default);
    item.epTapeHead2 = num(v["params"], "epTapeHead2", eptape::kEpHead2Default);
    item.epTapeHead3 = num(v["params"], "epTapeHead3", eptape::kEpHead3Default);
    // Parse fallbacks carry the CURRENT factory defaults (2026-12 wave: Time
    // 1 270 ms, feedback 0.30, vint 1 + its latch set 24k/12-bit/80 Hz) --
    // house rule: every default site matches ChainBlock.h + RackDelay.h.
    item.rackDelayTime = num(v["params"], "rackDelayTime", 260.0 / 1490.0);
    // Back-compat: pre-level1 saves carry no property -> level1 loads 1.0
    // (100%), so 1.0f * r1 == r1 keeps an old chain bit-identical.
    item.rackDelayLevel1 = num(v["params"], "rackDelayLevel1", 1.0);
    item.rackDelayFeedback = num(v["params"], "rackDelayFeedback", 0.30);
    item.rackDelayDrive = num(v["params"], "rackDelayDrive", 0.0);
    item.rackDelayHigh = num(v["params"], "rackDelayHigh", 1.0 / 3.0);
    item.rackDelayDark = num(v["params"], "rackDelayDark", 0.7);
    item.rackDelayBits = num(v["params"], "rackDelayBits", 1.0);
    item.rackDelayWidth = num(v["params"], "rackDelayWidth", 0.5);
    item.rackDelayTime2 = num(v["params"], "rackDelayTime2", 503.0 / 1490.0);
    item.rackDelayLevel2 = num(v["params"], "rackDelayLevel2", 1.0);
    // Back-compat: pre-button saves carry no property -> tap1 ON (1), tap2
    // OFF (0) (level2 defaults to 0, so old chains are sonically unchanged).
    item.rackDelayTap1 = juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayTap1", 1.0));
    item.rackDelayTap2 = juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayTap2", 0.0));
    // Back-compat: pre-third-tap saves carry no property -> time3 = 743 ms,
    // level3 = 1.0, tap3 OFF (0) (T3 gated, so old chains are bit-identical).
    item.rackDelayTime3 = num(v["params"], "rackDelayTime3", 733.0 / 1490.0);
    item.rackDelayLevel3 = num(v["params"], "rackDelayLevel3", 1.0);
    item.rackDelayTap3 = juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayTap3", 0.0));
    // Back-compat: pre-2x/48k/mod saves carry no property -> 2x OFF, 24 kHz
    // (the vint latch set), modRate 0.05 Hz, modDepth 0.05.
    item.rackDelayTime2x = juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayTime2x", 0.0));
    item.rackDelayRate48 = juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayRate48", 0.0));
    item.rackDelayModRate = juce::jlimit(0.01, 1.0, num(v["params"], "rackDelayModRate", 0.05));
    item.rackDelayModDepth = juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayModDepth", 0.05));
    // Back-compat: pre-noise saves carry no property -> noise 0 (OFF -- the
    // dither path generates nothing).
    item.rackDelayNoise = juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayNoise", 0.0));
    // Back-compat: pre-Vint saves carry no property -> vint loads ON (1 = the
    // factory default) together with its latch set (24k/12-bit/80 Hz above).
    item.rackDelayVint = juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayVint", 1.0));
    // Back-compat: pre-mode-wave saves carry no property -> mode 0 (Standard,
    // the bit-identical original law) + PP off. The mode clamps to the enum
    // range on EVERY load path (the APPEND-ONLY save contract).
    item.rackDelayMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(RackDelay::kNumModes) - 1.0,
        num(v["params"], "rackDelayMode", 0)));
    item.rackDelayPingPong =
        juce::jlimit(0.0, 1.0, num(v["params"], "rackDelayPingPong", 0.0));
    item.overdriveMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(Overdrive::kNumModes) - 1.0,
        num(v["params"], "overdriveMode", 0)));
    item.overdriveDrive = num(v["params"], "overdriveDrive", 0.5);
    item.overdriveTone = num(v["params"], "overdriveTone", 0.5);
    item.overdriveLevel = num(v["params"], "overdriveLevel", 0.5);
    item.retroReverbMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(RetroReverb::kNumModes) - 1.0,
        num(v["params"], "retroReverbMode", 0)));
    item.retroReverbDecay = num(v["params"], "retroReverbDecay", 0.5);
    item.retroReverbPre = num(v["params"], "retroReverbPre", 0.2);
    item.retroReverbDiffusion = num(v["params"], "retroReverbDiffusion", 0.15);
    item.retroReverbCrossover = num(v["params"], "retroReverbCrossover", 0.5);
    item.retroReverbTreble = num(v["params"], "retroReverbTreble", 0.5);
    item.retroReverbMid = num(v["params"], "retroReverbMid", 0.5);
    item.retroReverbBass = num(v["params"], "retroReverbBass", 0.5);
    item.retroReverbModRate = num(v["params"], "retroReverbModRate", 0.25);
    item.retroReverbModDepth = num(v["params"], "retroReverbModDepth", 0.4);
    item.retroReverbDirt = num(v["params"], "retroReverbDirt", 0.0);
    item.retroReverbWidth = num(v["params"], "retroReverbWidth", 0.5);
    item.retroReverbAlt = num(v["params"], "retroReverbAlt", 0.0);
    // RackReverb block controls: the 6-preset selector (a preset loader) +
    // the 9 continuous fields (defaults = the mode-5 Hall preset values) +
    // the character controls (bit-identity defaults).
    item.rackReverbMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(RackReverb::kNumModes) - 1.0,
        num(v["params"], "rackReverbMode", 5)));
    item.rackReverbDecay = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbDecay", 0.7571));
    item.rackReverbDamp = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbDamp", 0.5));
    item.rackReverbPre = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbPre", 0.3125));
    item.rackReverbDiffuse = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbDiffuse", 0.55));
    item.rackReverbEarly = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbEarly", 0.22));
    item.rackReverbLate = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbLate", 0.2));
    item.rackReverbSize = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbSize", 0.3714));
    item.rackReverbBits = juce::jlimit(0.0, 3.0, num(v["params"], "rackReverbBits", 3.0));
    item.rackReverbNoise = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbNoise", 0.0));
    item.rackReverbDark = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbDark", 0.16667));
    item.rackReverbHp = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbHp", 0.15));
    item.rackReverbDrive = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbDrive", 0.0));
    item.rackReverbWidth = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbWidth", 0.5));
    item.rackReverbRate48 = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbRate48", 1.0));
    item.rackReverbModRate = juce::jlimit(0.01, 1.0, num(v["params"], "rackReverbModRate", 0.05));
    item.rackReverbModDepth = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbModDepth", 0.0));
    // Back-compat: pre-Vint saves carry no property -> vint loads OFF (0 =
    // hi-fi), so a chain saved before the latch exists reads the hi-fi default.
    item.rackReverbVint = juce::jlimit(0.0, 1.0, num(v["params"], "rackReverbVint", 0.0));
    // StudioCompressor block controls (params), all 0..1 except mode.
    item.studioCompressorMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(StudioCompressor::kNumModes) - 1.0,
        num(v["params"], "studioCompressorMode", 0)));
    item.studioCompressorThreshold = num(v["params"], "studioCompressorThreshold", 0.5);
    // Ratio/Attack/Release parse fallbacks == the chain defaults (ChainBlock.h:
    // RIGHT end 1.0 = the original behaviour, re-seeded on mode change) --
    // house rule: engine-defaults == chain-defaults == ChainState parse
    // defaults (ProcessorState.cpp).
    item.studioCompressorRatio = num(v["params"], "studioCompressorRatio", 1.0);
    item.studioCompressorAttack = num(v["params"], "studioCompressorAttack", 1.0);
    item.studioCompressorRelease = num(v["params"], "studioCompressorRelease", 1.0);
    item.studioCompressorMakeup = num(v["params"], "studioCompressorMakeup", 0.5);
    item.studioCompressorMix = num(v["params"], "studioCompressorMix", 1.0);
    item.studioCompressorKnee = num(v["params"], "studioCompressorKnee", 0.0);
    item.studioCompressorDrive = num(v["params"], "studioCompressorDrive", 0.0);
    item.studioCompressorSag = num(v["params"], "studioCompressorSag", 0.0);
    item.studioCompressorZeroLatency = num(v["params"], "studioCompressorZeroLatency", 1.0);
    item.studioCompressorScHp = num(v["params"], "studioCompressorScHp", 0.0);
    item.studioCompressorEqLowFreq = num(v["params"], "studioCompressorEqLowFreq", 0.465);
    item.studioCompressorEqLowGain = num(v["params"], "studioCompressorEqLowGain", 0.5);
    item.studioCompressorEqMidFreq = num(v["params"], "studioCompressorEqMidFreq", 0.5);
    item.studioCompressorEqMidGain = num(v["params"], "studioCompressorEqMidGain", 0.5);
    item.studioCompressorEqMidQ = num(v["params"], "studioCompressorEqMidQ", 0.143);
    item.studioCompressorEqHighFreq = num(v["params"], "studioCompressorEqHighFreq", 0.667);
    item.studioCompressorEqHighGain = num(v["params"], "studioCompressorEqHighGain", 0.5);
    item.studioCompressorHighQuality = num(v["params"], "studioCompressorHighQuality", 0.0);
    // Three-way latency mode (0 = None, 1 = Stan (default), 2 = HQ). Missing or
    // any value outside the three states is unknown: both fall back to Stan.
    {
      const double latencyMode = num(v["params"], "studioCompressorLatencyMode", 1.0);
      item.studioCompressorLatencyMode =
          std::isfinite(latencyMode) && latencyMode >= 0.0 && latencyMode <= 2.0 ? latencyMode : 1.0;
    }
    // StudioReverb block controls (params), all 0..1 except mode (same law
    // as the retroreverb block above: without these every resync would snap
    // the knobs back to the struct defaults).
    item.studioReverbMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(StudioReverb::kNumModes) - 1.0,
        num(v["params"], "studioReverbMode", 0)));
    item.studioReverbDecay = num(v["params"], "studioReverbDecay", 0.5);
    item.studioReverbPre = num(v["params"], "studioReverbPre", 0.2);
    item.studioReverbSize = num(v["params"], "studioReverbSize", 0.5);
    item.studioReverbDiffusion = num(v["params"], "studioReverbDiffusion", 0.5);
    item.studioReverbLoCut = num(v["params"], "studioReverbLoCut", 0.0);
    item.studioReverbHiCut = num(v["params"], "studioReverbHiCut", 1.0);
    item.studioReverbTone = num(v["params"], "studioReverbTone", 0.5);
    item.studioReverbWidth = num(v["params"], "studioReverbWidth", 0.5);
    item.studioReverbModRate = num(v["params"], "studioReverbModRate", srverbVoice0ModRate01());
    item.studioReverbModDepth = num(v["params"], "studioReverbModDepth", srverbVoice0ModDepth01());
    item.studioReverbDuck = num(v["params"], "studioReverbDuck", 0.0);
    item.studioReverbSpace = juce::jlimit(0.0, 2.0, num(v["params"], "studioReverbSpace", 1.0));
    item.chorusRateHz = num(v["params"], "chorusRateHz", 0.8);
    item.chorusDepthMs = num(v["params"], "chorusDepthMs", 1.5);
    item.chorusSpread = num(v["params"], "chorusSpread", 1.0);
    item.chorusTone = num(v["params"], "chorusTone", num(v["params"], "chorusToneDb", 0.0));  // REAL dB; 0 = flat
    { // dual-key (5-shape since 2026-10-05): *V2 wins when present and numeric
        const juce::var wx = v["params"]["chorusWaveV2"];
        const double w2 = (wx.isDouble() || wx.isInt()) ? static_cast<double>(wx) : -1.0;
        item.chorusWave = (w2 >= 0.0)
                              ? lfoWaveV2FromStore(static_cast<int>(w2))
                              : lfoWaveLegacyFromStore(
                                    static_cast<int>(num(v["params"], "chorusWave", 0)));
      }
    item.tremoloRateHz = num(v["params"], "tremoloRateHz", 5.0);
    item.tremoloDepth = num(v["params"], "tremoloDepth", 0.5);
    item.tremoloTone = num(v["params"], "tremoloTone", 0.0);      // REAL dB; 0 = flat
    item.tremoloSpread = num(v["params"], "tremoloSpread", 0.0);  // 0 = mono (original)
    { // dual-key (5-shape since 2026-10-05): *V2 wins when present and numeric
        const juce::var wx = v["params"]["tremoloWaveV2"];
        const double w2 = (wx.isDouble() || wx.isInt()) ? static_cast<double>(wx) : -1.0;
        item.tremoloWave = (w2 >= 0.0)
                               ? lfoWaveV2FromStore(static_cast<int>(w2))
                               : lfoWaveLegacyFromStore(
                                     static_cast<int>(num(v["params"], "tremoloWave", 0)));
      }
    item.ampTremoloStyle = (int)num(v["params"], "ampTremoloStyle", 0);
    item.ampTremoloRateHz = num(v["params"], "ampTremoloRateHz", 4.0);
    item.ampTremoloDepth = num(v["params"], "ampTremoloDepth", 0.5);
    item.ampTremoloGainDb = num(v["params"], "ampTremoloGainDb", 0.0);  // REAL dB; 0 = unity
    item.waveLevel = num(v["params"], "waveLevel", 0.25);  // new kind: no dual-key
    item.waveShape = (int)num(v["params"], "waveShape", 0);
    item.waveMode = (int)num(v["params"], "waveMode", 1);
    item.waveBurstRate = num(v["params"], "waveBurstRate", 2.0);
    item.waveBurstMs = num(v["params"], "waveBurstMs", 200.0);
    item.volume = num(v["params"], "volume", 0.5);
    item.compRatio = num(v["params"], "compRatio", 4.0);
    item.compAttackMs = num(v["params"], "compAttackMs", 10.0);
    item.compReleaseMs = num(v["params"], "compReleaseMs", 150.0);
    item.compToneDb = num(v["params"], "compToneDb", 0.0);
    item.compScHpHz = num(v["params"], "compScHpHz", 100.0);
    item.compThresholdDb = num(v["params"], "compThresholdDb", -18.0);
    item.compMode = num(v["params"], "compMode", 0);
    item.compType = num(v["params"], "compType", 0);
    item.compMbc = boolean(v["params"], "compMbc", false);
    item.compClip = num(v["params"], "compClip", 1.0);
    item.compKnee = num(v["params"], "compKnee", 6.0);
    item.reverbDecayMs = num(v["params"], "reverbDecayMs", 1200.0);
    item.reverbPreMs = num(v["params"], "reverbPreMs", 0.0);
    item.reverbTone = num(v["params"], "reverbTone", 0.4);
    item.reverbSize = num(v["params"], "reverbSize", 0.6);
    item.reverbWidth = num(v["params"], "reverbWidth", 1.0);
    item.reverbDry = num(v["params"], "reverbDry", 0.5);
    // Mode-order v2 (Plate 0) migration: presets saved under the old order
    // (Digital 0, Spring 1, Plate 2, Room 3, Chamber 4, Hall 5 — pre the v2
    // marker) remap 0->5, 1->1, 2->0, 3->2, 4->3, 5->4.
    {
      const bool v2 = boolean(v["params"], "reverbModeOrderV1", false);
      int rvm = static_cast<int>(num(v["params"], "reverbMode", 0));
      if (!v2)
        rvm = (rvm == 0) ? 5 : (rvm == 2) ? 0 : (rvm == 3) ? 2 : (rvm == 4) ? 3 : (rvm == 5) ? 4 : rvm;
      item.reverbMode = juce::jlimit(0, Reverb::kNumModes - 1, rvm);
    }
    item.reverbType0 = num(v["params"], "reverbType0", 0);
    item.reverbType1 = num(v["params"], "reverbType1", 0);
    item.reverbType2 = num(v["params"], "reverbType2", 0);
    item.reverbType3 = num(v["params"], "reverbType3", 0);
    item.reverbType4 = num(v["params"], "reverbType4", 0);
    item.reverbType5 = num(v["params"], "reverbType5", 0);
    item.reverbDensity = num(v["params"], "reverbDensity", 0.0);
    item.reverbMod = num(v["params"], "reverbMod", 0.0);
    item.reverbSharedMod = num(v["params"], "reverbSharedMod", 0.0);
    item.reverbWave = static_cast<int>(num(v["params"], "reverbWave", 0));
    item.reverbSprings = num(v["params"], "reverbSprings", 0.4);
    item.reverbSag = num(v["params"], "reverbSag", 0.4);
    item.reverbBright = num(v["params"], "reverbBright", 0.5);
    item.reverbBloom = num(v["params"], "reverbBloom", 0.5);
    item.reverbEarly = num(v["params"], "reverbEarly", 0.5);
    item.reverbAir = num(v["params"], "reverbAir", 0.3);
    item.reverbVolley = num(v["params"], "reverbVolley", 0.4);
    item.reverbBass = num(v["params"], "reverbBass", 0.6);
    item.reverbBuild = num(v["params"], "reverbBuild", 0.6);
    item.reverbSpace = num(v["params"], "reverbSpace", 0.7);
    item.reverbLoCut = num(v["params"], "reverbLoCut", 0.0);
    // Spring Reverb block controls (params), all 0..1.
    item.springSize = num(v["params"], "springSize", 0.5);
    item.springResonance = num(v["params"], "springResonance", 0.65);
    item.springDamping = num(v["params"], "springDamping", 0.4);
    item.springCoupling = num(v["params"], "springCoupling", 0.2);
    item.springSpread = num(v["params"], "springSpread", 0.2);
    item.springPitch = num(v["params"], "springPitch", 0.5);
    item.springCoils = num(v["params"], "springCoils", 0.167);
    item.springStages = num(v["params"], "springStages", 0.12);
    item.springModRate = num(v["params"], "springModRate", 0.0);
    item.springModDepth = num(v["params"], "springModDepth", 0.4);
    item.springWidth = num(v["params"], "springWidth", 0.5);
    // The mode selector (the SpringReverb::Mode enum; the rackReverbMode clamp
    // idiom). Without it the UI deserializer left ChainItem.springReverbMode
    // at its struct default, so a saved Classic/Lush project resynced the
    // mode line back to Standard.
    item.springReverbMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(SpringReverb::kNumModes) - 1.0,
        num(v["params"], "springReverbMode", 0)));
    // Ocean Reverb block controls (params), all 0..1 (mirrors the spring block
    // above). Without these the UI deserializer left ChainItem.ocean* at their
    // struct defaults, so every resync snapped the knobs back even though the
    // DSP held the real value (sound changed, display reset).
    item.oceanSize = num(v["params"], "oceanSize", 0.5);
    item.oceanFeedback = num(v["params"], "oceanFeedback", 0.58);
    item.oceanDamping = num(v["params"], "oceanDamping", 0.3);
    item.oceanLoCut = num(v["params"], "oceanLoCut", 0.1);
    item.oceanPreDiffuse = num(v["params"], "oceanPreDiffuse", 0.65);
    item.oceanTankDiffuse = num(v["params"], "oceanTankDiffuse", 0.53);
    item.oceanModRate = num(v["params"], "oceanModRate", 0.48);
    item.oceanModDepth = num(v["params"], "oceanModDepth", 0.08);
    item.oceanSpread = num(v["params"], "oceanSpread", 0.5);
    item.oceanBloom = num(v["params"], "oceanBloom", 0.5);
    // The mode selector (the OceanReverb::Mode enum; the springReverbMode
    // clamp idiom above). Default 0 = kHall: a save from before the mode
    // axis existed keeps rendering the hall law.
    item.oceanReverbMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(OceanReverb::kNumModes) - 1.0,
        num(v["params"], "oceanReverbMode", 0)));
    // FET Compressor block controls (params), all 0..1 (same law as the ocean
    // block above: without these every resync would snap the knobs back).
    item.fetRatio = num(v["params"], "fetRatio", 0.2);  // 4:1 detent (canonical default, mirrors ChainBlock.h)
    item.fetThreshold = num(v["params"], "fetThreshold", 4.0 / 9.0);
    item.fetAttack = num(v["params"], "fetAttack", 4.0 / 6.0);
    item.fetRelease = num(v["params"], "fetRelease", 3.0 / 6.0);
    item.fetSag = num(v["params"], "fetSag", 0.0);
    item.fetScHp = num(v["params"], "fetScHp", 0.393);
    item.fetScLp = num(v["params"], "fetScLp", 1.0);
    item.fetBody = num(v["params"], "fetBody", 0.5);
    item.fetMid = num(v["params"], "fetMid", 0.5);
    item.fetPresence = num(v["params"], "fetPresence", 0.5);
    item.fetSat = num(v["params"], "fetSat", 0.5);
    // The three-axis contract (the oceanReverbMode clamp idiom above): a save
    // from before the axes existed parses at the defaults (Classic / Linked /
    // Studio).
    item.fetDetect = juce::jlimit(0.0, 1.0, num(v["params"], "fetDetect", 0));
    item.fetMode = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(FetCompressor::kNumCircuitModes) - 1.0,
        num(v["params"], "fetMode", 0)));
    item.fetPreset = static_cast<int>(juce::jlimit(
        0.0, static_cast<double>(FetCompressor::kNumPresets) - 1.0,
        num(v["params"], "fetPreset", 0)));
    // Convolution block controls (params) + loaded IR name (block top level).
    item.convGain = num(v["params"], "convGain", 0.5);
    item.convDry = num(v["params"], "convDry", 0.5);
    item.convWidth = num(v["params"], "convWidth", 0.5);
    item.convWidthMono = num(v["params"], "convWidthMono", 0.0);
    item.convWidthStereo = num(v["params"], "convWidthStereo", 0.5);
    item.convIrChannels = (int)num(v["params"], "convIrChannels", 0);
    item.convStartS = num(v["params"], "convStartS", 0.0);
    item.convEndS = num(v["params"], "convEndS", 0.0);
    item.convPitch = num(v["params"], "convPitch", 0.5);
    item.convPreMs = num(v["params"], "convPreMs", 0.0);
    item.convFadeIn = num(v["params"], "convFadeIn", 0.0);
    item.convFadeOut = num(v["params"], "convFadeOut", 0.0);
    item.convInCurve = num(v["params"], "convInCurve", 0.5);
    item.convOutCurve = num(v["params"], "convOutCurve", 0.5);
    item.convMod = num(v["params"], "convMod", 0.0);
    item.convIrName = str(v, "convIrName", "");
    item.convIrPath = str(v, "convIrPath", "");
    item.convIrLoaded = boolean(v, "convIrLoaded", false);
    item.convSeconds = num(v, "convSeconds", 0.0);
    item.convRawSeconds = num(v, "convRawSeconds", 0.0);
    // Cabinet block controls (params) + two IR slots' identity (item level).
    item.cabBlend = num(v["params"], "cabBlend", 0.5);  // Audit W2-6: fresh-block law (ChainBlock cabBlend = 0.5)
    item.cabAutoAlign = boolean(v["params"], "cabAutoAlign", true);
    item.cabLevelA = num(v["params"], "cabLevelA", 0.5);
    item.cabLevelB = num(v["params"], "cabLevelB", 0.5);
    item.cabPanA = num(v["params"], "cabPanA", 0.5);
    item.cabPanB = num(v["params"], "cabPanB", 0.5);
    item.cabSmoothA = num(v["params"], "cabSmoothA", 1.0);
    item.cabSmoothB = num(v["params"], "cabSmoothB", 1.0);
    item.cabLpA = num(v["params"], "cabLpA", 1.0);
    item.cabLpB = num(v["params"], "cabLpB", 1.0);
    item.cabHpA = num(v["params"], "cabHpA", 0.0);
    item.cabHpB = num(v["params"], "cabHpB", 0.0);
    item.cabLowA = num(v["params"], "cabLowA", 0.5);
    item.cabLowB = num(v["params"], "cabLowB", 0.5);
    item.cabMidA = num(v["params"], "cabMidA", 0.5);
    item.cabMidB = num(v["params"], "cabMidB", 0.5);
    item.cabHighA = num(v["params"], "cabHighA", 0.5);
    item.cabHighB = num(v["params"], "cabHighB", 0.5);
    item.cabPunchA = num(v["params"], "cabPunchA", 0.0);
    item.cabPunchB = num(v["params"], "cabPunchB", 0.0);
    item.cabPhaseTimeA = juce::jlimit(0.0, 3.0, num(v["params"], "cabPhaseTimeA", 0.0));
    item.cabPhaseTimeB = juce::jlimit(0.0, 3.0, num(v["params"], "cabPhaseTimeB", 0.0));
    item.cabIrNameA = str(v, "cabIrNameA", "");
    item.cabIrNameB = str(v, "cabIrNameB", "");
    item.cabIrPathA = str(v, "cabIrPathA", "");
    item.cabIrPathB = str(v, "cabIrPathB", "");
    item.cabIrLoadedA = boolean(v, "cabIrLoadedA", false);
    item.cabIrLoadedB = boolean(v, "cabIrLoadedB", false);
    item.cabSecondsA = num(v, "cabSecondsA", 0.0);
    item.cabSecondsB = num(v, "cabSecondsB", 0.0);
    item.params = parseParams(v["params"]);
    return item;
  }
  item.tone = parseTone(v["tone"]);
  item.activeModelId = integer(v, "activeModelId");
  item.loaded = boolean(v, "loaded", false);
  item.loadFailed = boolean(v, "loadFailed", false);
  item.modelLoading = boolean(v, "modelLoading", false);
  item.irLong = boolean(v, "irLong", false);
  item.irImage = irImageFromString(str(v, "irImage"));
  item.inputLevelDbu = optNum(v, "inputLevelDbu");
  item.outputLevelDbu = optNum(v, "outputLevelDbu");
  // NAM Amp control chain (present only on NAM_AMP blocks; defaults elsewhere).
  item.isNamAmp = boolean(v["params"], "namAmp", false);
  if (item.isNamAmp)
    item.effectKind = "namamp";
  item.ampFilterMode = static_cast<int>(num(v["params"], "ampFilterMode", 0));
  item.ampToneStackStyle = static_cast<int>(num(v["params"], "ampToneStackStyle", 0));
  item.ampToneStackPre = boolean(v["params"], "ampToneStackPre", false);
  item.ampToneStackEnabled = boolean(v["params"], "ampToneStackEnabled", true);
  item.ampToneStackStatic = boolean(v["params"], "ampToneStackStatic", false);
  item.ampToneStackBass = num(v["params"], "ampToneStackBass", 5.0);
  item.ampToneStackMid = num(v["params"], "ampToneStackMid", 5.0);
  item.ampToneStackTreb = num(v["params"], "ampToneStackTreb", 5.0);
  item.ampGraphicEqB0 = num(v["params"], "ampGraphicEqB0", 0.0);
  item.ampGraphicEqB1 = num(v["params"], "ampGraphicEqB1", 0.0);
  item.ampGraphicEqB2 = num(v["params"], "ampGraphicEqB2", 0.0);
  item.ampGraphicEqB3 = num(v["params"], "ampGraphicEqB3", 0.0);
  item.ampGraphicEqB4 = num(v["params"], "ampGraphicEqB4", 0.0);
  item.ampGraphicEqOn = num(v["params"], "ampGraphicEqOn", 1.0);
  item.ampGraphicEqLoCut = num(v["params"], "ampGraphicEqLoCut", 0.0);
  item.ampGraphicEqHiCut = num(v["params"], "ampGraphicEqHiCut", 1.0);
  item.ampPresence = num(v["params"], "ampPresence", 5.0);
  item.ampDensity = num(v["params"], "ampDensity", 5.0);
  item.ampEnhancerDryWet = num(v["params"], "ampEnhancerDryWet", 0.0);
  item.ampEnhancerThickness = num(v["params"], "ampEnhancerThickness", 0.5);
  item.ampEnhancerBody = num(v["params"], "ampEnhancerBody", 0.5);
  item.ampEnhancerBrilliance = num(v["params"], "ampEnhancerBrilliance", 0.5);
  item.params = parseParams(v["params"]);
  return item;
}

}  // namespace

bool ChainState::isUnchanged(const juce::var& response) {
  return boolean(response, "unchanged", false);
}

ChainState ChainState::parse(const juce::var& v) {
  ChainState s;
  s.revision = integer(v, "revision");
  s.canUndo = boolean(v, "canUndo");
  s.canRedo = boolean(v, "canRedo");
  s.canPasteBlock = boolean(v, "canPasteBlock");
  s.atDefault = boolean(v, "atDefault");
  s.auditionBlockId = str(v, "auditionBlockId").toStdString();
  if (v["preset"].isObject())
    s.preset = ActivePreset{str(v["preset"], "id"), str(v["preset"], "name")};
  s.stereoEnabled = boolean(v, "stereoEnabled");
  s.activeSide = chainSideFromString(str(v, "activeSide", "left"));
  s.stereoInput = boolean(v, "stereoInput");
  s.stereoOutput = boolean(v, "stereoOutput", true);
  s.standalone = boolean(v, "standalone");
  s.inputMode = inputModeFromString(str(v, "inputMode", "stereo"));
  s.dualMonoActive = boolean(v, "dualMonoActive");
  s.spreadPre = boolean(v, "spreadPre");
  s.stereoIrActive = boolean(v, "stereoIrActive");
  s.namSlimSizeDefault = num(v, "namSlimSizeDefault", 0);
  s.multiCore = boolean(v, "multiCore", true);
  s.sampleRate = num(v, "sampleRate", 48000);
  s.chain = list<ChainItem>(v, "chain", parseItem);
  if (v["chainRight"].isArray())
    s.chainRight = list<ChainItem>(v, "chainRight", parseItem);
  if (v["branch"].isObject()) {
    s.branch = ChainBranch{};
    s.chainHead = list<ChainItem>(v, "chainHead", parseItem);
  }
  if (v["merge"].isObject()) {
    s.merge = ChainMerge{boolean(v["merge"], "mono")};
    s.chainTail = list<ChainItem>(v, "chainTail", parseItem);
  }
  return s;
}

const ChainItem* ChainState::findBlock(const std::string& blockId) const {
  // Any lane item (tone OR effect) — the node view's strip resolves its
  // selected block here.
  for (const auto& item : chain)
    if (item.blockId == blockId)
      return &item;
  if (chainRight)
    for (const auto& item : *chainRight)
      if (item.blockId == blockId)
        return &item;
  return nullptr;
}

std::optional<ChainSide> ChainState::sideOf(const std::string& blockId) const {
  for (const auto side : kChainSides)
    for (const auto& item : lane(side))
      if (item.blockId == blockId) return side;
  return std::nullopt;
}

bool ChainState::live(ChainSide side) const {
  switch (side) {
    case ChainSide::head: return branch.has_value();
    case ChainSide::tail: return merge.has_value();
    case ChainSide::right: return chainRight.has_value();
    case ChainSide::left: break;
  }
  return true;
}

bool ChainState::severalLanes() const {
  return std::count_if(std::begin(kChainSides), std::end(kChainSides), [this](ChainSide side) { return live(side); }) > 1;
}

namespace {
void appendTones(std::vector<const ChainItem*>& out, const std::vector<ChainItem>& lane) {
  for (const auto& item : lane)
    if (item.isTone()) out.push_back(&item);
}
}  // namespace

std::vector<const ChainItem*> ChainState::toneBlocks() const {
  std::vector<const ChainItem*> out;
  for (const auto side : kChainSides) appendTones(out, lane(side));
  return out;
}

std::vector<const ChainItem*> ChainState::pathBlocks(ChainSide chain) const {
  std::vector<const ChainItem*> out;
  for (const auto side : {ChainSide::head, chain, ChainSide::tail}) appendTones(out, lane(side));
  return out;
}

const std::vector<ChainItem>& ChainState::lane(ChainSide side) const {
  static const std::vector<ChainItem> none;
  switch (side) {
    case ChainSide::head: return chainHead;
    case ChainSide::tail: return chainTail;
    case ChainSide::right: return chainRight ? *chainRight : none;
    case ChainSide::left: break;
  }
  return chain;
}

MeterLevels MeterLevels::parse(const juce::var& v) {
  MeterLevels m;
  auto pair = [](const juce::var& from, const char* key, float* out) {
    if (const auto* arr = from[key].getArray(); arr != nullptr && arr->size() >= 2) {
      out[0] = static_cast<float>(static_cast<double>((*arr)[0]));
      out[1] = static_cast<float>(static_cast<double>((*arr)[1]));
    }
  };
  pair(v, "input", m.input);
  pair(v, "output", m.output);
  if (auto* blocks = v["blocks"].getDynamicObject()) {
    for (const auto& prop : blocks->getProperties()) {
      Block b{prop.name.toString().toStdString(), static_cast<float>(num(prop.value, "in", -60)),
              static_cast<float>(num(prop.value, "out", -60))};
      b.outLR[0] = b.outLR[1] = b.out;  // a payload without the pair
      pair(prop.value, "outLR", b.outLR);
      b.gr = static_cast<float>(num(prop.value, "gr", -1));
      m.blocks.push_back(std::move(b));
    }
  }
  m.cpu = static_cast<float>(num(v, "cpu", 0));
  m.correlation = static_cast<float>(num(v, "correlation", 1));
  return m;
}

TunerReading TunerReading::parse(const juce::var& v) {
  return {num(v, "frequency", 0), num(v, "confidence", 0), num(v, "level", -60)};
}

AutoMeasureResult AutoMeasureResult::parse(const juce::var& v) {
  AutoMeasureResult a;
  const auto state = str(v, "state", "idle");
  a.state = state == "listening" ? State::listening
            : state == "done"    ? State::done
            : state == "timeout" ? State::timeout
                                 : State::idle;
  a.matchedDb = optNum(v, "matchedDb");
  a.matchedMs = optNum(v, "matchedMs");
  a.polarityFlipped = boolean(v, "polarityFlipped", false);
  a.progress = num(v, "progress", 0);
  return a;
}

std::vector<PresetInfo> parsePresetList(const juce::var& v) {
  return list<PresetInfo>(v, "presets", [](const juce::var& p) {
    return PresetInfo{str(p, "id"), str(p, "name"), boolean(p, "factory", false)};
  });
}

}  // namespace t3k::ui
