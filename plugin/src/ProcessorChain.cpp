#include "Processor.h"
#include "PresetCalibration.hpp"  // srverb::factoryVoices (per-voice mod reseed)
#include <algorithm>
#include <cmath>

// ####################
// CHAIN MANAGEMENT
// ####################

bool TONE3000Processor::laneLive(ChainSide side) const {
  switch (side) {
    case ChainSide::Right: return stereoEnabled.load();
    case ChainSide::Head: return chainBranch.active;
    case ChainSide::Tail: return chainMerge.active;
    case ChainSide::Left: break;
  }
  return true;
}

ChainSide TONE3000Processor::activeEditSide() const {
  return laneLive(pendingAddSide) ? pendingAddSide : ChainSide::Left;
}

// The lane loadTone inserts into: the one the UI armed before launching the
// Select flow.
std::vector<std::unique_ptr<ChainBlock>>& TONE3000Processor::activeChain() {
  return lane(activeEditSide());
}

TONE3000Processor::Lane* TONE3000Processor::editableLane(const juce::String& side) {
  const ChainSide named = chainSideFromName(side).value_or(ChainSide::Left);
  return laneLive(named) ? &lane(named) : nullptr;
}

// Find a block by id across all lanes (ids are globally unique).
ChainBlock* TONE3000Processor::findBlockById(const std::string& blockId) {
  for (auto& l : lanes)
    for (auto& b : l)
      if (b && b->id == blockId)
        return b.get();
  return nullptr;
}

namespace {

bool isInsertBlock(const std::unique_ptr<ChainBlock>& b) {
  return b != nullptr && b->type == ChainBlockType::INSERT;
}

std::unique_ptr<ChainBlock> makeInsertBlock() {
  return std::make_unique<ChainBlock>(juce::Uuid().toString().toStdString(), ChainBlockType::INSERT);
}

// Index of the slot `blockId` in `l` (a tone block or an insert), or -1.
int slotIndexIn(const std::vector<std::unique_ptr<ChainBlock>>& l, const std::string& blockId) {
  for (int i = 0; i < static_cast<int>(l.size()); ++i)
    if (l[static_cast<size_t>(i)] != nullptr && l[static_cast<size_t>(i)]->id == blockId)
      return i;
  return -1;
}

}  // namespace

// See the declaration for the invariant. Pure bookkeeping: no revision bump,
// no history entry of its own.
void TONE3000Processor::normalizeLaneInserts(Lane& l, int slotsBefore) {
  int inserts = static_cast<int>(std::count_if(l.begin(), l.end(), isInsertBlock));
  const int tones = static_cast<int>(l.size()) - inserts;
  const int required = std::max(kMinLaneSlots - slotsBefore - tones, 1);

  // Trim overshoot back-to-front so slots the user positioned stay put.
  for (int i = static_cast<int>(l.size()) - 1; i >= 0 && inserts > required; --i) {
    if (isInsertBlock(l[static_cast<size_t>(i)])) {
      l.erase(l.begin() + i);
      --inserts;
    }
  }

  while (inserts < required) {
    l.push_back(makeInsertBlock());
    ++inserts;
  }
}

// Everything loadTone/swapTone need from a raw tone JSON string.
struct TONE3000Processor::ParsedTone {
  bool valid = false;
  int toneId = 0;
  int firstModelId = 0;
  juce::String modelUrl;
  juce::String modelName;
  ChainBlockType type = ChainBlockType::NAM;
  // Parsed tone with its models pruned to just the one being loaded; native
  // only ever stores the active model; the catalog stays on the API and the
  // UI pages it in for the picker.
  juce::var toneVar;
  juce::String toneJson;  // `toneVar` re-serialized (what the block persists)
};

namespace {

// The engine type a tone requires, from its parsed JSON (`format`, with the
// legacy `platform` fallback). While a tone swap is in flight the block's own
// `type` still describes the *old* engine (which keeps processing until the
// new model is applied), so loads must key off the tone, not the block.
ChainBlockType toneEngineType(const juce::var& toneVar, ChainBlockType fallback) {
  auto* obj = toneVar.getDynamicObject();
  if (obj == nullptr)
    return fallback;
  juce::String format = obj->getProperty("format").toString().toLowerCase();
  if (format.isEmpty())
    format = obj->getProperty("platform").toString().toLowerCase();
  if (format.isEmpty())
    return fallback;
  return format == "nam" ? ChainBlockType::NAM : ChainBlockType::IR;
}

}  // namespace

TONE3000Processor::ParsedTone TONE3000Processor::parseToneForLoading(
    const juce::String& toneJsonString) {
  ParsedTone out;

  juce::var toneVar = juce::JSON::parse(toneJsonString);
  juce::DynamicObject* toneObj = toneVar.getDynamicObject();
  if (toneObj == nullptr) {
    DBG("Tone JSON is not a valid object");
    return out;
  }

  out.toneId = toneObj->getProperty("id");
  // The API renamed `platform` to `format`; fall back to `platform` for tone
  // JSON persisted by older builds.
  juce::String format = toneObj->getProperty("format").toString().toLowerCase();
  if (format.isEmpty())
    format = toneObj->getProperty("platform").toString().toLowerCase();
  juce::var modelsVar = toneObj->getProperty("models");

  if (!modelsVar.isArray() || modelsVar.getArray()->size() == 0) {
    DBG("Tone has no models");
    return out;
  }

  juce::DynamicObject* firstModel = modelsVar.getArray()->getReference(0).getDynamicObject();
  if (firstModel == nullptr) {
    DBG("First model is not a valid object");
    return out;
  }

  out.firstModelId = firstModel->getProperty("id");
  out.modelUrl = firstModel->getProperty("model_url").toString();
  out.modelName = firstModel->getProperty("name").toString();
  out.type = (format == "nam") ? ChainBlockType::NAM : ChainBlockType::IR;

  // Store only the model being loaded; native persists just the active
  // model; the catalog stays on the API. Local tones are the exception:
  // their model list *is* the dropped files (no API to page the others back
  // in from), so it stays whole.
  if (!static_cast<bool>(toneObj->getProperty("local"))) {
    juce::Array<juce::var> prunedModels;
    prunedModels.add(modelsVar.getArray()->getReference(0));
    toneObj->setProperty("models", prunedModels);
  }

  out.toneVar = toneVar;
  out.toneJson = juce::JSON::toString(toneVar);
  out.valid = true;
  return out;
}

juce::var TONE3000Processor::makeToneSummary(const juce::var& toneVar) {
  auto* tone = toneVar.getDynamicObject();
  if (tone == nullptr)
    return {};

  juce::DynamicObject::Ptr out = new juce::DynamicObject();
  out->setProperty("id", tone->getProperty("id"));
  out->setProperty("title", tone->getProperty("title"));
  // Older persisted tone JSON used `platform` instead of `format`.
  juce::var format = tone->getProperty("format");
  if (format.toString().isEmpty())
    format = tone->getProperty("platform");
  out->setProperty("format", format);
  out->setProperty("gear", tone->getProperty("gear"));

  // Drop-loaded local file(s) (see loadLocalTone): no catalog metadata
  // exists, so the UI trims its catalog chrome (share, counts) and feeds the
  // model picker from the summary's model list instead of the API.
  const bool local = static_cast<bool>(tone->getProperty("local"));
  if (local)
    out->setProperty("local", true);

  // Catalog totals for the model picker's "n/N" and the folder stat (only
  // the active model is stored, so the UI can't count the catalog itself).
  // NAM uses the v2-architecture total; IR and other formats use models_count.
  out->setProperty("models_count", tone->getProperty("models_count"));
  out->setProperty("a2_models_count", tone->getProperty("a2_models_count"));
  // Tone-info stats row: downloads, bookmarks, models (same order as the
  // TONE3000 tone card).
  out->setProperty("downloads_count", tone->getProperty("downloads_count"));
  out->setProperty("favorites_count", tone->getProperty("favorites_count"));
  // Signed-in /tones/{id} sync: whether this user has favorited the tone.
  // Omitted when the stored payload predates the field (signed-out loads,
  // older chains) so the UI treats it as unknown rather than false.
  if (tone->hasProperty("is_favorite"))
    out->setProperty("is_favorite", tone->getProperty("is_favorite"));

  // Canonical public page URL (title slug + id); the UI's share action
  // copies it. Skipped when absent (very old stored tone JSON) so the UI
  // never sees a null; it falls back to the plain /tones/{id} path.
  const juce::String url = tone->getProperty("url").toString();
  if (url.isNotEmpty())
    out->setProperty("url", url);

  // Publish time for the creator line's relative timestamp. Omitted when
  // absent (older stored tones) so the UI skips the "· 3d" suffix.
  const juce::String publishedAt = tone->getProperty("published_at").toString();
  if (publishedAt.isNotEmpty())
    out->setProperty("published_at", publishedAt);

  // Only the first image is ever rendered (block artwork).
  juce::Array<juce::var> images;
  if (auto* imgs = tone->getProperty("images").getArray(); imgs != nullptr && !imgs->isEmpty())
    images.add(imgs->getReference(0));
  out->setProperty("images", images);

  // A local folder's own artwork, re-rooted into this machine's stash.
  if (const juce::File artwork = localArtworkFile(tone->getProperty("local_image").toString());
      artwork != juce::File())
    out->setProperty("local_image", juce::URL(artwork).toString(false));

  if (auto* user = tone->getProperty("user").getDynamicObject()) {
    juce::DynamicObject::Ptr u = new juce::DynamicObject();
    u->setProperty("username", user->getProperty("username"));
    u->setProperty("avatar_url", user->getProperty("avatar_url"));
    out->setProperty("user", juce::var(u.get()));
  }

  // Catalog tones store only the active model (see parseToneForLoading /
  // switchModel); the picker pages the full catalog from the API
  // client-side. Local tones store all their models, and the switch call
  // needs each one's stash URL (there is no catalog to fetch it from), so
  // for them model_url ships in the summary too, along with the content hash
  // the UI finds the file's TONE3000 model by.
  juce::Array<juce::var> models;
  if (auto* modelsArr = tone->getProperty("models").getArray()) {
    for (const auto& m : *modelsArr) {
      if (auto* model = m.getDynamicObject()) {
        juce::DynamicObject::Ptr slim = new juce::DynamicObject();
        slim->setProperty("id", model->getProperty("id"));
        slim->setProperty("name", model->getProperty("name"));
        if (local) {
          slim->setProperty("model_url", model->getProperty("model_url"));
          if (model->hasProperty("content_hash"))
            slim->setProperty("content_hash", model->getProperty("content_hash"));
        }
        models.add(juce::var(slim.get()));
      }
    }
  }
  out->setProperty("models", models);

  return out.get();
}

void TONE3000Processor::setToneOnBlock(ChainBlock& block, int toneId, const juce::String& toneJson,
                                       const juce::var& parsedTone) {
  block.toneId = toneId;
  block.toneJson = toneJson;
  block.toneVar = parsedTone;
  block.toneSummary = makeToneSummary(parsedTone);
}

void TONE3000Processor::queueToneLoad(const std::string& blockId, int modelId,
                                      const juce::String& modelUrl,
                                      const juce::String& modelName, ChainBlockType type) {
  struct LoadToneJob : public juce::ThreadPoolJob {
    TONE3000Processor& processor;
    std::string blockId;
    int modelId;
    juce::String modelUrl;
    juce::String modelName;
    ChainBlockType type;

    LoadToneJob(TONE3000Processor& p, const std::string& bid, int mid, const juce::String& url,
                const juce::String& name, ChainBlockType t)
        : ThreadPoolJob("Load Tone"), processor(p), blockId(bid), modelId(mid), modelUrl(url),
          modelName(name), type(t) {}

    JobStatus runJob() override {
      processor.loadToneInBackground(blockId, modelId, modelUrl, modelName, type);
      return jobHasFinished;
    }
  };

  loadingThreadPool.addJob(new LoadToneJob(*this, blockId, modelId, modelUrl, modelName, type),
                           true);
}

// Point `block` at another tone in place: same block id (chain position
// preserved), same user params (enabled/gains/mix). The old engines (and the
// block type they belong to) stay live and keep processing until the new
// model is spliced in by applyPreparedModelToChainBlock (which also stamps
// the new type); `modelLoading` drives the UI's loading state meanwhile.
// The caller queues the load.
void TONE3000Processor::retoneBlock(ChainBlock& block, const ParsedTone& parsed) {
  setToneOnBlock(block, parsed.toneId, parsed.toneJson, parsed.toneVar);
  block.activeModelId = parsed.firstModelId;
  block.modelLoading = true;
  block.loadFailed = false;
  block.modelCache.clear();
}

// A tone block for `parsed`, not yet in a lane and not yet loading its
// model: what loadTone and an audition of an insert slot both land.
std::unique_ptr<ChainBlock> TONE3000Processor::makeToneBlock(const ParsedTone& parsed) {
  // Collision-proof block id (short random ids can collide across
  // long-lived sessions and undo snapshots).
  auto block = std::make_unique<ChainBlock>(juce::Uuid().toString().toStdString(), parsed.type);
  setToneOnBlock(*block, parsed.toneId, parsed.toneJson, parsed.toneVar);
  block->activeModelId = parsed.firstModelId;
  // Fresh blocks load at the machine-wide default A2 size; from here on the
  // size is the block's own (setBlockSlimSize, presets, undo).
  block->namSlimSize = namSlimSizeDefault.load();
  block->loaded = false;
  block->modelLoading = true;
  // The only tone-block creation path that doesn't go through
  // applyBlockSettings, so the block's EQ/analyzer meet the chain rate here.
  // An oversampling change while the model is still loading is covered too:
  // prepareChain walks every block in the lane, loading or not.
  prepareBlockForChainRate(*block);
  // The right default mix depends on the model itself (long IR = half wet),
  // which is only known after download; the first successful apply sets it
  // (see applyPreparedModelToChainBlock).
  block->applyDefaultMixOnLoad = true;
  return block;
}

ChainBlock& TONE3000Processor::placeToneBlock(std::unique_ptr<ChainBlock> block,
                                              const std::string& targetInsertId,
                                              std::unique_ptr<ChainBlock>* displaced) {
  ChainBlock& placed = *block;

  // Resolve the slot the tone lands in: the insert the user clicked (looked
  // up across all lanes; ids are globally unique), or the active lane's
  // first insert when the id is stale/absent (chain edited mid-flow, or an
  // older UI that doesn't send one).
  Lane* targetLane = nullptr;
  Lane::iterator slot;
  if (!targetInsertId.empty()) {
    for (auto& l : lanes) {
      auto it = std::find_if(l.begin(), l.end(), [&](const std::unique_ptr<ChainBlock>& b) {
        return isInsertBlock(b) && b->id == targetInsertId;
      });
      if (it != l.end()) {
        targetLane = &l;
        slot = it;
        break;
      }
    }
  }
  if (targetLane == nullptr) {
    targetLane = &activeChain();
    slot = std::find_if(targetLane->begin(), targetLane->end(), isInsertBlock);
  }

  // The tone takes the slot's position; the consumed insert dies here unless
  // the caller keeps it (it has no engines, so destroying it under the lock
  // is fine). Alignment then re-pads the lane, which appends a fresh
  // trailing insert once every minimum slot holds a tone.
  if (slot != targetLane->end()) {
    std::swap(*slot, block);
    if (displaced != nullptr)
      *displaced = std::move(block);
  } else {
    targetLane->push_back(std::move(block));
  }
  alignLaneLengths();
  return placed;
}

std::string TONE3000Processor::loadTone(const juce::String& toneJsonString,
                                        const std::string& targetInsertId) {
  juce::ScopedLock lock(chainMutex);

  const ParsedTone parsed = parseToneForLoading(toneJsonString);
  if (!parsed.valid)
    return "";

  pushChainHistory();

  const std::string blockId =
      placeToneBlock(makeToneBlock(parsed), targetInsertId).id;
  DBG("Created tone block: " << parsed.toneId << " (block: " << blockId << ")");
  DBG("Queueing first model for background loading: " << parsed.modelName);

  bumpChainRevision();
  queueToneLoad(blockId, parsed.firstModelId, parsed.modelUrl, parsed.modelName, parsed.type);

  return blockId;
}

std::string TONE3000Processor::landToneBlock(std::unique_ptr<ChainBlock> block,
                                             const juce::String& side, int index) {
  const std::string newId = block->id;
  Lane& target = *editableLane(side);  // callers checked it is live
  index = juce::jlimit(0, static_cast<int>(target.size()), index);
  if (index < static_cast<int>(target.size()) && isInsertBlock(target[static_cast<size_t>(index)]))
    target[static_cast<size_t>(index)] = std::move(block);  // paste fills the empty tile
  else
    target.insert(target.begin() + index, std::move(block));
  alignLaneLengths();

  bumpChainRevision();
  queueActiveModelLoad(*findBlockById(newId));
  return newId;
}

// Add a built-in effect (delay or chorus). Model-less: the block is marked
// loaded straight away (queueActiveModelLoad is a no-op for EFFECT), so it is
// usable the moment it lands, unlike a NAM/IR block which waits for its model.
std::string TONE3000Processor::addEffectBlock(EffectKind kind, const juce::String& side,
                                              int index) {
  // Structural like a tone landing (a whole new block splices into the
  // running chain), so mute-splice over the wet fade.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  if (side == "right" && !stereoEnabled.load()) {
    DBG("addEffectBlock: right lane requires stereo mode");
    return "";
  }

  pushChainHistory();

  const std::string newId = juce::Uuid().toString().toStdString();
  auto block = std::make_unique<ChainBlock>(newId, ChainBlockType::EFFECT);
  block->effectKind = kind;
  // Balanced wet by default: an effect is heard at ~half dry / half effect,
  // the same starting point a tone block's mix lands on. The compressor is
  // inline (its Mix is forced to 100% wet in the DSP), so start it at 100%.
  // The cabinet is a full replacement (fully wet by default, m03373) + the
  // wave/volume are inline single-purpose blocks, so all start at 100%.
  // The overdrive is a replace-in-place drive (you want the pedal's output,
  // not a blend with the dry signal), so it starts fully wet too. The FET
  // Compressor is an inline gain block (like the compressor), so 100% wet.
  // Amp Tremolo is an inline amp-in-the-loop effect (you want the amp's
  // chopped output, not a blend with the dry signal), so it starts fully wet
  // too -- the fresh-block pin in chain_load_param_restore_tests.cpp guards
  // this list against re-drift.
  // AutoWah IS fully wet (the user's 2026-12-15 audition ruling -- this
  // SUPERSEDES the earlier same-day 85% first-audition ruling: "mix should
  // default to 100%"). The engine itself stays wet-only (no internal Mix
  // param -- Mix is the block's surrounding machinery).
  // The user's 2026-12-17 mix law: EVERY delay and reverb kind defaults its
  // block Mix to 50% on fresh insert -- no delay/reverb kind may sit in the
  // fully-wet list. This REMOVED RetroReverb, StudioReverb and RackReverb
  // from the list (they seeded 100%); the other nine delay/reverb kinds
  // (BbdDelay's wave-3 50% ruling included) were already balanced. The DSP
  // applies a square taper (m = mix*mix, Processor.cpp), so the 50% default
  // lands at 25% wet -- the regime every delay kind already ships in.
  block->mixNormalized = (kind == EffectKind::Compressor || kind == EffectKind::FetCompressor || kind == EffectKind::Wave || kind == EffectKind::Volume || kind == EffectKind::Cabinet || kind == EffectKind::Overdrive || kind == EffectKind::Imperator || kind == EffectKind::Timotheos || kind == EffectKind::EchoBoost || kind == EffectKind::StudioCompressor || kind == EffectKind::AmpTremolo || kind == EffectKind::Phaser || kind == EffectKind::AutoWah || kind == EffectKind::Stress8) ? 1.0f : 0.5f;
  block->applyDefaultMixOnLoad = false;
  block->loaded = true;  // no model to load

  // EFFECT blocks have no model-load path to size their DSP + smoothers
  // (queueActiveModelLoad is a no-op for them), so prepare them here exactly
  // like prepareChain does for a block that existed at startup: otherwise the
  // delay/chorus rings stay empty (process() is a no-op) and the wet-fade /
  // swap-mute / mix smoothers are unreset, so the block passes its input
  // through dry - the effect would be completely inaudible.
  prepareChainBlock(*block);
  // StudioReverb: push the block's stored values into the freshly prepared
  // engine while the block is still audio-idle (pre-splice — it is not in the
  // chain yet; the sibling setBlockParam re-arms below can only run post-splice
  // because the block is not findable by id until it lands). Without this a
  // fresh block's engine rendered the raw factory-row defaults while the UI
  // showed the ChainBlock defaults, and the first knob touch stepped audibly
  // (the Reverb/Wave/Volume fresh-block push, in one call — setParams drives
  // every knob through the same host chain the restore funnel uses).
  if (kind == EffectKind::StudioReverb)
    block->studioReverb.setParams(block->studioReverbParams());
  // The starting mode (fresh blocks carry the default, mode 0 = Plate) and
  // the wave's starting dials — captured before landToneBlock moves the
  // pointer away (use-after-move would read a null unique_ptr).
  const int startMode = block->reverbMode;
  const double startWaveLevel = block->waveLevel;
  const double startWaveShape = block->waveShape;
  const double startVolume = block->volume;
  const double startSpringSize = block->springSize;
  const double startOceanSize = block->oceanSize;
  const double startBbdChorusMix = block->bbdChorusMix;
  const double startC1ChorusLevel = block->c1ChorusLevel;
  const double startStress8InputGain = block->stress8InputGain;
  const double startAmpSpringTension = block->ampSpringTension;
  const double startEpTapeRecord = block->epTapeRecord;

  landToneBlock(std::move(block), side, index);
  // Plate (the default reverb mode) lands on the mode's neutral dials — the
  // same table the UI's enterMode uses for a mode switch. Without this a new
  // block carried the generic ChainBlock defaults (decay 1200 ms, tone 0.4,
  // size 0.6, width 1.0) and only looked right after the user touched the
  // mode selector (the 2026-10-13 model/subtype ruling: neutral 50% dials,
  // decay at the 2.0 s reference). setBlockParam clamps + pushes the engine.
  if (kind == EffectKind::Reverb) {
    double d = 0.0, pre = 0.0, tone = 0.0, size = 0.0, width = 0.0;
    Reverb::defaultDialsForMode(startMode, d, pre, tone, size, width);
    setBlockParam(newId, "reverbDecayMs", d);
    setBlockParam(newId, "reverbPreMs", pre);
    setBlockParam(newId, "reverbTone", tone);
    setBlockParam(newId, "reverbSize", size);
    setBlockParam(newId, "reverbWidth", width);
  }
  // Wave: re-arm the engine from the block's stored values after the splice.
  // setBlockParam before the block landed runs against the pre-splice block
  // state; the post-splice re-arm (mirroring the reverb neutral dials) is
  // the authoritative push, same as the restore funnel's setParams.
  if (kind == EffectKind::Wave) {
    setBlockParam(newId, "waveLevel", startWaveLevel);
    setBlockParam(newId, "waveShape", startWaveShape);
  }
  // Volume: same post-splice re-arm (its single knob is the engine's gain).
  if (kind == EffectKind::Volume)
    setBlockParam(newId, "volume", startVolume);
  // Spring Reverb: same post-splice re-arm (pushing one knob pushes the whole
  // block state into the engine via updateBlockParam's setParams). Without
  // it a fresh block's engine rendered the Params NSDMI defaults until the
  // first knob touch (the fresh-block ModRate warble report).
  if (kind == EffectKind::SpringReverb)
    setBlockParam(newId, "springSize", startSpringSize);
  // Ocean Reverb: same post-splice re-arm (pushing one knob pushes the whole
  // block state into the engine via updateBlockParam's setParams). Benign
  // today only because the NSDMI defaults == the row defaults; the re-arm
  // keeps the documented fresh-block law for Ocean too.
  if (kind == EffectKind::OceanReverb)
    setBlockParam(newId, "oceanSize", startOceanSize);
  // BBD Chorus: same post-splice re-arm. The mode wave made the NSDMI defaults
  // == the row defaults (drift reconciliation), so this is benign today, but it
  // keeps the documented fresh-block law: a new block's engine is armed from the
  // chain values, never the Params NSDMI defaults (the fresh-block warble class).
  if (kind == EffectKind::BbdChorus)
    setBlockParam(newId, "bbdChorusMix", startBbdChorusMix);
  // C-1 Chorus: same post-splice re-arm. C-1 has NO dedicated Mix carrier
  // (the 6-carrier law -- the block-level Mix owns the blend, so there is no
  // "c1ChorusMix" param to re-arm), so the re-arm rides the LEVEL carrier --
  // an engine param whose handler pushes the whole engine via setParams. This
  // keeps the documented fresh-block law: a new block's engine is armed from
  // the chain values, never the Params NSDMI defaults. Benign today (the
  // NSDMI defaults == the row defaults).
  if (kind == EffectKind::C1Chorus)
    setBlockParam(newId, "c1ChorusLevel", startC1ChorusLevel);
  // Stress-8: same post-splice re-arm. Stress-8 has no dedicated Mix carrier
  // (the block-level Mix owns the blend), so the re-arm rides the INPUT-GAIN
  // carrier -- an engine param whose handler pushes the whole engine via
  // setParams. Keeps the documented fresh-block law: a new block's engine is
  // armed from the chain values, never the Params NSDMI defaults. Benign today
  // (the NSDMI defaults == the row defaults).
  if (kind == EffectKind::Stress8)
    setBlockParam(newId, "stress8InputGain", startStress8InputGain);
  // AmpSpring: same post-splice re-arm. Amp Spring has no dedicated Mix
  // carrier (the block-level Mix owns the blend), so the re-arm rides the
  // TENSION carrier -- an engine param whose handler pushes the whole engine
  // via setParams. Keeps the documented fresh-block law: a new block's engine
  // is armed from the chain values, never the Params NSDMI defaults. Benign
  // today (the NSDMI defaults == the row defaults).
  if (kind == EffectKind::AmpSpring)
    setBlockParam(newId, "ampSpringTension", startAmpSpringTension);
  // EpTape: same post-splice re-arm. EP Tape's block-level Mix owns the dry
  // blend, so the re-arm rides the RECORD carrier -- an engine param whose
  // handler pushes the whole engine via setParams. Keeps the documented
  // fresh-block law: a new block's engine is armed from the chain values,
  // never the Params NSDMI defaults. Benign today (the NSDMI defaults ==
  // the row defaults).
  if (kind == EffectKind::EpTape)
    setBlockParam(newId, "epTapeRecord", startEpTapeRecord);
  DBG("Added effect block " << newId << " (" << effectKindToString(kind) << " on " << side
                            << " @ " << index << ")");
  return newId;
}

std::string TONE3000Processor::addNamAmpBlock(const juce::String& side, int index) {
  // Structural like a tone landing (a whole new block splices into the
  // running chain), so mute-splice over the wet fade.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  if (side == "right" && !stereoEnabled.load()) {
    DBG("addNamAmpBlock: right lane requires stereo mode");
    return "";
  }

  pushChainHistory();

  const std::string newId = juce::Uuid().toString().toStdString();
  auto block = std::make_unique<ChainBlock>(newId, ChainBlockType::NAM_AMP);
  // A NAM Amp block carries a NAM model plus the amp control chain. It
  // starts empty (no model) and is a clean passthrough until a .nam is
  // loaded into it, so loaded stays false here.
  block->mixNormalized = 1.0f;  // a NAM block replaces the signal, fully wet
  block->applyDefaultMixOnLoad = false;
  block->loaded = false;

  // Size the control-chain modules + smoothers exactly like prepareChain does
  // for a block that existed at startup; without this the amp modules' biquad
  // coefficients and the smoothers are unreset.
  prepareChainBlock(*block);

  landToneBlock(std::move(block), side, index);
  // Presence/depth land at noon (5.0), matching the tone-stack knobs' default.
  // A fresh block carries no amp params in its store, so without this the
  // power-tone modules sit at their flat 0.0 constructor value and only move
  // once the user touches a knob (the reverb/wave/volume re-arm above is the
  // same post-splice pattern). setBlockParam clamps + pushes the engine.
  setBlockParam(newId, "ampPresence", 5.0);
  setBlockParam(newId, "ampDensity", 5.0);
  DBG("Added NAM Amp block " << newId << " on " << side << " @ " << index);
  return newId;
}

juce::var TONE3000Processor::loadConvIr(const std::string& blockId,
                                        const juce::File& file) {
  // Message-thread method (see the header contract): takes the lock itself,
  // builds the engine synchronously, so by the time this returns the block
  // is live. No history push: an IR load is not an undoable param change in
  // v1 (the block's settings still are).
  juce::ScopedLock lock(chainMutex);
  auto err = [&](const juce::String& message) {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("blockId", juce::String(blockId));
    obj->setProperty("error", message);
    return juce::var(obj);
  };
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type != ChainBlockType::EFFECT ||
      block->effectKind != EffectKind::Convolution)
    return err("Target block is not a Convolution block");
  if (!file.existsAsFile())
    return err("File not found: " + file.getFileName());

  // Decode to float (house reader path, see ProcessorModelLoader.cpp):
  // the IR's own sample rate + channel layout ride along so the engine
  // resamples and folds (quad law) exactly once at install.
  juce::AudioFormatManager formatManager;
  formatManager.registerBasicFormats();
  std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
  if (reader == nullptr)
    return err("Could not decode " + file.getFileName() + " (use wav / aiff)");
  const int ch = juce::jlimit(1, 4, static_cast<int>(reader->numChannels));
  juce::AudioBuffer<float> buf(ch, static_cast<int>(reader->lengthInSamples));
  if (!reader->read(&buf, 0, buf.getNumSamples(), 0, true, true))
    return err("Could not read " + file.getFileName());

  juce::String loadError;
  if (!block->conv.loadBuffer(buf, reader->sampleRate, &loadError,
                              file.getFileName()))
    return err(loadError);

  // Seed the IR type (mono vs stereo) and the active width from the matching
  // stored slot, and push the width to the engine -- mirroring the restore
  // path. The label's mono/stereo text and the Width knob's per-IR-type
  // default both key off convIrChannels; the live path never set them before,
  // so a mono IR showed as stereo with the stereo width.
  if (block->conv.hasIr()) {
    // On-load defaults (m04426 / m04437): the trim window resets to the WHOLE
    // raw IR (Start = 0, End = the raw length -- the End knob's cap is
    // per-IR, so a stale window from a longer previous IR silently kept the
    // old kernel) and Time returns to 1.00x.
    block->convStartS = 0.0;
    block->convEndS = block->conv.rawSeconds();
    block->convPitch = 0.5;
    block->convApplyIrType(block->conv.rawChannelCount());
    block->conv.setParams(block->convParams());
  }

  // E-2: record the source path so restoration can re-hydrate.
  block->convIrPath = file.getFullPathName();
  // Capture the source IR's bit depth for the export (match the file, not a
  // hardcoded 16/24). 0 = the reader didn't report one -> 16 default.
  block->convIrBits = (reader->bitsPerSample > 0) ? (int)reader->bitsPerSample : 16;

  // The engine was built + installed synchronously inside loadBuffer (JUCE
  // runs its background build to completion when a prepared rate is already
  // set), so the block is live right now. Ship the loaded IR's name to the
  // tile readout via the chain state (display only; not persisted).
  bumpChainRevision();

  auto* obj = new juce::DynamicObject();
  obj->setProperty("blockId", juce::String(blockId));
  obj->setProperty("irName", block->conv.irName());
  obj->setProperty("irPath", block->convIrPath);
  obj->setProperty("irLoaded", true);
  obj->setProperty("seconds", static_cast<double>(block->conv.editedSeconds()));
  return juce::var(obj);
}
juce::var TONE3000Processor::loadCabinetIr(const std::string& blockId, int slot,
                                           const juce::File& file) {
  // Message-thread method (same contract as loadConvIr): takes the lock
  // itself, builds the engine synchronously, so by the time this returns
  // the slot is live. No history push: an IR load is not an undoable param
  // change (the block's settings still are).
  juce::ScopedLock lock(chainMutex);
  auto base = [&]() {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("blockId", juce::String(blockId));
    obj->setProperty("slot", static_cast<int>(slot));
    return obj;
  };
  auto err = [&](const juce::String& message) {
    auto* obj = base();
    obj->setProperty("error", message);
    return juce::var(obj);
  };
  const int i = juce::jlimit(0, 1, slot);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type != ChainBlockType::EFFECT ||
      block->effectKind != EffectKind::Cabinet)
    return err("Target block is not a Cabinet block");
  if (!file.existsAsFile())
    return err("File not found: " + file.getFileName());

  // Decode to float (same house reader path as loadConvIr): the IR's own
  // sample rate + channel layout ride along so the engine resamples and
  // folds (quad law) exactly once at install.
  juce::AudioFormatManager formatManager;
  formatManager.registerBasicFormats();
  std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
  if (reader == nullptr)
    return err("Could not decode " + file.getFileName() + " (use wav / aiff)");
  const int ch = juce::jlimit(1, 4, static_cast<int>(reader->numChannels));
  juce::AudioBuffer<float> buf(ch, static_cast<int>(reader->lengthInSamples));
  if (!reader->read(&buf, 0, buf.getNumSamples(), 0, true, true))
    return err("Could not read " + file.getFileName());

  // There is no manual per-IR polarity control: the chain's load path always
  // passes phaseInvert=false, and the engine's polarity comes only from the
  // auto-align flip (realign re-derives it from the pristine copies on every
  // run; it is applied offline at engine build, not in process()).
  juce::String loadError;
  if (!block->cab.loadBuffer(i, buf, reader->sampleRate, false, &loadError,
                             file.getFileName()))
    return err(loadError);
  // Apply the stored live Phase Time (0-3 ms delay) to the freshly-loaded slot.
  block->cab.setSlotPhaseTime(i, (i == 0) ? block->cabPhaseTimeA : block->cabPhaseTimeB);

  // E-2: record the source path so restoration can re-hydrate.
  if (i == 0)
    block->cabIrPathA = file.getFullPathName();
  else
    block->cabIrPathB = file.getFullPathName();
  // Capture the source IR's bit depth for the export (match the file). 0 =
  // the reader didn't report one -> 16 default.
  const int fileBits = (reader->bitsPerSample > 0) ? (int)reader->bitsPerSample : 16;
  if (i == 0)
    block->cabIrBitsA = fileBits;
  else
    block->cabIrBitsB = fileBits;

  // The engine was built + installed synchronously inside loadBuffer (JUCE
  // builds when a prepared rate is already set), so the slot is live right
  // now. Ship the loaded IR's name to the tile readout via the chain state.
  bumpChainRevision();

  auto* obj = base();
  obj->setProperty("irName", block->cab.irName(i));
  obj->setProperty("irPath", (i == 0) ? block->cabIrPathA : block->cabIrPathB);
  obj->setProperty("irLoaded", true);
  obj->setProperty("seconds", static_cast<double>(block->cab.irSeconds(i)));
  return juce::var(obj);
}

juce::var TONE3000Processor::exportCabinetIr(const std::string& blockId,
                                             const juce::File& file, int bits,
                                             double sampleRate) {
  // Message-thread method (same contract as exportConvIr): takes the lock,
  // builds + writes the file synchronously. No history push: an export is a
  // read of the block's current settings, not a change.
  juce::ScopedLock lock(chainMutex);
  auto err = [&](const juce::String& message) {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("blockId", juce::String(blockId));
    obj->setProperty("error", message);
    return juce::var(obj);
  };
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type != ChainBlockType::EFFECT ||
      block->effectKind != EffectKind::Cabinet)
    return err("Target block is not a Cabinet block");
  if (!block->cab.hasIr(0) && !block->cab.hasIr(1))
    return err("No IR loaded in this block");

  // exportBlendedIr writes the WAV itself (the house WavAudioFormat pattern)
  // and returns the full path, or {} + *error on failure. sampleRate <= 0 ->
  // the engine picks the higher of the two loaded IRs' rates; bits <= 0 ->
  // the higher of the two source IRs' bit depths (match the file, don't
  // downgrade a 24-bit / 96 kHz IR).
  const int outBits = (bits <= 0)
                          ? juce::jlimit(16, 32, std::max(block->cabIrBitsA, block->cabIrBitsB))
                          : juce::jlimit(16, 32, bits);
  juce::String buildError;
  const juce::String path =
      block->cab.exportBlendedIr(file, sampleRate, outBits, &buildError);
  if (path.isEmpty())
    return err(buildError.isEmpty() ? "IR export failed" : buildError);

  auto* obj = new juce::DynamicObject();
  obj->setProperty("blockId", juce::String(blockId));
  obj->setProperty("path", path);
  obj->setProperty("seconds",
                   std::max(block->cab.irSeconds(0), block->cab.irSeconds(1)));
  return juce::var(obj);
}

juce::var TONE3000Processor::exportConvIr(const std::string& blockId,
                                          const juce::File& file, int bits,
                                          double sampleRate) {
  // Message-thread method (same contract as loadConvIr): takes the lock,
  // builds + writes the file synchronously. No history push: an export is
  // a read of the block's current settings, not a change.
  juce::ScopedLock lock(chainMutex);
  auto err = [&](const juce::String& message) {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("blockId", juce::String(blockId));
    obj->setProperty("error", message);
    return juce::var(obj);
  };
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type != ChainBlockType::EFFECT ||
      block->effectKind != EffectKind::Convolution)
    return err("Target block is not a Convolution block");
  if (!block->conv.hasIr())
    return err("No IR loaded in this block");

  // bits / sampleRate <= 0 -> match the source IR (its captured bit depth +
  // its own rate) so the export doesn't downgrade a 24-bit / 96 kHz IR.
  const int outBits = (bits <= 0) ? juce::jlimit(16, 32, block->convIrBits)
                                  : juce::jlimit(16, 32, bits);
  const double srcRate = block->conv.rawRate();
  const double outRate = (sampleRate <= 0.0)
                             ? (srcRate > 0.0 ? srcRate : 48000.0)
                             : juce::jlimit(30000.0, 192000.0, sampleRate);

  juce::String buildError;
  const juce::AudioBuffer<float> kernel = block->conv.exportKernel(outRate, &buildError);
  if (kernel.getNumSamples() <= 0)
    return err(buildError.isEmpty() ? "Kernel build failed" : buildError);

  // WAV straight to the destination through a FileOutputStream (the
  // fixture-proven pattern in processor_tests). The WavAudioFormat writer
  // takes OWNERSHIP of the stream (unique_ptr<OutputStream>&, consumed on
  // success). A MemoryBlock-backed stream looks like it fails here: the
  // writer DID write, but MemoryBlock leaves getSize() at 0, so size
  // checks on it lie — write to the file directly and trust the write RC.
  std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
  const bool fileOk = (stream != nullptr);
  if (!fileOk)
    return err("Could not open " + file.getFileName() + " for writing");
  {
    auto base = std::unique_ptr<juce::OutputStream>(stream.release());
    juce::WavAudioFormat fmt;
    juce::AudioFormatWriterOptions opts;
    opts = opts.withSampleRate(outRate).withNumChannels(2).withBitsPerSample(outBits);
    auto writer = fmt.createWriterFor(base, opts);
    if (writer == nullptr)
      return err("WAV writer unavailable");
    const bool wOk =
        writer->writeFromAudioSampleBuffer(kernel, 0, kernel.getNumSamples());
    // ~writer flushes the RIFF header back over the data. A failed write
    // leaves a truncated file — remove it so the caller gets a clean error.
    if (!wOk)
    {
      file.deleteFile();
      return err("Failed to write " + file.getFileName());
    }
  }

  auto* obj = new juce::DynamicObject();
  obj->setProperty("blockId", juce::String(blockId));
  obj->setProperty("irName", block->conv.irName());
  obj->setProperty("path", file.getFullPathName());
  obj->setProperty("seconds",
                   static_cast<double>(kernel.getNumSamples()) / outRate);
  return juce::var(obj);
}
// E-2 (kernel persists with presets/app restart): rebuild ONE convolution
// block's engine from the IR path carried by its block settings. No-op
// unless the block is a Convolution with a persisted path and no live
// engine. Missing/undecodable file: identity + path stay in state, so the
// UI shows the IR-missing recovery state and Load-IR re-hydrates.
namespace {
void restoreConvIrInBlock(ChainBlock& b) {
  if (b.type != ChainBlockType::EFFECT || b.effectKind != EffectKind::Convolution ||
      b.convIrPath.isEmpty() || b.conv.hasIr())
    return;
  const juce::File f(b.convIrPath);
  if (!f.existsAsFile())
    return;
  juce::AudioFormatManager formatManager;
  formatManager.registerBasicFormats();
  std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(f));
  if (reader == nullptr)
    return;
  const int ch = juce::jlimit(1, 4, static_cast<int>(reader->numChannels));
  juce::AudioBuffer<float> buf(ch, static_cast<int>(reader->lengthInSamples));
  if (!reader->read(&buf, 0, buf.getNumSamples(), 0, true, true))
    return;
  juce::String loadError;
  b.conv.loadBuffer(buf, reader->sampleRate, &loadError, f.getFileName());
  b.convIrBits = (reader->bitsPerSample > 0) ? (int)reader->bitsPerSample : 16;
  // Seed the active width from the IR type (the restore path mirrors the UI
  // load path, so the block's convWidthMono / convWidthStereo slots stay
  // coherent after a duplicate, paste, or app-restart re-hydrate).
  if (b.conv.hasIr()) {
    b.convApplyIrType(b.conv.rawChannelCount());
    b.conv.setParams(b.convParams());
  }
}
// Cabinet (EffectKind::Cabinet): re-hydrate both slots from their persisted
// paths (same E-2 law as the conv block). Each slot is independent: a
// missing/undecodable file leaves that slot empty (the UI's IR-missing
// recovery state + Load-IR re-hydrates), the other still restores.
void restoreCabinetIrInBlock(ChainBlock& b) {
  if (b.type != ChainBlockType::EFFECT || b.effectKind != EffectKind::Cabinet)
    return;
  auto restoreSlot = [&](int i, const juce::String& path) {
    if (path.isEmpty() || b.cab.hasIr(i))
      return;
    const juce::File f(path);
    if (!f.existsAsFile())
      return;
    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(f));
    if (reader == nullptr)
      return;
    const int ch = juce::jlimit(1, 4, static_cast<int>(reader->numChannels));
    juce::AudioBuffer<float> buf(ch, static_cast<int>(reader->lengthInSamples));
    if (!reader->read(&buf, 0, buf.getNumSamples(), 0, true, true))
      return;
    juce::String loadError;
    b.cab.loadBuffer(i, buf, reader->sampleRate, false, &loadError,
                     f.getFileName());
    // The live Phase detent (m03712): apply the stored setting now.
    b.cab.setSlotPhaseTime(i, (i == 0) ? b.cabPhaseTimeA : b.cabPhaseTimeB);
    const int fileBits = (reader->bitsPerSample > 0) ? (int)reader->bitsPerSample : 16;
    if (i == 0)
      b.cabIrBitsA = fileBits;
    else
      b.cabIrBitsB = fileBits;
  };
  restoreSlot(0, b.cabIrPathA);
  restoreSlot(1, b.cabIrPathB);
}
}  // namespace

void TONE3000Processor::restoreConvIrsLocked() {
  // Called while the caller still holds chainMutex — every restore site
  // (app start, preset, duplicate, paste) is already locked.
  for (Lane& l : lanes)
    for (auto& b : l)
      if (b != nullptr) {
        restoreConvIrInBlock(*b);
        restoreCabinetIrInBlock(*b);
      }
}


// Phase C: the convolver block's CURRENT kernel as waveform-strip data
// (envelope windows + geometry) for the UI strip. Message thread; the
// shared_ptr copy keeps the payload alive no matter what rebuilds follow.
juce::var TONE3000Processor::getConvPreview(const std::string& blockId) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type != ChainBlockType::EFFECT ||
      block->effectKind != EffectKind::Convolution)
    return juce::var();
  auto pv = block->conv.kernelPreview();
  if (pv == nullptr)
    return juce::var();
  juce::Array<juce::var> envL, envR;
  for (float v : pv->envL)
    envL.add(v);
  for (float v : pv->envR)
    envR.add(v);
  auto* obj = new juce::DynamicObject();
  obj->setProperty("sampleRate", pv->sampleRate);
  obj->setProperty("length", pv->length);
  obj->setProperty("channels", pv->channels);
  obj->setProperty("envL", juce::var(envL));
  obj->setProperty("envR", juce::var(envR));
  return juce::var(obj);
}

// Test-only: synchronously land a conv block's pending coalesced kernel
// rebuild (ConvolutionReverb's A6 settle timer, kRebuildSettleMs) so conv
// renders in tests are deterministic instead of racing the settle window.
// See the header contract next to loadConvIr.
void TONE3000Processor::flushConvRebuildForTest(const std::string& blockId) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type != ChainBlockType::EFFECT ||
      block->effectKind != EffectKind::Convolution)
    return;
  block->conv.flushPendingRebuildForTest();
}

juce::var TONE3000Processor::getCabinetPreview(const std::string& blockId) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type != ChainBlockType::EFFECT ||
      block->effectKind != EffectKind::Cabinet)
    return juce::var();
  auto* obj = new juce::DynamicObject();
  for (int s = 0; s < 2; ++s) {
    const juce::String tag = (s == 0) ? "A" : "B";
    auto pv = block->cab.kernelPreview(s);
    if (pv == nullptr) {
      obj->setProperty("loaded" + tag, 0);
      obj->setProperty("envL" + tag, juce::var(juce::Array<juce::var>{}));
      obj->setProperty("envR" + tag, juce::var(juce::Array<juce::var>{}));
      obj->setProperty("sampleRate" + tag, 0);
      obj->setProperty("length" + tag, 0);
      obj->setProperty("channels" + tag, 0);
      continue;
    }
    juce::Array<juce::var> envL, envR;
    for (float v : pv->envL)
      envL.add(v);
    for (float v : pv->envR)
      envR.add(v);
    obj->setProperty("loaded" + tag, 1);
    obj->setProperty("envL" + tag, juce::var(envL));
    obj->setProperty("envR" + tag, juce::var(envR));
    obj->setProperty("sampleRate" + tag, pv->sampleRate);
    obj->setProperty("length" + tag, pv->length);
    obj->setProperty("channels" + tag, pv->channels);
  }
  return juce::var(obj);
}

std::string TONE3000Processor::duplicateChainBlock(const std::string& sourceBlockId,
                                                   const juce::String& side, int index) {
  // Structural like reorder/move (a whole new block splices into the running
  // chain), so mute-splice instead of relying on one block's wet fade.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  const ChainBlock* source = findBlockById(sourceBlockId);
  if (source == nullptr || source->type == ChainBlockType::INSERT) {
    DBG("duplicateChainBlock: source not a tone block: " << sourceBlockId);
    return "";
  }
  if (editableLane(side) == nullptr) {
    DBG("duplicateChainBlock: the " << side << " lane is not live");
    return "";
  }

  pushChainHistory();

  // The settings ride the same per-block tree the undo/state paths use, so
  // "everything the block remembers" stays defined in exactly one place
  // (serializeBlockSettings/applyBlockSettings: gains, mix, enabled,
  // normalize, A2 size, EQ). Tone identity and model bytes are copied
  // directly: the clone re-loads its model cache-first, so it comes up
  // without a network round trip and sounds identical the moment the engine
  // lands.
  const std::string newId = juce::Uuid().toString().toStdString();
  auto clone = std::make_unique<ChainBlock>(newId, source->type);
  applyBlockSettings(*clone, serializeBlockSettings(*source));
  restoreConvIrInBlock(*clone);  // E-2: a copy re-hydrates its IR
  setToneOnBlock(*clone, source->toneId, source->toneJson, source->toneVar);
  clone->activeModelId = source->activeModelId;
  clone->modelCache = source->modelCache;
  clone->loaded = false;
  clone->modelLoading = true;
  clone->applyDefaultMixOnLoad = false;  // the copied mix is a setting, not a default

  landToneBlock(std::move(clone), side, index);
  DBG("Duplicated block " << sourceBlockId << " -> " << newId << " (" << side << " @ " << index
                          << ")");
  return newId;
}

bool TONE3000Processor::copyChainBlock(const std::string& blockId) {
  juce::ScopedLock lock(chainMutex);

  const ChainBlock* source = findBlockById(blockId);
  if (source == nullptr || source->type == ChainBlockType::INSERT) {
    DBG("copyChainBlock: source not a tone block: " << blockId);
    return false;
  }

  // A self-contained snapshot, not a reference: the same per-block tree the
  // undo/preset paths persist, plus the in-memory model bytes so a later
  // paste comes up offline. Copying never touches the chain, so no history
  // entry; the revision bump only publishes `canPasteBlock` to the UI.
  blockClipboardSettings = serializeBlockSettings(*source);
  blockClipboardModelCache = source->modelCache;

  bumpChainRevision();
  DBG("Copied block " << blockId << " to the block clipboard");
  return true;
}

std::string TONE3000Processor::pasteChainBlock(const juce::String& side, int index) {
  // Structural like duplicate: a whole new block lands in the running chain.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  if (!blockClipboardSettings.isValid()) {
    DBG("pasteChainBlock: clipboard is empty");
    return "";
  }
  if (editableLane(side) == nullptr) {
    DBG("pasteChainBlock: the " << side << " lane is not live");
    return "";
  }

  pushChainHistory();

  // Rebuild from the snapshot the way undo/preset restores do (fresh id: the
  // copied block may still be in the chain, and ids are globally unique).
  // The tone JSON is re-parsed rather than shared so nothing in the live
  // chain can mutate the clipboard behind our back (see switchModel, which
  // edits a block's toneVar in place).
  const std::string newId = juce::Uuid().toString().toStdString();
  const ChainBlockType type =
      chainBlockTypeFromString(blockClipboardSettings.getProperty("type").toString());
  auto block = std::make_unique<ChainBlock>(newId, type);
  applyBlockSettings(*block, blockClipboardSettings);
  restoreConvIrInBlock(*block);  // E-2: a paste re-hydrates its IR
  const juce::String toneJson = blockClipboardSettings.getProperty("toneJson").toString();
  setToneOnBlock(*block, blockClipboardSettings.getProperty("toneId", 0), toneJson,
                 juce::JSON::parse(toneJson));
  block->activeModelId = blockClipboardSettings.getProperty("activeModelId", 0);
  block->modelCache = blockClipboardModelCache;
  block->loaded = false;
  block->modelLoading = true;
  block->applyDefaultMixOnLoad = false;  // the copied mix is a setting, not a default

  landToneBlock(std::move(block), side, index);
  DBG("Pasted clipboard block -> " << newId << " (" << side << " @ " << index << ")");
  return newId;
}

bool TONE3000Processor::swapTone(const std::string& blockId, const juce::String& toneJsonString) {
  juce::ScopedLock lock(chainMutex);

  ChainBlock* block = findBlockById(blockId);
  // EFFECT blocks are never retyped: swapping a tone into one would silently
  // destroy the effect (the effect's identity IS its kind). Callers fall
  // through to loadTone on false, so the tone still lands — as its own new
  // block — which is the documented behaviour for a stale/absent target too.
  if (block == nullptr || block->type == ChainBlockType::INSERT ||
      block->type == ChainBlockType::EFFECT) {
    DBG("swapTone: block not found or is insert/effect block: " << blockId);
    return false;
  }

  const ParsedTone parsed = parseToneForLoading(toneJsonString);
  if (!parsed.valid)
    return false;

  pushChainHistory();

  retoneBlock(*block, parsed);
  DBG("Swapped tone on block " << blockId << " -> tone " << parsed.toneId);

  bumpChainRevision();
  queueToneLoad(blockId, parsed.firstModelId, parsed.modelUrl, parsed.modelName, parsed.type);

  return true;
}

// #############################
// AUDITION
// #############################
//
// An audition is an ordinary tone block in a lane, so the audio path, the
// background loader, latency and the tail length treat it like any other;
// what sets it apart is that `audition` remembers what the chain holds at
// its position, and every snapshot stores that instead (committedBlock).
// See beginAudition in Processor.h for the contract.

const ChainBlock* TONE3000Processor::committedBlock(const ChainBlock& live) const {
  return audition && audition->blockId == live.id ? audition->committed.get() : &live;
}

std::unique_ptr<ChainBlock> TONE3000Processor::detachCommittedTone(ChainBlock& block) {
  auto committed = std::make_unique<ChainBlock>(block.id, block.type);
  applyBlockSettings(*committed, serializeBlockSettings(block));  // params and EQ
  setToneOnBlock(*committed, block.toneId, block.toneJson, block.toneVar);
  committed->activeModelId = block.activeModelId;
  // The bytes go along: they are what a save embeds meanwhile, and what the
  // tone reloads from if the audition is cancelled.
  committed->modelCache = std::move(block.modelCache);
  block.modelCache.clear();
  return committed;
}

bool TONE3000Processor::beginAudition(const juce::String& toneJsonString,
                                      const std::string& targetId) {
  juce::ScopedLock lock(chainMutex);

  const ParsedTone parsed = parseToneForLoading(toneJsonString);
  if (!parsed.valid)
    return false;

  ChainBlock* block = audition ? findBlockById(audition->blockId) : nullptr;
  if (block != nullptr) {
    // Already auditioning: the next tone takes over the same block.
    retoneBlock(*block, parsed);
  } else if (ChainBlock* target = findBlockById(targetId);
             target != nullptr && target->type != ChainBlockType::INSERT) {
    audition = Audition{target->id, detachCommittedTone(*target)};
    retoneBlock(*target, parsed);
    block = target;
  } else {
    std::unique_ptr<ChainBlock> slot;
    block = &placeToneBlock(makeToneBlock(parsed), targetId, &slot);
    audition = Audition{block->id, std::move(slot)};
  }

  bumpChainRevision();
  queueToneLoad(block->id, parsed.firstModelId, parsed.modelUrl, parsed.modelName, parsed.type);
  return true;
}

bool TONE3000Processor::commitAudition() {
  juce::ScopedLock lock(chainMutex);
  if (!audition)
    return false;
  if (findBlockById(audition->blockId) == nullptr) {
    audition.reset();
    return false;
  }
  // Snapshots still describe the chain from before the audition, which is
  // exactly the undo step choosing this tone should leave behind.
  pushChainHistory();
  audition.reset();
  bumpChainRevision();
  return true;
}

bool TONE3000Processor::cancelAudition() {
  std::string blockId;
  bool inPlace = false;
  {
    juce::ScopedLock lock(chainMutex);
    if (!audition)
      return false;
    blockId = audition->blockId;
    inPlace = audition->committed != nullptr &&
              audition->committed->type != ChainBlockType::INSERT;
  }

  // Leaving a slot is a removal: glide the block to bypass before it goes
  // (see removeChainBlock). In place, the returning model hands over engine
  // to engine in the loader instead.
  if (!inPlace)
    requestSwapFadeAndWait(blockId);

  std::unique_ptr<ChainBlock> retired;  // destroyed after the lock (engine teardown)
  {
    juce::ScopedLock lock(chainMutex);
    if (!audition || audition->blockId != blockId)
      return false;  // a restore ended it meanwhile
    Audition ended = std::move(*audition);
    audition.reset();
    bumpChainRevision();

    if (inPlace) {
      ChainBlock* block = findBlockById(blockId);
      if (block == nullptr)
        return false;
      ChainBlock& own = *ended.committed;
      setToneOnBlock(*block, own.toneId, own.toneJson, own.toneVar);
      block->activeModelId = own.activeModelId;
      block->modelCache = std::move(own.modelCache);
      block->loadFailed = false;
      block->modelLoading = true;
      queueActiveModelLoad(*block);  // cache-first: the bytes came back with it
      return true;
    }

    for (auto& l : lanes) {
      auto it = std::find_if(l.begin(), l.end(), [&blockId](const std::unique_ptr<ChainBlock>& b) {
        return b->id == blockId;
      });
      if (it == l.end())
        continue;
      retired = std::move(*it);
      if (ended.committed != nullptr)
        *it = std::move(ended.committed);  // the slot is back, under its own id
      else
        l.erase(it);
      alignLaneLengths();
      refreshIrTailLength();
      break;
    }
  }
  return retired != nullptr;
}

bool TONE3000Processor::refreshToneMetadata(const juce::String& toneJsonString) {
  const juce::var freshVar = juce::JSON::parse(toneJsonString);
  juce::DynamicObject* fresh = freshVar.getDynamicObject();
  if (fresh == nullptr)
    return false;
  const int toneId = fresh->getProperty("id");
  if (toneId == 0)
    return false;

  juce::ScopedLock lock(chainMutex);

  bool changed = false;
  for (auto& l : lanes) {
    for (auto& block : l) {
      if (block->type == ChainBlockType::INSERT || block->toneId != toneId)
        continue;
      // Local tones have no catalog behind them; a same-id API tone is a
      // different thing entirely and must never overwrite one.
      if (static_cast<bool>(block->toneVar["local"]))
        continue;

      // Fresh payload wholesale, except the stored models array: native
      // persists only the active model, and queueActiveModelLoad / retry /
      // switchModel resolve the download URL from that entry. The API
      // payload's models list has no such guarantee.
      juce::var mergedVar = freshVar.clone();
      mergedVar.getDynamicObject()->setProperty("models", block->toneVar["models"]);
      const juce::String mergedJson = juce::JSON::toString(mergedVar);
      if (mergedJson == block->toneJson)
        continue;

      setToneOnBlock(*block, toneId, mergedJson, mergedVar);
      changed = true;
    }
  }

  if (changed) {
    DBG("Refreshed metadata for tone " << toneId);
    bumpChainRevision();
  }
  return changed;
}

bool TONE3000Processor::switchModel(const std::string& blockId, int modelId,
                                    const juce::var& modelData) {
  juce::ScopedLock lock(chainMutex);

  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr) {
    DBG("Block not found: " << blockId);
    return false;
  }

  if (!block->toneVar.isObject()) {
    DBG("Block has no parsed tone metadata");
    return false;
  }

  // Native only stores the *active* model (the catalog lives on the API and
  // the UI pages it in), so the switch always carries the full model object.
  juce::DynamicObject* model = modelData.getDynamicObject();
  if (model == nullptr || static_cast<int>(model->getProperty("id")) != modelId ||
      model->getProperty("model_url").toString().isEmpty()) {
    DBG("switchModel: missing or invalid model data for ID: " << modelId);
    return false;
  }

  const juce::String modelUrl = model->getProperty("model_url").toString();
  const juce::String modelName = model->getProperty("name").toString();

  DBG("Queueing model switch: " << modelName << " (ID: " << modelId << ")");

  pushChainHistory();

  // The new model becomes the tone's sole stored model. Local tones keep
  // their full model list instead (the picked model is already in it; see
  // parseToneForLoading), so only the active id moves.
  if (!static_cast<bool>(block->toneVar["local"])) {
    juce::Array<juce::var> models;
    models.add(modelData);
    block->toneVar.getDynamicObject()->setProperty("models", models);
    block->toneJson = juce::JSON::toString(block->toneVar);
    block->toneSummary = makeToneSummary(block->toneVar);
  }

  // The previous engine keeps processing (loaded stays true) while the new
  // model downloads/prepares; the swap itself is spliced in with a fade.
  block->activeModelId = modelId;
  block->modelLoading = true;
  block->loadFailed = false;
  bumpChainRevision();

  struct SwitchModelJob : public juce::ThreadPoolJob {
    TONE3000Processor& processor;
    std::string blockId;
    int modelId;
    juce::String modelUrl;
    juce::String modelName;

    SwitchModelJob(TONE3000Processor& p, const std::string& bid, int mid,
                  const juce::String& url, const juce::String& name)
        : ThreadPoolJob("Switch Model"), processor(p), blockId(bid), modelId(mid), modelUrl(url),
          modelName(name) {}

    JobStatus runJob() override {
      processor.switchModelInBackground(blockId, modelId, modelUrl, modelName);
      return jobHasFinished;
    }
  };

  loadingThreadPool.addJob(new SwitchModelJob(*this, blockId, modelId, modelUrl, modelName), true);

  return true;
}

bool TONE3000Processor::removeChainBlock(const std::string& blockId) {
  // Removal is bypass, so glide the block's wet mix to bypass first; then
  // detaching it is inaudible. Bounded wait (~one fade; skipped when audio
  // is stopped), on the message thread, imperceptible for a click gesture.
  requestSwapFadeAndWait(blockId);

  // Detached under the lock, destroyed after releasing it: engine teardown
  // (NAM graph, convolution state) is heavy and the audio thread may be
  // waiting on chainMutex.
  std::unique_ptr<ChainBlock> removed;
  {
    juce::ScopedLock lock(chainMutex);

    for (auto& chain : lanes) {
      auto it = std::find_if(
          chain.begin(), chain.end(),
          [&blockId](const std::unique_ptr<ChainBlock>& block) { return block->id == blockId; });
      if (it != chain.end()) {
        if (isInsertBlock(*it)) {
          DBG("Cannot remove insert block");
          return false;
        }
        pushChainHistory();
        removed = std::move(*it);
        // Persistent gap (the m02657 design, restored for the node-view
        // "removing a block shoves everything after it back a slot" report;
        // the Dec-7 merge-port compaction is superseded again): leave a
        // fresh INSERT placeholder at the erase position so every block to
        // the right of the hole keeps its slot. The lane balances itself --
        // normalizeLaneInserts sees one fewer tone (its required count grows
        // by one) against one more insert, so it neither trims nor pads.
        const auto gapPos = static_cast<size_t>(it - chain.begin());
        chain.erase(it);
        chain.insert(chain.begin() + static_cast<std::ptrdiff_t>(gapPos),
                     makeInsertBlock());
        // Dropping below the baseline grows the row back to it (at the end).
        alignLaneLengths();
        refreshIrTailLength();  // a long-tailed IR may just have left the chain
        bumpChainRevision();
        break;
      }
    }
  }

  if (removed == nullptr) {
    DBG("Failed to remove chain block: " << blockId << " (not found)");
    return false;
  }

  DBG("Removed chain block: " << blockId);
  return true;
}

bool TONE3000Processor::reorderChainBlocks(const std::vector<std::string>& newOrder) {
  // Reordering nonlinear blocks changes the chain's waveform discontinuously
  // (no single block to fade), so mute-splice: glide the chain output to
  // silence, apply, glide back (~25 ms each way; see ChainEditFade).
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  // The lane is inferred from the ids themselves: the order must be a
  // permutation of exactly one lane. (Block ids are unique across lanes.)
  auto isPermutationOf = [](const std::vector<std::unique_ptr<ChainBlock>>& chain,
                            const std::vector<std::string>& order) {
    if (order.empty() || order.size() != chain.size())
      return false;
    std::vector<std::string> chainIds, orderIds = order;
    for (const auto& block : chain)
      chainIds.push_back(block->id);
    std::sort(chainIds.begin(), chainIds.end());
    std::sort(orderIds.begin(), orderIds.end());
    return chainIds == orderIds;
  };

  std::vector<std::unique_ptr<ChainBlock>>* target = nullptr;
  for (auto& l : lanes)
    if (isPermutationOf(l, newOrder)) {
      target = &l;
      break;
    }

  if (target == nullptr) {
    DBG("Failed to reorder chain blocks: order is not a permutation of a lane");
    return false;
  }
  auto& chain = *target;

  pushChainHistory();

  std::vector<std::unique_ptr<ChainBlock>> reorderedBlocks;
  reorderedBlocks.reserve(chain.size());
  std::vector<std::unique_ptr<ChainBlock>> originalBlocks = std::move(chain);

  for (const std::string& blockId : newOrder) {
    auto it = std::find_if(
        originalBlocks.begin(), originalBlocks.end(),
        [&blockId](const std::unique_ptr<ChainBlock>& block) {
          return block && block->id == blockId;
        });
    reorderedBlocks.push_back(std::move(*it));
  }

  chain = std::move(reorderedBlocks);
  alignLaneLengths();
  bumpChainRevision();
  DBG("Successfully reordered chain blocks (including insert block)");
  return true;
}

bool TONE3000Processor::moveBlockToChain(const std::string& blockId, const juce::String& side,
                                         int index) {
  // Cross-lane moves change two lanes at once; mute-splice like reorder.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  Lane* const target = editableLane(side);
  if (target == nullptr) {
    DBG("moveBlockToChain: the " << side << " lane is not live");
    return false;
  }

  // From any other live lane (the Right chain is out of the rig in mono).
  Lane* source = nullptr;
  Lane::iterator it;
  for (const ChainSide candidate : kChainSides) {
    Lane& l = lane(candidate);
    it = std::find_if(l.begin(), l.end(), [&blockId](const std::unique_ptr<ChainBlock>& block) {
      return block && block->id == blockId;
    });
    if (it != l.end()) {
      source = laneLive(candidate) ? &l : nullptr;
      break;
    }
  }
  if (source == nullptr || source == target) {
    DBG("moveBlockToChain: block not found in another live lane: " << blockId);
    return false;
  }
  // Unrouted, each chain keeps its own baseline of empty slots, so a slot
  // moved across would be undone on the spot. On a routed rig the lanes
  // next to a branch or merge point hold exactly what the user puts in
  // them, and an empty slot carried across is how room is made there.
  if (isInsertBlock(*it) && !chainBranch.active && !chainMerge.active) {
    DBG("moveBlockToChain: insert slots stay in their lane");
    return false;
  }

  pushChainHistory();

  auto block = std::move(*it);
  source->erase(it);
  index = juce::jlimit(0, static_cast<int>(target->size()), index);
  target->insert(target->begin() + index, std::move(block));

  alignLaneLengths();

  bumpChainRevision();
  DBG("Moved block " << blockId << " to the " << side << " lane at index " << index);
  return true;
}

// A background download/prepare failed: leave the block unloaded but flip
// loadFailed (with a revision bump) so the UI swaps its loading dots for a
// retry affordance instead of spinning forever.
void TONE3000Processor::markBlockLoadFailed(const std::string& blockId, int modelId) {
  // The previous engine kept playing during the download; the UI already
  // shows the new tone/model, so on failure the block drops out of
  // processing to match, glided to bypass first, never spliced.
  requestSwapFadeAndWait(blockId, false, modelId);

  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr)
    return;
  if (block->activeModelId != modelId) {
    // Superseded by a newer switch/swap while this one fetched; that job
    // owns the block's loading state now. Stomping here would drop the
    // newer model out of processing (a silent bypass-to-dry) and park the
    // block on a retry that doesn't belong to it.
    juce::Logger::writeToLog("[ModelLoader] Load failed for model " + juce::String(modelId) +
                             " superseded on block " + juce::String(blockId) + " (active " +
                             juce::String(block->activeModelId) + "); not marking failed");
    return;
  }
  juce::Logger::writeToLog("[ModelLoader] Load failed for block " + juce::String(blockId) +
                           ", showing retry");
  block->loaded = false;
  block->loadFailed = true;
  block->modelLoading = false;
  block->swapFadePending.store(false);  // never leave the block faded out
  bumpChainRevision();
}

// Re-queue the block's active model (retry after a failed download). The
// background loader is cache-first, so this only hits the network for the
// bytes that actually failed to arrive.
bool TONE3000Processor::retryModelLoad(const std::string& blockId) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type == ChainBlockType::INSERT || !block->loadFailed)
    return false;

  block->loadFailed = false;
  block->modelLoading = true;
  bumpChainRevision();  // back to the loading state in the UI
  queueActiveModelLoad(*block);
  return true;
}

// Test seam (see the declaration): mirrors the RT catch path's flag plant so
// tests can pin what the getChainState drain turns an RT failure into.
void TONE3000Processor::flagBlockRtProcessingFailedForTesting(const std::string& blockId) {
  juce::ScopedLock lock(chainMutex);
  if (ChainBlock* block = findBlockById(blockId)) {
    block->loaded = false;
    block->rtProcessingFailed.store(true);
    bumpChainRevision();  // wake the UI poll so the flag is drained
  }
}

// Test seam (see the declaration; Audit W2-2): arms/disarms the IR branch's
// fault injection, so a test drives the REAL audio-thread catch instead of
// planting its outcome.
void TONE3000Processor::flagBlockIrThrowForTesting(const std::string& blockId, bool on) {
  juce::ScopedLock lock(chainMutex);
  if (ChainBlock* block = findBlockById(blockId))
    block->rtTestThrowInIr.store(on);
}

// Test seam (see the declaration): what a block's load derived from the
// baked-latency probe — the gated values the audio path consumes plus the
// raw gate diagnostics. findBlockById takes no lock of its own, so the
// ScopedLock here is the only one (no recursion).
TONE3000Processor::NamBlockLatencyInfo TONE3000Processor::getNamBlockLatencyInfoForTesting(
    const std::string& blockId) {
  NamBlockLatencyInfo info;
  juce::ScopedLock lock(chainMutex);
  if (ChainBlock* block = findBlockById(blockId)) {
    info.latencySamples = block->latencySamples;
    info.polarityInverted = block->polarityInverted;
    info.peakRatio = block->latencyPeakRatio;
    info.lobeRatio = block->latencyLobeRatio;
    info.ambiguous = block->latencyAmbiguous;
  }
  return info;
}

void TONE3000Processor::loadToneInBackground(const std::string& blockId, int firstModelId,
                                             const juce::String& modelUrl,
                                             const juce::String& modelName, ChainBlockType type) {
  DBG("[Background] Loading tone for block: " << blockId);

  std::vector<uint8_t> modelData = fetchModelFromUrl(modelUrl);
  if (modelData.empty()) {
    DBG("[Background] Failed to fetch model from URL");
    markBlockLoadFailed(blockId, firstModelId);
    return;
  }

  const juce::String filename =
      modelName + (isNamLikeBlock(type) ? ".nam" : ".wav");

  double namSlimSize = 0.0;
  {
    juce::ScopedLock lock(chainMutex);
    ChainBlock* block = findBlockById(blockId);
    if (block == nullptr) {
      juce::Logger::writeToLog("[Background] Tone load dropped, block not found: " +
                               juce::String(blockId));
      return;
    }

    block->modelCache[firstModelId] = modelData;
    namSlimSize = block->namSlimSize;
  }

  PreparedBlockModel prepared = prepareBlockModelOffThread(type, modelData, filename, namSlimSize);
  const bool applied = prepared.success;

  // A swapped tone's previous engine may still be audibly processing; let
  // the audio thread fade it out before the outcome is applied. On success
  // the wet path mutes in place (the dry input is never exposed, see
  // ChainBlock.h); on failure the block is dropped from processing, so it
  // glides to bypass, which is what plays afterwards. A job superseded
  // mid-load arms nothing — the newer job owns the block's fade state.
  const bool fadeArmed = requestSwapFadeAndWait(blockId, prepared.success, firstModelId);

  {
    juce::ScopedLock lock(chainMutex);

    ChainBlock* block = findBlockById(blockId);
    if (block == nullptr) {
      DBG("[Background] Block not found after prepare: " << blockId);
      return;
    }

    if (!applied)
      block->modelCache.erase(firstModelId);

    if (block->activeModelId != firstModelId) {
      // Superseded by a newer switch/swap while this one loaded; that job
      // owns the block's loading state now; make sure a fade *this* job
      // armed can't leave the block faded out (never clear one the newer
      // job armed — cancelling it would splice its engine swap un-faded).
      if (fadeArmed)
        block->swapFadePending.store(false);
      return;
    }

    applyPreparedModelToChainBlock(*block, type, prepared);
  }
  // `prepared` now holds the block's *previous* engines (if any); they are
  // destroyed here, after the lock; teardown is too heavy to hold it.

  if (applied) {
    DBG("[Background] Successfully loaded tone for block: " << blockId);
  }
}

void TONE3000Processor::switchModelInBackground(const std::string& blockId, int modelId,
                                                const juce::String& modelUrl,
                                                const juce::String& modelName) {
  DBG("[Background] Switching model for block: " << blockId << " to model ID: " << modelId);

  std::vector<uint8_t> modelData;
  bool needsFetch = false;
  ChainBlockType blockTypeForPrepare = ChainBlockType::NAM;
  double namSlimSize = 0.0;

  {
    juce::ScopedLock lock(chainMutex);

    ChainBlock* block = findBlockById(blockId);
    if (block == nullptr) {
      juce::Logger::writeToLog("[Background] Load dropped, block not found: " + juce::String(blockId));
      return;
    }

    if (block->activeModelId != modelId) {
      juce::Logger::writeToLog("[Background] Load for model " + juce::String(modelId) +
                               " superseded before it started (block " + juce::String(blockId) + ")");
      return;
    }

    // Key the prepare off the *tone's* format, not block->type: during an
    // in-flight tone swap the block keeps its previous type (that engine is
    // still processing) while this job builds the new tone's engine.
    blockTypeForPrepare = toneEngineType(block->toneVar, block->type);
    namSlimSize = block->namSlimSize;
    auto cacheIt = block->modelCache.find(modelId);

    if (cacheIt != block->modelCache.end()) {
      DBG("[Background] Using cached model data");
      modelData = cacheIt->second;
    } else {
      needsFetch = true;
    }
  }

  if (needsFetch) {
    DBG("[Background] Fetching model from URL: " << modelUrl);
    modelData = fetchModelFromUrl(modelUrl);

    if (modelData.empty()) {
      DBG("[Background] Failed to fetch model from URL");
      markBlockLoadFailed(blockId, modelId);
      return;
    }
  } else {
    // Local-model stash upkeep for cache-hit loads (fetches do their own in
    // fetchModelFromUrl); no-op for catalog URLs.
    refreshLocalStashCopy(modelUrl, modelData);
  }

  const juce::String filename =
      modelName + (isNamLikeBlock(blockTypeForPrepare) ? ".nam" : ".wav");

  PreparedBlockModel prepared =
      prepareBlockModelOffThread(blockTypeForPrepare, modelData, filename, namSlimSize);
  const bool applied = prepared.success;

  // The outgoing model keeps processing until this moment; fade it out on
  // the audio thread so the outcome can't click. On success the wet path
  // mutes in place (an engine swap must never expose the block's dry input:
  // at 100% mix that's a burst of the un-cabbed/un-ampped signal, see
  // ChainBlock.h); on a failed prepare the block is dropped, so it glides
  // to bypass instead. A job superseded mid-load arms nothing — the newer
  // job owns the block's fade state.
  const bool fadeArmed = requestSwapFadeAndWait(blockId, prepared.success, modelId);

  {
    juce::ScopedLock lock(chainMutex);

    ChainBlock* block = findBlockById(blockId);
    if (block == nullptr) {
      DBG("[Background] Block was removed during fetch/install");
      return;
    }

    // States saved before the HTTP status check carry cached error bodies.
    if (!applied)
      block->modelCache.erase(modelId);
    else if (needsFetch)
      block->modelCache[modelId] = modelData;

    if (block->activeModelId != modelId) {
      // Superseded by a newer switch/swap while this one downloaded; that
      // job owns the block's loading state now. The bytes stay cached above.
      // Make sure a fade *this* job armed can't leave the block faded out
      // (never clear one the newer job armed — cancelling it would splice
      // its engine swap un-faded).
      if (fadeArmed)
        block->swapFadePending.store(false);
      return;
    }

    applyPreparedModelToChainBlock(*block, blockTypeForPrepare, prepared);
  }
  // `prepared` now holds the block's *previous* engines (if any); they are
  // destroyed here, after the lock; teardown is too heavy to hold it.

  if (applied) {
    DBG("[Background] Successfully switched to model ID: " << modelId);
  }
}

// Promote a settled continuous gesture (knob/EQ drag) into a real revision
// bump. Mid-gesture edits only record a timestamp (deferredRevisionBump);
// once the gesture has been quiet for kGestureSettleMs the next revision
// check converges everyone on the final values with a single full resync.
// Called by the editor's push timer and by getChainState.
juce::uint32 TONE3000Processor::getCurrentChainRevision() const {
  if (const auto pendingAt = pendingParamBumpAt.load(); pendingAt != 0 &&
      juce::Time::currentTimeMillis() - pendingAt >= kGestureSettleMs) {
    pendingParamBumpAt.store(0);
    bumpChainRevision();
  }
  return chainRevision.load();
}

juce::var TONE3000Processor::getChainState(int knownRevision) const {
  // Per-block copy of everything the payload needs. juce::String and
  // juce::var are refcounted, so a row copy is a handful of pointer bumps.
  // The DynamicObject building (hash-map inserts, many small allocations)
  // is deferred until after chainMutex is released, so a UI resync
  // can't stall the audio thread on lock contention.
  struct BlockRow {
    juce::String id;
    bool isInsert = false;
    juce::var toneSummary;
    int toneId = 0;
    int activeModelId = 0;
    bool loaded = false, loadFailed = false, modelLoading = false, irLong = false;
    bool hasInputDbu = false, hasOutputDbu = false;
    double inputDbu = 0.0, outputDbu = 0.0;
    bool enabled = true, normalize = true;
    double slimSize = 0.0;
    float inputGain = 0.5f, outputGain = 0.5f, mix = 1.0f;
    juce::var eq;
    bool rtFailed = false;
    // Built-in effect (Delay / Chorus).
    bool isEffect = false;
    EffectKind effectKind = EffectKind::Delay;
    double delayTimeMs = 250.0, delayFeedback = 0.35, delayDamping = 0.0;
    int delayMode = 0; double delayPing = 0.0, delayHeads = 0.0, delayChip = 0.0;
    double delayMod = 0.0, delayMmRateHz = Delay::kRateMmDefaultHz, delayMagRateHz = Delay::kRateWobbleDefaultHz, delayRateHz = Delay::kRateModDefaultHz;
    double delaySpread = 0.0;
    double delayBpm = 120.0;
    int delaySubdivision = 6;
    bool delaySynced = false;

    // Studio Delay (EffectKind::StudioDelay) — 17-mode modelled delay.
    int studioDelayMode = 0;
    double studioDelayTimeMs = 320.0, studioDelayFeedback = 0.35,
        studioDelayTone = 0.5, studioDelaySpread = 0.0;
    double studioDelayMod = 0.0, studioDelayDensity = 0.0,
        studioDelayDucking = 0.0, studioDelayModRate = 0.5,
        studioDelayEqLow = 0.0, studioDelayDiffSize = 0.5,
        studioDelayColorDrive = 0.0, studioDelayColorAge = 0.0,
        studioDelayStyle = 1; bool studioDelayTapA = false, studioDelayTapB = false,
        studioDelayTapC = false, studioDelayTapD = false;
    bool studioDelayDcBlock = true;
    double studioDelayWidth = 0.5;  // 0..1 M/S width fold (scheme (a))
    double studioDelayAir = 0.0;    // 0..1 wet-side high-shelf sparkle (Air)

    // Overdrive (EffectKind::Overdrive) — 12-pedal drive multimeter.
    int overdriveMode = 0;
    double overdriveDrive = 0.5, overdriveTone = 0.5, overdriveLevel = 0.5;

    // RetroReverb (EffectKind::RetroReverb) — 6-program modelled retro reverb.
    int retroReverbMode = 0;
    double retroReverbDecay = 0.5, retroReverbPre = 0.2, retroReverbDiffusion = 0.15;
    double retroReverbCrossover = 0.5, retroReverbTreble = 0.5, retroReverbMid = 0.5;
    double retroReverbBass = 0.5, retroReverbModRate = 0.25, retroReverbModDepth = 0.4;
    double retroReverbDirt = 0.0, retroReverbWidth = 0.5;
    double retroReverbAlt = 0.0;  // 0/1 alternate voicing (XL modes 6..27 only)

    // RackReverb (EffectKind::RackReverb) -- 80s studio-rack reverb. The mode
    // is a preset loader; the continuous fields default to the mode-5 (Hall)
    // preset values, the character controls to their bit-identity
    // defaults (see ChainBlock.h).
    int rackReverbMode = 5;
    double rackReverbDecay = 0.7571;
    double rackReverbDamp = 0.5;
    double rackReverbPre = 0.3125;
    double rackReverbDiffuse = 0.55;
    double rackReverbEarly = 0.22;
    double rackReverbLate = 0.2;
    double rackReverbSize = 0.3714;
    double rackReverbBits = 3.0;
    double rackReverbNoise = 0.0;
    double rackReverbDark = 0.16667;
    double rackReverbHp = 0.15;
    double rackReverbDrive = 0.0;
    double rackReverbWidth = 0.5;
    double rackReverbRate48 = 1.0;
    double rackReverbModRate = 0.05;
    double rackReverbModDepth = 0.0;
    double rackReverbVint = 0.0;

    // StudioCompressor (EffectKind::StudioCompressor) -- 8-character studio comp.
    // The block starts in OPTO (mode 0): ratio/attack/release are the additive
    // OPTO controls whose factory default is the RIGHT end (1.0) = the original
    // opto behaviour (bit-identical). A mode change re-seeds the character's
    // voicing (StudioCompressor::defaultsForMode, applied in the
    // studioCompressorMode handler); threshold stays 0.5 here (FET BLUE's -10 dB
    // default is applied on entering that mode).
    int studioCompressorMode = 0;
    double studioCompressorThreshold = 0.5, studioCompressorRatio = 1.0,
        studioCompressorAttack = 1.0, studioCompressorRelease = 1.0;
    double studioCompressorMakeup = 0.5, studioCompressorMix = 1.0,
        studioCompressorKnee = 0.0, studioCompressorDrive = 0.0;
    double studioCompressorSag = 0.0;        // 0..1 -> 0..3 dB gain-reduction-dependent droop (0 = off)
    double studioCompressorZeroLatency = 1.0;  // 1.0 = pad OFF (default), 0.0 = ON
    double studioCompressorScHp = 0.0;        // 0 = Off, (0..1] -> 20..500 Hz log (detector only)
    double studioCompressorEqLowFreq = 0.465; // 0..1 -> 30..400 Hz log
    double studioCompressorEqLowGain = 0.5;   // 0..1 -> -12..+12 dB
    double studioCompressorEqMidFreq = 0.5;   // 0..1 -> 200..5000 Hz log
    double studioCompressorEqMidGain = 0.5;   // 0..1 -> -12..+12 dB
    double studioCompressorEqMidQ = 0.143;    // 0..1 -> 0.5..4.0 linear
    double studioCompressorEqHighFreq = 0.667;// 0..1 -> 2000..16000 Hz log
    double studioCompressorEqHighGain = 0.5;  // 0..1 -> -12..+12 dB
    double studioCompressorHighQuality = 0.0; // LEGACY NO-OP (superseded by studioCompressorLatencyMode)
    double studioCompressorLatencyMode = 1.0; // 0 = None, 1 = Stan (default), 2 = HQ

    // StudioReverb (EffectKind::StudioReverb) -- modelled studio reverb.
    int studioReverbMode = 0;
    double studioReverbDecay = 0.5, studioReverbPre = 0.2, studioReverbSize = 0.5;
    double studioReverbDiffusion = 0.5, studioReverbLoCut = 0.0, studioReverbHiCut = 1.0;
    double studioReverbTone = 0.5, studioReverbWidth = 0.5;
    // Mod defaults derive from ChainBlock.h's voice-0 factory seed (the same
    // computation a fresh chain block starts with), not literals: the DSP side
    // re-seeds mod from the voice and deliberately does not persist it, so a
    // mirror literal drifts (it did: 0.25/0.4 vs the ported range math).
    double studioReverbModRate = srverbVoice0ModRate01();
    double studioReverbModDepth = srverbVoice0ModDepth01(), studioReverbDuck = 0.0;
    double studioReverbSpace = 1.0;  // 0/1/2 (0 = Tight, 1 = Normal, 2 = Lush)

    // BbdDelay (EffectKind::BbdDelay) -- analog bucket-brigade delay.
    // Defaults MUST equal the ChainBlock.h / BbdDelay::Params / ChainState /
    // ProcessorState fallbacks (house rule: engine-defaults == chain-defaults).
    // (The row once carried stale 0.5/0.4/1.0 defaults that drifted from the
    // engine's 0.135/0.3/0.0 -- aligned by the 2026-12 mode wave.)
    int bbdDelayMode = 0;
    double bbdDelayTime = 0.135, bbdDelayFeedback = 0.3, bbdDelayTone = 0.5;
    double bbdDelayModRate = 0.5, bbdDelayModDepth = 0.5;
    double bbdDelayWidth = 0.5, bbdDelayGrain = 0.0;
    double bbdDelayDirt = 0.0;
    double bbdDelayTime2 = 0.2, bbdDelayTime3 = 0.3;
    double bbdDelayLevel2 = 1.0, bbdDelayLevel3 = 1.0;
    double bbdDelayTap2 = 0.0, bbdDelayTap3 = 0.0;
    double bbdDelayTap1 = 1.0;       // 0/1: the MAIN read into the wet sum (default ON)

    // TapeEcho (EffectKind::TapeEcho) -- three-head tape delay + spring reverb.
    // All stored 0..1 except age (0..2).
    double tapeEchoHead1 = 1.0, tapeEchoHead2 = 0.0,
        tapeEchoHead3 = 0.0, tapeEchoRev = 0.0;
    double tapeEchoRate = 0.5, tapeEchoIntensity = 0.3, tapeEchoInput = 0.8;
    double tapeEchoRecord = 1.0, tapeEchoAge = 0.0, tapeEchoNoise = 0.0;
    double tapeEchoHum = 0.0, tapeEchoWow = 0.25, tapeEchoBass = 0.5;
    double tapeEchoTreble = 0.5, tapeEchoEchoLevel = 0.7;
    double tapeEchoReverbLevel = 0.5, tapeEchoSpring = 1.0, tapeEchoSync = 0.0;
    double tapeEchoEchoPan = 0.5, tapeEchoReverbPan = 0.5;
    double tapeEchoDwell = 0.7;
    double tapeEchoSpringSize = 0.8, tapeEchoSpringDecay = 0.8;
    double tapeEchoSpringDark = 0.65, tapeEchoSpringDiffuse = 0.60;
    double tapeEchoWidth = 0.5;          // 0..1 stereo WIDTH of the wet (M/S fold; 0 = mono, 0.5 = native, 1 = extended)
    double tapeEchoDetune = 0.5;         // 0..1 tape speed DETUNE (0.5 = 0 %, ends = +/-3 %)
    int tapeEchoMode = 0;            // 0..6 (TapeEcho::kNumModes); 0 = Standard (mode wave; APPEND-ONLY save contract)
    double tapeEchoPingPong = 0.0;   // 0/1 ping-pong toggle (round 2; rackDelayPingPong precedent; APPEND-ONLY save contract)
    // Imperator (EffectKind::Imperator): single-channel overdrive; volume
    // stores the audio-taper gain, clipMode/supply are 3-pos selects.
    double imperatorDrive = 0.5;
    double imperatorTone = 0.5;
    double imperatorPresence = 0.0;
    double imperatorVolume = 0.126;
    double imperatorClipMode = 1;
    double imperatorSupply = 0;
    // Timotheos (EffectKind::Timotheos): transparent overdrive; clip/supply
    // are 0..2 selects and level stores the knob position (engine owns the
    // taper).
    double timotheosDrive = 0.40;
    double timotheosBass = 0.55;
    double timotheosTone = 0.45;
    double timotheosLevel = 0.65;
    double timotheosClip = 1;
    double timotheosSupply = 0;
    // Echo Boost (EffectKind::EchoBoost): single-JFET clean boost; mode /
    // trimLink / outputLoad are small-int selects, volume is the knob
    // position (engine owns the bridged law).
    double echoBoostVolume = 0.5;
    double echoBoostMode = 2;
    double echoBoostInputTrim = 0.5;
    double echoBoostOutputTrim = 0.5;
    double echoBoostTrimLink = 0;
    double echoBoostOutputLoad = 0;

    // StudioChorus (EffectKind::StudioChorus) -- studio chorus block. All stored 0..1.
    int studioChorusMode = 0;       // 0..9 (StudioChorus::kNumModes); preset loader
    double studioChorusRate = 0.30, studioChorusDepth = 0.5,
        studioChorusOffset = 0.5;
    double studioChorusWidth = 0.70, studioChorusColor = 0.5,
        studioChorusTone = 0.5;
    double studioChorusInput = 0.5, studioChorusOutput = 0.5,
        studioChorusPan = 0.5;
    double studioChorusDelay = 0.50, studioChorusHpf = 0.0;

    // UniMod (EffectKind::UniMod) -- ensemble-style opto phase modulation.
    // All stored 0..1; defaults must match UniMod::Params defaults.
    double uniModSpeed = 0.5, uniModIntensity = 0.65, uniModSwirl = 0.25;
    double uniModDrive = 0.5, uniModMatch = 0.5, uniModTone = 0.5;
    double uniModFeedback = 0.0, uniModSpread = 0.5, uniModWidth = 0.5;
    int uniModMode = 0, uniModSpeedDiv2 = 0, uniModBig = 0;

    // JuneChorus (EffectKind::JuneChorus) -- dual-voice studio chorus. All
    // stored 0..1; the rates are a straight-Hz face (value = LFO Hz).
    double juneChorusC1Enable = 1.0, juneChorusC2Enable = 0.0;
    double juneChorusC1Rate = 0.5, juneChorusC2Rate = 0.83;
    double juneChorusDepth = 0.5, juneChorusC1Time = 0.35;
    double juneChorusC2Time = 0.35, juneChorusC1Tone = 0.87;
    double juneChorusC2Tone = 0.87, juneChorusFeedback = 0.0;
    double juneChorusWidth = 0.5;
    double juneChorusC1Level = 0.5, juneChorusC2Level = 0.5;
    int juneChorusMode = 0;  // the mode axis (0..JuneChorus::kNumModes-1)
// Vibrato (EffectKind::Vibrato) -- the dedicated pitch-vibrato block. All
// params normalised 0..1; see ChainBlock.h's vibrato fields for the laws.
double vibratoRate = 0.5;
double vibratoDepth = 0.5;
double vibratoTime = 0.4;
double vibratoSpread = 0.0;
double vibratoTone = 0.5;
double vibratoFeedback = 0.0;
int vibratoMode = 0;  // the mode axis (0..Vibrato::kNumModes-1)
// Phaser (EffectKind::Phaser) -- the dedicated phaser block. All params
// normalised 0..1; see ChainBlock.h's phaser fields for the laws.
// Defaults MUST stay equal to the ChainBlock.h + Phaser.h defaults.
double phaserRate = 0.5;
double phaserDepth = 0.55;
double phaserFeedback = 0.5;
double phaserTone = 0.6;
int phaserMode = 0;  // the mode axis (0..Phaser::kNumModes-1)
// AutoWah (EffectKind::AutoWah) -- the dedicated envelope filter (auto-wah).
// All params normalised 0..1; see ChainBlock.h's autowah fields for the laws.
// Defaults MUST stay equal to the ChainBlock.h + AutoWah.h defaults.
double autoWahSensitivity = 0.60;             // 0..1 -> env->cutoff drive
double autoWahAttack = 0.5;                   // 0..1 -> 1..100 ms (log)
double autoWahRelease = 0.4621316888892222;   // 0..1 -> 20..800 ms (log)
double autoWahMinFreq = 0.4259687322722811;   // 0..1 -> 120..1200 Hz (log)
double autoWahMaxFreq = 0.6431664947275296;    // 0..1 -> 800..5000 Hz (log)
double autoWahResonance = 0.7560699358096267; // 0..1 -> Q 0.7..12 (log)
int autoWahMode = 2;        // the mode axis (0..AutoWah::kNumModes-1); DEFAULT Quack -- the 2026-12-15 audition ruling
int autoWahDirection = 0;   // the direction axis (0..AutoWah::kNumDirections-1)

    // BbdChorus (EffectKind::BbdChorus) -- BBD bucket-brigade chorus (jpcima
    // ensemble-chorus port). All stored 0..1; the engine maps to real units.
    // Defaults MUST stay equal to the ChainBlock.h + BbdChorus.h defaults
    // (the drift reconciliation, 2026-12: delay 0.12 / AA 0.4 / LPF 0.3 --
    // these rows carried the pre-wave 0.25 / 0.55 / 0.4 literals).
    double bbdChorusMix = 0.5, bbdChorusDelay = 0.12;
    double bbdChorusRegen = 0.08, bbdChorusStages = 0.25;
    double bbdChorusWave = 0.0, bbdChorusSlowRate = 0.35;
    double bbdChorusFastRate = 0.3, bbdChorusDepth = 0.5;
    double bbdChorusDetune = 0.0, bbdChorusAA = 0.4;
    double bbdChorusLpfFreq = 0.4, bbdChorusLpfQ = 0.65, bbdChorusWidth = 0.5, bbdChorusClarity = 0.0, bbdChorusClean = 1.0;
    int bbdChorusMode = 0;  // the mode axis (0..BbdChorus::kNumModes-1)

    // C-1 Chorus (EffectKind::C1Chorus) -- classic 512-stage bucket-brigade
    // chorus ensemble. All stored 0..1; the engine maps to real units.
    // Defaults MUST stay equal to the ChainBlock.h + C1Chorus.h defaults.
    double c1ChorusLevel = 0.5, c1ChorusIntensity = 0.5;
    double c1ChorusVibDepth = 0.5, c1ChorusVibRate = 0.5;
    double c1ChorusStereoSpread = 1.0;
    int c1ChorusMode = 0;  // the mode axis (0..C1Chorus::kNumModes-1)

    // Stress-8 (EffectKind::Stress8) -- stereo compressor. All stored 0..1;
    // the engine maps to real units. Defaults MUST stay equal to the
    // ChainBlock.h + Stress8DSP.h defaults (2026-12 input redesign: trim
    // centred at 0 dB, drive inserts at +14 dB).
    double stress8InputGain = stress8::kS8GainDefaultFace, stress8Threshold = 0.55;
    double stress8Attack = 0.5, stress8Release = 0.5;
    double stress8Hpf = 0.0, stress8OutputGain = 0.5, stress8StereoLink = 1.0;
    double stress8EqLowGain = 0.5, stress8EqLowFreq = 0.465;
    double stress8EqMidGain = 0.5, stress8EqMidFreq = 0.5, stress8EqMidQ = 0.143;
    double stress8EqHighGain = 0.5, stress8EqHighFreq = 0.667;
    double stress8InputTrim = stress8::kS8InputTrimDefaultFace;
    int stress8Ratio = 0, stress8DetectorMode = 0, stress8AudioMode = 0;
int stress8DynamicsMode = 0;

    // AmpSpring (EffectKind::AmpSpring) -- stereo spring reverb. Defaults
    // MUST match ChainBlock.h + AmpSpringDSP.h (house rule): the quiet/unity
    // operating point (In centred at 0 dB, filters off, no pre-delay, mid
    // tension/decay, widest width, no ducking/presence, volume centred).
    double ampSpringDrive = 0.5;
    double ampSpringHpf = 0.0;
    double ampSpringLpf = 1.0;
    int ampSpringPreampType = ampspring::kASPreampTypeDefault;
    double ampSpringPredelay = 0.0;
    double ampSpringTension = 0.5;
    double ampSpringDecay = 0.5;
    double ampSpringExcitation = 0.35;
    double ampSpringWidth = 1.0;
    double ampSpringDucking = 0.0;
    double ampSpringMid = 0.5;
    double ampSpringPresence = 0.0;
    double ampSpringVolume = 0.5;
    int ampSpringModel = ampspring::kASModelDefault;
    int ampSpringMixMode = 1;
    // The user MODULATOR (the mod wave; append-only tail): both default OFF
    // (rate 0 / depth 0) -- the fresh-insert sound is untouched.
    double ampSpringModRate = 0.0;
    double ampSpringModDepth = 0.0;

    // EpTape (EffectKind::EpTape) -- stereo tape echo. Defaults MUST match
    // ChainBlock.h + EpTapeDSP.h (house rule): the quiet/unity operating
    // point (270 ms delay, no sustain, -3 dB record, full echo volume,
    // tone shelves centred, 6.2 IPS factory speed, silent noise bed, no
    // ducking, clean tape, in/out centred, 50 % engine mix).
    double epTapeDelay = eptape::kEpDelayDefaultFace;
    double epTapeSustain = eptape::kEpSustainDefaultFace;
    double epTapeRecord = eptape::kEpRecordDefaultFace;
    double epTapeVolume = eptape::kEpVolumeDefaultFace;
    double epTapeBass = eptape::kEpBassDefaultFace;
    double epTapeTreble = eptape::kEpTrebleDefaultFace;
    double epTapeVarispeed = eptape::kEpVarispeedDefaultFace;
    double epTapeNoise = eptape::kEpNoiseDefaultFace;
    double epTapeDucking = eptape::kEpDuckingDefaultFace;
    double epTapeAge = eptape::kEpAgeDefaultFace;
    double epTapeInGain = eptape::kEpInDefaultFace;
    double epTapeOutGain = eptape::kEpOutDefaultFace;
    double epTapeMix = eptape::kEpMixDefaultFace;
    int epTapeMode = eptape::kEpModeDefault;
    int epTapePreampType = eptape::kEpPreampTypeDefault;
    double epTapeMid = eptape::kEpMidDefaultFace;
    double epTapeWow = eptape::kEpWowDefaultFace;
    double epTapeFlutter = eptape::kEpFlutterDefaultFace;
    double epTapeHead1 = eptape::kEpHead1Default;
    double epTapeHead2 = eptape::kEpHead2Default;
    double epTapeHead3 = eptape::kEpHead3Default;

    // RackDelay (EffectKind::RackDelay) -- 80s studio rack delay. Defaults
    // MUST match ChainBlock.h + RackDelay.h (house rule); the vint/rate48/
    // bits/high fields are the Vint latch's re-seed set (vint = 1 default).
    double rackDelayTime = 260.0 / 1490.0; // 0..1 -> 10..1500 ms (default = 270 ms)
    double rackDelayLevel1 = 1.0;        // 0..1 -> the FIRST tap's level (1 = 100%; 0 = silent / tap 1 off)
    double rackDelayFeedback = 0.30;     // 0..1 -> feedback gain 0..0.95 (default 0.30)
    double rackDelayDrive = 0.0;         // 0..1 -> +0..+12 dB input gain
    double rackDelayHigh = 1.0 / 3.0;    // 0..1 -> HP cutoff 20..200 Hz (80 Hz vintage floor, Vint latch set)
    double rackDelayDark = 0.7;          // 0..1 -> LP cutoff 2000..12000 Hz
    double rackDelayBits = 1.0;          // 0..3 detent -> 8/12/16/24-bit (1 = 12-bit, Vint latch set)
    double rackDelayWidth = 0.5;         // 0..1 stereo WIDTH of the wet (M/S fold; 0 = mono, 0.5 = native, 1 = extended)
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
    int rackDelayMode = 0;            // 0..8 (RackDelay::kNumModes); 0 = Standard (mode wave)
    double rackDelayPingPong = 0.0;   // 0/1: the PP toggle (mode wave)

    // SpringReverb (EffectKind::SpringReverb) -- all stored 0..1.
    double springSize = 0.5, springResonance = 0.65, springDamping = 0.4;
    double springCoupling = 0.2, springSpread = 0.2, springPitch = 0.5;
    double springCoils = 0.167, springStages = 0.12;
    double springModRate = 0.0, springModDepth = 0.4;
    double springWidth = 0.5;
    int springReverbMode = 0;

    // OceanReverb (EffectKind::OceanReverb) -- all stored 0..1. Defaults match
    // the ChainBlock NSDMI / OceanReverb::Params (audit wave A: spread 0.5 =
    // M/S unity, bloom 0.5 = live decorrelation).
    double oceanSize = 0.5, oceanFeedback = 0.58, oceanDamping = 0.3;
    double oceanLoCut = 0.1, oceanPreDiffuse = 0.65, oceanTankDiffuse = 0.53;
    double oceanModRate = 0.48, oceanModDepth = 0.08;
    double oceanSpread = 0.5, oceanBloom = 0.5;
    int oceanReverbMode = 0;

    // FetCompressor (EffectKind::FetCompressor) -- all stored 0..1.
    // Defaults mirror the engine's canonical 4:1 pair (the ChainBlock.h
    // NSDMI / FetCompressor::Params): ratio detent 0.2, threshold = the 4:1
    // baseline 4/9 (-24 dB). The old 0.25 / 5/9 pair was the stale 8:1-era
    // default -- and 0.25 is not a legal ratio detent (detents are k/5).
    double fetRatio = 0.2, fetThreshold = 4.0 / 9.0;
    double fetAttack = 4.0 / 6.0, fetRelease = 3.0 / 6.0;
    double fetSag = 0.0;
    double fetScHp = 0.393, fetScLp = 1.0;
    double fetBody = 0.5;
    double fetMid = 0.5;
    double fetPresence = 0.5;
    double fetSat = 0.5;
    double fetDetect = 0.0;
    // The three-axis contract: fetMode = circuit axis (FetCompressor::
    // circuitModeName order, pushed via setCircuitMode), fetDetect the
    // DETECT knob (rides fetCompressorParams()), fetPreset the factory-preset
    // label (the UI pushes the Preset11 values separately).
    int fetMode = 0, fetPreset = 0;

    double chorusRateHz = 0.8, chorusDepthMs = 1.5, chorusSpread = 1.0;
    double chorusTone = 0.5;
    int chorusWave = 0;
    double tremoloRateHz = 5.0, tremoloDepth = 0.5;
    // REAL dB face for tremolo tone: -18 (dark) .. 0 (flat) .. +18 (bright)
    double tremoloTone = 0.0, tremoloSpread = 0.0;
    int tremoloWave = 0;
    // Amp Tremolo (EffectKind::AmpTremolo): real units, mirror AmpTremolo.h.
    int ampTremoloStyle = 0;
    double ampTremoloRateHz = 4.0, ampTremoloDepth = 0.5, ampTremoloGainDb = 0.0;
    double waveLevel = 0.25, waveShape = 0.0;
    int waveMode = 1;
    double waveBurstRate = 2.0, waveBurstMs = 200.0;
    double volume = 0.5;
    double compRatio = 4.0, compAttackMs = 10.0, compReleaseMs = 150.0;
    double compToneDb = 0.0, compScHpHz = 100.0;
    double compThresholdDb = -18.0;
    int compMode = 0;
    int compType = 0;
    bool compMbc = false;
    double compClip = 1.0, compKnee = 6.0;
    double reverbDecayMs = 1200.0, reverbPreMs = 0.0;
    double reverbDry = 0.5;
    double reverbTone = 0.4, reverbSize = 0.6, reverbWidth = 1.0;
    int reverbMode = 0;
    double reverbDensity = 0.0, reverbMod = 0.0;
    double reverbSharedMod = 0.0; // R2: the shared Mod knob depth (0 = off)
    int reverbWave = 0;           // R2: the Mod LFO shape (0 = Sine anchor)
    double reverbSprings = 0.0, reverbSag = 0.0;
    double reverbBright = 0.0, reverbBloom = 0.0;
    double reverbEarly = 0.0, reverbAir = 0.0;
    double reverbVolley = 0.0, reverbBass = 0.0;
    double reverbBuild = 0.0, reverbSpace = 0.0, reverbLoCut = 0.0;
    int reverbType0 = 0, reverbType1 = 0, reverbType2 = 0;
    int reverbType3 = 0, reverbType4 = 0, reverbType5 = 0;
    double convGain = 0.5, convWidth = 0.5;
    double convDry = 0.5;
    double convWidthMono = 0.0, convWidthStereo = 0.5;
    int convIrChannels = 0;  // 0 = none, 1 = mono, 2 = stereo (the IR type)
    double convStartS = 0.0, convEndS = 0.0;
    double convPitch = 0.5;
    double convPreMs = 0.0, convFadeIn = 0.0, convFadeOut = 0.0;
    double convInCurve = 0.5, convOutCurve = 0.5, convMod = 0.0;
    juce::String convIrName;  // the IR this block is running (session data; display only)
    juce::String convIrPath;  // its source file (Load-IR recovery on a fresh engine)
    bool convIrLoaded = false;  // the engine actually holds the IR (else: file missing)
    double convSeconds = 0.0;   // the edited kernel's length (time readout)
    double convRawSeconds = 0.0;  // the raw IR length (Start/End face cap)
    // Cabinet (Cabinet kind): two file-loaded IRs + blend.
    double cabBlend = 0.5;    // 0 = A, 1 = B — 50/50 fresh-block default (ChainBlock cabBlend)
    bool cabAutoAlign = true;  // auto phase-align both slots on IR load
    double cabLevelA = 0.5, cabLevelB = 0.5;  // 0.5 = 0 dB per slot
    double cabPanA = 0.5, cabPanB = 0.5;
    double cabSmoothA = 1.0, cabSmoothB = 1.0;
    double cabLpA = 1.0, cabLpB = 1.0;
    double cabHpA = 0.0, cabHpB = 0.0;
    double cabLowA = 0.5, cabLowB = 0.5;
    double cabMidA = 0.5, cabMidB = 0.5;
    double cabHighA = 0.5, cabHighB = 0.5;
    double cabPunchA = 0.0, cabPunchB = 0.0;
    double cabPhaseTimeA = 0.0, cabPhaseTimeB = 0.0;
    juce::String cabIrNameA, cabIrNameB;  // display only (session data)
    juce::String cabIrPathA, cabIrPathB;  // source files (restore identity)
    bool cabIrLoadedA = false, cabIrLoadedB = false;
    double cabSecondsA = 0.0, cabSecondsB = 0.0;
    // NAM Amp block (NAM_AMP): the amp control chain around the model.
    bool isNamAmp = false;
    int ampFilterMode = 0;
    int ampToneStackStyle = 0;
    bool ampToneStackPre = false, ampToneStackEnabled = true;
    bool ampToneStackStatic = false;  // Fitted/Static voicing mode
    double ampToneStackBass = 5.0, ampToneStackMid = 5.0, ampToneStackTreb = 5.0;
    double ampGraphicEqB0 = 0.0, ampGraphicEqB1 = 0.0, ampGraphicEqB2 = 0.0,
           ampGraphicEqB3 = 0.0, ampGraphicEqB4 = 0.0;
    bool ampGraphicEqOn = true;
    double ampGraphicEqLoCut = 0.0, ampGraphicEqHiCut = 1.0;
    double ampPresence = 5.0, ampDensity = 5.0;  // 0..10 (5 = noon)
    double ampEnhancerDryWet = 0.0, ampEnhancerThickness = 0.5,
           ampEnhancerBody = 0.5, ampEnhancerBrilliance = 0.5;
    juce::String irImage;  // loaded IR blocks only
  };

  juce::uint32 revision = 0;
  std::vector<BlockRow> left, right, head, tail;
  bool stereo = false, canUndo = false, canRedo = false, branched = false, merged = false,
       mergeMono = false;
  bool canPaste = false, atDefault = false, stereoIr = false;
  std::string auditionBlockId;
  juce::String presetId, presetName, activeSide;

  {
    juce::ScopedLock lock(chainMutex);

    // Read under the lock so the revision always matches the snapshot:
    // mutators bump the revision while holding chainMutex too. (Also promotes
    // any settled gesture edit into a bump.)
    revision = getCurrentChainRevision();

    // Cheap early-out for the UI poll loop when nothing changed.
    if (knownRevision >= 0 && static_cast<juce::uint32>(knownRevision) == revision) {
      juce::DynamicObject::Ptr unchanged = new juce::DynamicObject();
      unchanged->setProperty("revision", static_cast<int>(revision));
      unchanged->setProperty("unchanged", true);
      return unchanged.get();
    }

    stereo = stereoEnabled.load();

    // What a loaded IR block does with its file, by the audio loop's rule
    // (useStereoIr in processLane). The first mono reason wins.
    const bool stereoOut = stereoOutputDetected.load();
    const bool dualMono = dualMonoEngaged();
    // `onChain`: the block runs on one channel of a stereo rig (a chain or
    // the head), not on the whole buffer (a mono rig, or the tail's bus).
    auto irImageOf = [&](const ChainBlock& block, bool namAfter, bool onChain) {
      if (block.irNumChannels < 2 || block.convolverStereo == nullptr)
        return "mono-file";
      if (!stereoOut)
        return "mono-output";
      if (onChain)
        return "mono-stereo-chains";
      if (dualMono)
        return "mono-dual-mono";
      if (namAfter)
        return "mono-nam-after";
      return block.irStereoEnabled ? "stereo" : "mono-user";
    };

    auto copyLane = [&](ChainSide side, std::vector<BlockRow>& out) {
      const Lane& l = lane(side);
      const bool onChain = stereo && side != ChainSide::Tail;
      // The same NAM level context the audio loop uses (processLane).
      const int lastNamIndex = midChainLimit(side);

      out.reserve(l.size());
      for (int i = 0; i < static_cast<int>(l.size()); ++i) {
        const auto& block = l[i];
        BlockRow row;
        row.id = juce::String(block->id);
        // Drain the audio thread's failure flag; the RT path can't build
        // strings or write logs, so it gets reported below, outside the lock.
        row.rtFailed = block->rtProcessingFailed.exchange(false);
        if (row.rtFailed) {
          // The RT path already dropped the block from processing
          // (loaded=false); mark it failed here so the UI swaps its busy
          // state (modelLoading || !loaded && !loadFailed — a permanent
          // spinner otherwise) for the retry affordance, and so
          // retryModelLoad, which requires loadFailed, unlocks.
          block->loadFailed = true;
        }
        if (block->type == ChainBlockType::INSERT) {
          row.isInsert = true;
          out.push_back(std::move(row));
          continue;
        }
        if (block->type == ChainBlockType::EFFECT) {
          row.isEffect = true;
          row.effectKind = block->effectKind;
          row.delayTimeMs = block->delayTimeMs;
          row.delayBpm = block->delayBpm;
          row.delaySubdivision = block->delaySubdivision;
          row.delaySynced = block->delaySynced;
          row.delayMode = block->delayMode;
          row.delayPing = block->delayPing;
          row.delayHeads = block->delayHeads;
          row.delayChip = block->delayChip;
          row.delayMod = block->delayMod;
          row.delayMmRateHz = block->delayMmRateHz;
          row.delayMagRateHz = block->delayMagRateHz;
          row.delayRateHz = block->delayRateHz;

          row.delayFeedback = block->delayFeedback;
          row.delayDamping = block->delayDamping;
          row.delaySpread = block->delaySpread;
          row.studioDelayMode = block->studioDelayMode;
          row.studioDelayTimeMs = block->studioDelayTimeMs;
          row.studioDelayFeedback = block->studioDelayFeedback;
          row.studioDelayTone = block->studioDelayTone;
          row.studioDelaySpread = block->studioDelaySpread;
          row.studioDelayMod = block->studioDelayMod;
          row.studioDelayDensity = block->studioDelayDensity;
          row.studioDelayDucking = block->studioDelayDucking;
          row.studioDelayEqLow = block->studioDelayEqLow;
          row.studioDelayDiffSize = block->studioDelayDiffSize;
          row.studioDelayColorDrive = block->studioDelayColorDrive;
          row.studioDelayColorAge = block->studioDelayColorAge;
          row.studioDelayStyle = block->studioDelayStyle;
          row.studioDelayTapA = block->studioDelayTapA;
          row.studioDelayTapB = block->studioDelayTapB;
          row.studioDelayTapC = block->studioDelayTapC;
          row.studioDelayTapD = block->studioDelayTapD;
          row.studioDelayModRate = block->studioDelayModRate;
          row.studioDelayDcBlock = block->studioDelayDcBlock;
          row.studioDelayWidth = block->studioDelayWidth;
          row.studioDelayAir = block->studioDelayAir;
          row.overdriveMode = block->overdriveMode;
          row.overdriveDrive = block->overdriveDrive;
          row.overdriveTone = block->overdriveTone;
          row.overdriveLevel = block->overdriveLevel;
          row.retroReverbMode = block->retroReverbMode;
          row.retroReverbDecay = block->retroReverbDecay;
          row.retroReverbPre = block->retroReverbPre;
          row.retroReverbDiffusion = block->retroReverbDiffusion;
          row.retroReverbCrossover = block->retroReverbCrossover;
          row.retroReverbTreble = block->retroReverbTreble;
          row.retroReverbMid = block->retroReverbMid;
          row.retroReverbBass = block->retroReverbBass;
          row.retroReverbModRate = block->retroReverbModRate;
          row.retroReverbModDepth = block->retroReverbModDepth;
          row.retroReverbDirt = block->retroReverbDirt;
          row.retroReverbWidth = block->retroReverbWidth;
          row.retroReverbAlt = block->retroReverbAlt;
          row.studioCompressorMode = block->studioCompressorMode;
          row.studioCompressorThreshold = block->studioCompressorThreshold;
          row.studioCompressorRatio = block->studioCompressorRatio;
          row.studioCompressorAttack = block->studioCompressorAttack;
          row.studioCompressorRelease = block->studioCompressorRelease;
          row.studioCompressorMakeup = block->studioCompressorMakeup;
          row.studioCompressorMix = block->studioCompressorMix;
          row.studioCompressorKnee = block->studioCompressorKnee;
          row.studioCompressorDrive = block->studioCompressorDrive;
          row.studioCompressorSag = block->studioCompressorSag;
          row.studioCompressorZeroLatency = block->studioCompressorZeroLatency;
          row.studioCompressorScHp = block->studioCompressorScHp;
          row.studioCompressorEqLowFreq = block->studioCompressorEqLowFreq;
          row.studioCompressorEqLowGain = block->studioCompressorEqLowGain;
          row.studioCompressorEqMidFreq = block->studioCompressorEqMidFreq;
          row.studioCompressorEqMidGain = block->studioCompressorEqMidGain;
          row.studioCompressorEqMidQ = block->studioCompressorEqMidQ;
          row.studioCompressorEqHighFreq = block->studioCompressorEqHighFreq;
          row.studioCompressorEqHighGain = block->studioCompressorEqHighGain;
          row.studioCompressorHighQuality = block->studioCompressorHighQuality;
          row.studioCompressorLatencyMode = block->studioCompressorLatencyMode;
          row.studioReverbMode = block->studioReverbMode;
          row.studioReverbDecay = block->studioReverbDecay;
          row.studioReverbPre = block->studioReverbPre;
          row.studioReverbSize = block->studioReverbSize;
          row.studioReverbDiffusion = block->studioReverbDiffusion;
          row.studioReverbLoCut = block->studioReverbLoCut;
          row.studioReverbHiCut = block->studioReverbHiCut;
          row.studioReverbTone = block->studioReverbTone;
          row.studioReverbWidth = block->studioReverbWidth;
          row.studioReverbModRate = block->studioReverbModRate;
          row.studioReverbModDepth = block->studioReverbModDepth;
          row.studioReverbDuck = block->studioReverbDuck;
    row.studioReverbSpace = block->studioReverbSpace;
          row.bbdDelayMode = block->bbdDelayMode;
          row.bbdDelayTime = block->bbdDelayTime;
          row.bbdDelayFeedback = block->bbdDelayFeedback;
          row.bbdDelayTone = block->bbdDelayTone;
          row.bbdDelayModRate = block->bbdDelayModRate;
          row.bbdDelayModDepth = block->bbdDelayModDepth;
          row.bbdDelayWidth = block->bbdDelayWidth;
          row.bbdDelayGrain = block->bbdDelayGrain;
          row.bbdDelayDirt = block->bbdDelayDirt;
          row.bbdDelayTime2 = block->bbdDelayTime2;
          row.bbdDelayTime3 = block->bbdDelayTime3;
          row.bbdDelayLevel2 = block->bbdDelayLevel2;
          row.bbdDelayLevel3 = block->bbdDelayLevel3;
          row.bbdDelayTap2 = block->bbdDelayTap2;
          row.bbdDelayTap3 = block->bbdDelayTap3;
          row.bbdDelayTap1 = block->bbdDelayTap1;
          row.tapeEchoHead1 = block->tapeEchoHead1;
          row.tapeEchoHead2 = block->tapeEchoHead2;
          row.tapeEchoHead3 = block->tapeEchoHead3;
          row.tapeEchoRev = block->tapeEchoRev;
          row.tapeEchoRate = block->tapeEchoRate;
          row.tapeEchoIntensity = block->tapeEchoIntensity;
          row.tapeEchoInput = block->tapeEchoInput;
          row.tapeEchoRecord = block->tapeEchoRecord;
          row.tapeEchoAge = block->tapeEchoAge;
          row.tapeEchoNoise = block->tapeEchoNoise;
          row.tapeEchoHum = block->tapeEchoHum;
          row.tapeEchoWow = block->tapeEchoWow;
          row.tapeEchoBass = block->tapeEchoBass;
          row.tapeEchoTreble = block->tapeEchoTreble;
          row.tapeEchoEchoLevel = block->tapeEchoEchoLevel;
          row.tapeEchoReverbLevel = block->tapeEchoReverbLevel;
          row.tapeEchoSpring = block->tapeEchoSpring;
          row.tapeEchoSync = block->tapeEchoSync;
          row.tapeEchoEchoPan = block->tapeEchoEchoPan;
          row.tapeEchoReverbPan = block->tapeEchoReverbPan;
          row.tapeEchoDwell = block->tapeEchoDwell;
          row.tapeEchoSpringSize = block->tapeEchoSpringSize;
          row.tapeEchoSpringDecay = block->tapeEchoSpringDecay;
          row.tapeEchoSpringDark = block->tapeEchoSpringDark;
          row.tapeEchoSpringDiffuse = block->tapeEchoSpringDiffuse;
          row.tapeEchoWidth = block->tapeEchoWidth;
          row.tapeEchoDetune = block->tapeEchoDetune;
          row.tapeEchoMode = block->tapeEchoMode;
          row.tapeEchoPingPong = block->tapeEchoPingPong;
          row.imperatorDrive = block->imperatorDrive;
          row.imperatorTone = block->imperatorTone;
          row.imperatorPresence = block->imperatorPresence;
          row.imperatorVolume = block->imperatorVolume;
          row.imperatorClipMode = block->imperatorClipMode;
          row.imperatorSupply = block->imperatorSupply;
          row.timotheosDrive = block->timotheosDrive;
          row.timotheosBass = block->timotheosBass;
          row.timotheosTone = block->timotheosTone;
          row.timotheosLevel = block->timotheosLevel;
          row.timotheosClip = block->timotheosClip;
          row.timotheosSupply = block->timotheosSupply;
          row.echoBoostVolume = block->echoBoostVolume;
          row.echoBoostMode = block->echoBoostMode;
          row.echoBoostInputTrim = block->echoBoostInputTrim;
          row.echoBoostOutputTrim = block->echoBoostOutputTrim;
          row.echoBoostTrimLink = block->echoBoostTrimLink;
          row.echoBoostOutputLoad = block->echoBoostOutputLoad;
          row.studioChorusMode = block->studioChorusMode;
          row.studioChorusRate = block->studioChorusRate;
          row.studioChorusDepth = block->studioChorusDepth;
          row.studioChorusOffset = block->studioChorusOffset;
          row.studioChorusWidth = block->studioChorusWidth;
          row.studioChorusColor = block->studioChorusColor;
          row.studioChorusTone = block->studioChorusTone;
          row.studioChorusInput = block->studioChorusInput;
          row.studioChorusOutput = block->studioChorusOutput;
          row.studioChorusPan = block->studioChorusPan;
          row.studioChorusDelay = block->studioChorusDelay;
          row.studioChorusHpf = block->studioChorusHpf;
          row.uniModSpeed = block->uniModSpeed;
          row.uniModIntensity = block->uniModIntensity;
          row.uniModSwirl = block->uniModSwirl;
          row.uniModDrive = block->uniModDrive;
          row.uniModMatch = block->uniModMatch;
          row.uniModTone = block->uniModTone;
          row.uniModFeedback = block->uniModFeedback;
          row.uniModSpread = block->uniModSpread;
          row.uniModWidth = block->uniModWidth;
          row.uniModMode = block->uniModMode;
          row.uniModSpeedDiv2 = block->uniModSpeedDiv2;
          row.uniModBig = block->uniModBig;
          row.juneChorusC1Enable = block->juneChorusC1Enable;
          row.juneChorusC2Enable = block->juneChorusC2Enable;
          row.juneChorusC1Rate = block->juneChorusC1Rate;
          row.juneChorusC2Rate = block->juneChorusC2Rate;
          row.juneChorusDepth = block->juneChorusDepth;
          row.juneChorusC1Time = block->juneChorusC1Time;
          row.juneChorusC2Time = block->juneChorusC2Time;
          row.juneChorusC1Tone = block->juneChorusC1Tone;
          row.juneChorusC2Tone = block->juneChorusC2Tone;
          row.juneChorusFeedback = block->juneChorusFeedback;
          row.juneChorusWidth = block->juneChorusWidth;
          row.juneChorusC1Level = block->juneChorusC1Level;
          row.juneChorusC2Level = block->juneChorusC2Level;
          row.juneChorusMode = block->juneChorusMode;
  // Vibrato
  row.vibratoRate = block->vibratoRate;
  row.vibratoDepth = block->vibratoDepth;
  row.vibratoTime = block->vibratoTime;
  row.vibratoSpread = block->vibratoSpread;
  row.vibratoTone = block->vibratoTone;
  row.vibratoFeedback = block->vibratoFeedback;
  row.vibratoMode = block->vibratoMode;
  // Phaser
  row.phaserRate = block->phaserRate;
  row.phaserDepth = block->phaserDepth;
  row.phaserFeedback = block->phaserFeedback;
  row.phaserTone = block->phaserTone;
  row.phaserMode = block->phaserMode;
  // AutoWah
  row.autoWahSensitivity = block->autoWahSensitivity;
  row.autoWahAttack = block->autoWahAttack;
  row.autoWahRelease = block->autoWahRelease;
  row.autoWahMinFreq = block->autoWahMinFreq;
  row.autoWahMaxFreq = block->autoWahMaxFreq;
  row.autoWahResonance = block->autoWahResonance;
  row.autoWahMode = block->autoWahMode;
  row.autoWahDirection = block->autoWahDirection;
          row.bbdChorusMix = block->bbdChorusMix;
          row.bbdChorusDelay = block->bbdChorusDelay;
          row.bbdChorusRegen = block->bbdChorusRegen;
          row.bbdChorusStages = block->bbdChorusStages;
          row.bbdChorusWave = block->bbdChorusWave;
          row.bbdChorusSlowRate = block->bbdChorusSlowRate;
          row.bbdChorusFastRate = block->bbdChorusFastRate;
          row.bbdChorusDepth = block->bbdChorusDepth;
          row.bbdChorusDetune = block->bbdChorusDetune;
          row.bbdChorusAA = block->bbdChorusAA;
          row.bbdChorusLpfFreq = block->bbdChorusLpfFreq;
          row.bbdChorusLpfQ = block->bbdChorusLpfQ;
          row.bbdChorusWidth = block->bbdChorusWidth;
          row.bbdChorusClarity = block->bbdChorusClarity;
          row.bbdChorusClean = block->bbdChorusClean;
          row.bbdChorusMode = block->bbdChorusMode;
          row.c1ChorusLevel = block->c1ChorusLevel;
          row.c1ChorusMode = block->c1ChorusMode;
          row.c1ChorusIntensity = block->c1ChorusIntensity;
          row.c1ChorusVibDepth = block->c1ChorusVibDepth;
          row.c1ChorusVibRate = block->c1ChorusVibRate;
          row.c1ChorusStereoSpread = block->c1ChorusStereoSpread;
          row.stress8InputGain = block->stress8InputGain;
          row.stress8Threshold = block->stress8Threshold;
          row.stress8Attack = block->stress8Attack;
          row.stress8Release = block->stress8Release;
          row.stress8Ratio = block->stress8Ratio;
          row.stress8DetectorMode = block->stress8DetectorMode;
          row.stress8AudioMode = block->stress8AudioMode;
          row.stress8DynamicsMode = block->stress8DynamicsMode;
          row.stress8Hpf = block->stress8Hpf;
          row.stress8OutputGain = block->stress8OutputGain;
          row.stress8EqLowGain = block->stress8EqLowGain;
          row.stress8EqLowFreq = block->stress8EqLowFreq;
          row.stress8EqMidGain = block->stress8EqMidGain;
          row.stress8EqMidFreq = block->stress8EqMidFreq;
          row.stress8EqMidQ = block->stress8EqMidQ;
          row.stress8EqHighGain = block->stress8EqHighGain;
          row.stress8EqHighFreq = block->stress8EqHighFreq;
          row.stress8InputTrim = block->stress8InputTrim;
          row.stress8StereoLink = block->stress8StereoLink;
          row.ampSpringDrive = block->ampSpringDrive;
          row.ampSpringHpf = block->ampSpringHpf;
          row.ampSpringLpf = block->ampSpringLpf;
          row.ampSpringPreampType = block->ampSpringPreampType;
          row.ampSpringPredelay = block->ampSpringPredelay;
          row.ampSpringTension = block->ampSpringTension;
          row.ampSpringDecay = block->ampSpringDecay;
          row.ampSpringExcitation = block->ampSpringExcitation;
          row.ampSpringWidth = block->ampSpringWidth;
          row.ampSpringDucking = block->ampSpringDucking;
          row.ampSpringMid = block->ampSpringMid;
          row.ampSpringPresence = block->ampSpringPresence;
          row.ampSpringVolume = block->ampSpringVolume;
          row.ampSpringModel = block->ampSpringModel;
          row.ampSpringMixMode = block->ampSpringMixMode;
          row.ampSpringModRate = block->ampSpringModRate;
          row.ampSpringModDepth = block->ampSpringModDepth;
          row.epTapeDelay = block->epTapeDelay;
          row.epTapeSustain = block->epTapeSustain;
          row.epTapeRecord = block->epTapeRecord;
          row.epTapeVolume = block->epTapeVolume;
          row.epTapeBass = block->epTapeBass;
          row.epTapeTreble = block->epTapeTreble;
          row.epTapeVarispeed = block->epTapeVarispeed;
          row.epTapeNoise = block->epTapeNoise;
          row.epTapeDucking = block->epTapeDucking;
          row.epTapeAge = block->epTapeAge;
          row.epTapeInGain = block->epTapeInGain;
          row.epTapeOutGain = block->epTapeOutGain;
          row.epTapeMix = block->epTapeMix;
          row.epTapeMode = block->epTapeMode;
          row.epTapePreampType = block->epTapePreampType;
          row.epTapeMid = block->epTapeMid;
          row.epTapeWow = block->epTapeWow;
          row.epTapeFlutter = block->epTapeFlutter;
          row.epTapeHead1 = block->epTapeHead1;
          row.epTapeHead2 = block->epTapeHead2;
          row.epTapeHead3 = block->epTapeHead3;
          row.rackDelayTime = block->rackDelayTime;
          row.rackDelayLevel1 = block->rackDelayLevel1;
          row.rackDelayFeedback = block->rackDelayFeedback;
          row.rackDelayDrive = block->rackDelayDrive;
          row.rackDelayHigh = block->rackDelayHigh;
          row.rackDelayDark = block->rackDelayDark;
          row.rackDelayBits = block->rackDelayBits;
          row.rackDelayWidth = block->rackDelayWidth;
          row.rackDelayTime2 = block->rackDelayTime2;
          row.rackDelayLevel2 = block->rackDelayLevel2;
          row.rackDelayTap1 = block->rackDelayTap1;
          row.rackDelayTap2 = block->rackDelayTap2;
          row.rackDelayTime3 = block->rackDelayTime3;
          row.rackDelayLevel3 = block->rackDelayLevel3;
          row.rackDelayTap3 = block->rackDelayTap3;
          row.rackDelayTime2x = block->rackDelayTime2x;
          row.rackDelayRate48 = block->rackDelayRate48;
          row.rackDelayModRate = block->rackDelayModRate;
          row.rackDelayModDepth = block->rackDelayModDepth;
          row.rackDelayNoise = block->rackDelayNoise;
          row.rackDelayVint = block->rackDelayVint;
          row.rackDelayMode = block->rackDelayMode;
          row.rackDelayPingPong = block->rackDelayPingPong;
          row.rackReverbMode = block->rackReverbMode;
          row.rackReverbDecay = block->rackReverbDecay;
          row.rackReverbDamp = block->rackReverbDamp;
          row.rackReverbPre = block->rackReverbPre;
          row.rackReverbDiffuse = block->rackReverbDiffuse;
          row.rackReverbEarly = block->rackReverbEarly;
          row.rackReverbLate = block->rackReverbLate;
          row.rackReverbSize = block->rackReverbSize;
          row.rackReverbBits = block->rackReverbBits;
          row.rackReverbNoise = block->rackReverbNoise;
          row.rackReverbDark = block->rackReverbDark;
          row.rackReverbHp = block->rackReverbHp;
          row.rackReverbDrive = block->rackReverbDrive;
          row.rackReverbWidth = block->rackReverbWidth;
          row.rackReverbRate48 = block->rackReverbRate48;
          row.rackReverbModRate = block->rackReverbModRate;
          row.rackReverbModDepth = block->rackReverbModDepth;
          row.rackReverbVint = block->rackReverbVint;
          row.springSize = block->springSize;
          row.springResonance = block->springResonance;
          row.springDamping = block->springDamping;
          row.springCoupling = block->springCoupling;
          row.springSpread = block->springSpread;
          row.springPitch = block->springPitch;
          row.springCoils = block->springCoils;
          row.springStages = block->springStages;
          row.springModRate = block->springModRate;
          row.springModDepth = block->springModDepth;
          row.springWidth = block->springWidth;
          row.springReverbMode = block->springReverbMode;
          row.oceanSize = block->oceanSize;
          row.oceanFeedback = block->oceanFeedback;
          row.oceanDamping = block->oceanDamping;
          row.oceanLoCut = block->oceanLoCut;
          row.oceanPreDiffuse = block->oceanPreDiffuse;
          row.oceanTankDiffuse = block->oceanTankDiffuse;
          row.oceanModRate = block->oceanModRate;
          row.oceanModDepth = block->oceanModDepth;
          row.oceanSpread = block->oceanSpread;
          row.oceanBloom = block->oceanBloom;
          row.oceanReverbMode = block->oceanReverbMode;
          row.fetRatio = block->fetRatio;
          row.fetThreshold = block->fetThreshold;
          row.fetAttack = block->fetAttack;
          row.fetRelease = block->fetRelease;
          row.fetSag = block->fetSag;
          row.fetScHp = block->fetScHp;
          row.fetScLp = block->fetScLp;
          row.fetBody = block->fetBody;
          row.fetMid = block->fetMid;
          row.fetPresence = block->fetPresence;
          row.fetSat = block->fetSat;
          row.fetDetect = block->fetDetect;
          row.fetMode = block->fetMode;
          row.fetPreset = block->fetPreset;
          row.chorusRateHz = block->chorusRateHz;
          row.chorusDepthMs = block->chorusDepthMs;
          row.chorusSpread = block->chorusSpread;
          row.chorusTone = block->chorusTone;
          row.chorusWave = block->chorusWave;
          row.tremoloRateHz = block->tremoloRateHz;
          row.tremoloDepth = block->tremoloDepth;
          row.tremoloTone = block->tremoloTone; row.tremoloSpread = block->tremoloSpread;
          row.ampTremoloStyle = block->ampTremoloStyle;
          row.ampTremoloRateHz = block->ampTremoloRateHz;
          row.ampTremoloDepth = block->ampTremoloDepth;
          row.ampTremoloGainDb = block->ampTremoloGainDb;
          row.waveLevel = block->waveLevel; row.waveShape = block->waveShape;
          row.waveMode = block->waveMode; row.waveBurstRate = block->waveBurstRate; row.waveBurstMs = block->waveBurstMs;
          row.volume = block->volume;
          row.tremoloWave = block->tremoloWave;
          row.compRatio = block->compRatio;
          row.compAttackMs = block->compAttackMs;
          row.compReleaseMs = block->compReleaseMs;
          row.compToneDb = block->compToneDb;
          row.compScHpHz = block->compScHpHz;
          row.compThresholdDb = block->compThresholdDb;
          row.compMode = block->compMode;
          row.compType = block->compType;
          row.compMbc = block->compMbc;
          row.compClip = block->compClip;
          row.compKnee = block->compKnee;
          row.reverbDecayMs = block->reverbDecayMs;
          row.reverbPreMs = block->reverbPreMs;
          row.reverbDry = block->reverbDry;
          row.reverbTone = block->reverbTone;
          row.reverbSize = block->reverbSize;
          row.reverbWidth = block->reverbWidth;
          row.reverbMode = block->reverbMode;
          row.reverbType0 = block->reverbType0;
          row.reverbType1 = block->reverbType1;
          row.reverbType2 = block->reverbType2;
          row.reverbType3 = block->reverbType3;
          row.reverbType4 = block->reverbType4;
          row.reverbType5 = block->reverbType5;
          row.reverbDensity = block->reverbDensity;
          row.reverbMod = block->reverbMod;
          row.reverbSharedMod = block->reverbSharedMod;
          row.reverbWave = block->reverbWave;
          row.reverbSprings = block->reverbSprings;
          row.reverbSag = block->reverbSag;
          row.reverbBright = block->reverbBright;
          row.reverbBloom = block->reverbBloom;
          row.reverbEarly = block->reverbEarly;
          row.reverbAir = block->reverbAir;
          row.reverbVolley = block->reverbVolley;
          row.reverbBass = block->reverbBass;
          row.reverbBuild = block->reverbBuild;
          row.reverbSpace = block->reverbSpace;
          row.reverbLoCut = block->reverbLoCut;
          row.convGain = block->convGain;
          row.convWidth = block->convWidth;
          row.convDry = block->convDry;
          row.convWidthMono = block->convWidthMono;
          row.convWidthStereo = block->convWidthStereo;
          row.convIrChannels = block->convIrChannels;
          row.convStartS = block->convStartS;
          row.convEndS = block->convEndS;
          row.convPitch = block->convPitch;
          row.convPreMs = block->convPreMs;
          row.convFadeIn = block->convFadeIn;
          row.convFadeOut = block->convFadeOut;
          row.convInCurve = block->convInCurve;
          row.convOutCurve = block->convOutCurve;
          row.convMod = block->convMod;
          row.convIrName = block->conv.irName();
          row.convIrPath = block->convIrPath;
          row.convIrLoaded = block->conv.hasIr();
          row.convSeconds =
              block->conv.hasIr() ? block->conv.editedSeconds() : 0.0;
          row.convRawSeconds =
              block->conv.hasIr() ? block->conv.rawSeconds() : 0.0;
          row.cabBlend = block->cabBlend;
          row.cabAutoAlign = block->cabAutoAlign;
          row.cabLevelA = block->cabLevelA; row.cabLevelB = block->cabLevelB;
          row.cabPanA = block->cabPanA; row.cabPanB = block->cabPanB;
          row.cabSmoothA = block->cabSmoothA; row.cabSmoothB = block->cabSmoothB;
          row.cabLpA = block->cabLpA; row.cabLpB = block->cabLpB;
          row.cabHpA = block->cabHpA; row.cabHpB = block->cabHpB;
          row.cabLowA = block->cabLowA; row.cabLowB = block->cabLowB;
          row.cabMidA = block->cabMidA; row.cabMidB = block->cabMidB;
          row.cabHighA = block->cabHighA; row.cabHighB = block->cabHighB;
          row.cabPunchA = block->cabPunchA; row.cabPunchB = block->cabPunchB;
          row.cabPhaseTimeA = block->cabPhaseTimeA; row.cabPhaseTimeB = block->cabPhaseTimeB;
          row.cabIrNameA = block->cab.irName(0);
          row.cabIrNameB = block->cab.irName(1);
          row.cabIrPathA = block->cabIrPathA;
          row.cabIrPathB = block->cabIrPathB;
          row.cabIrLoadedA = block->cab.hasIr(0);
          row.cabIrLoadedB = block->cab.hasIr(1);
          row.cabSecondsA = block->cab.hasIr(0) ? block->cab.irSeconds(0) : 0.0;
          row.cabSecondsB = block->cab.hasIr(1) ? block->cab.irSeconds(1) : 0.0;
          row.enabled = block->enabled;
          row.inputGain = block->inputGainNormalized;
          row.outputGain = block->outputGainNormalized;
          row.mix = block->mixNormalized;
          row.eq = block->eq.toVar();
          out.push_back(std::move(row));
          continue;
        }
        row.toneSummary = block->toneSummary;
        row.toneId = block->toneId;
        row.activeModelId = block->activeModelId;
        row.loaded = block->loaded;
        row.loadFailed = block->loadFailed;
        row.modelLoading = block->modelLoading;
        row.irLong = block->type == ChainBlockType::IR && block->irIsLong;
        if (block->type == ChainBlockType::IR && block->loaded && block->convolverMono != nullptr) {
          row.irImage = irImageOf(*block, i < lastNamIndex, onChain);
          stereoIr = stereoIr || (block->enabled && row.irImage == "stereo");
        }
        // NAM calibration metadata off the loaded engine, absent when the
        // model carries none. Non-finite values never ship: the DSP rejects
        // them and JSON (presets) can't carry them.
        if (isNamLikeBlock(block->type) && block->namEngine != nullptr) {
          if (block->namEngine->hasInputLevel() &&
              std::isfinite(block->namEngine->getInputLevel())) {
            row.hasInputDbu = true;
            row.inputDbu = block->namEngine->getInputLevel();
          }
          if (block->namEngine->hasOutputLevel() &&
              std::isfinite(block->namEngine->getOutputLevel())) {
            row.hasOutputDbu = true;
            row.outputDbu = block->namEngine->getOutputLevel();
          }
        }
        row.enabled = block->enabled;
        row.normalize = block->normalizeEnabled;
        row.slimSize = block->namSlimSize;
        row.inputGain = block->inputGainNormalized;
        row.outputGain = block->outputGainNormalized;
        row.mix = block->mixNormalized;
        row.eq = block->eq.toVar();
        if (block->type == ChainBlockType::NAM_AMP) {
          row.isNamAmp = true;
          row.ampFilterMode = static_cast<int>(block->ampFilter.getMode());
          row.ampToneStackStyle = block->ampToneStack.getStyle();
          row.ampToneStackPre = block->ampToneStack.isPre();
          row.ampToneStackEnabled = block->ampToneStack.isEnabled();
          row.ampToneStackStatic = block->ampToneStack.isStaticVoicing();
          row.ampToneStackBass = block->ampToneStack.getBandGain(0);
          row.ampToneStackMid = block->ampToneStack.getBandGain(1);
          row.ampToneStackTreb = block->ampToneStack.getBandGain(2);
          row.ampGraphicEqB0 = block->ampGraphicEq.getBandGain(0);
          row.ampGraphicEqB1 = block->ampGraphicEq.getBandGain(1);
          row.ampGraphicEqB2 = block->ampGraphicEq.getBandGain(2);
          row.ampGraphicEqB3 = block->ampGraphicEq.getBandGain(3);
          row.ampGraphicEqB4 = block->ampGraphicEq.getBandGain(4);
          row.ampGraphicEqOn = block->ampGraphicEq.isEnabled();
          // Log-invert the Hz back to the 0..1 knob position (LC off at 0 / 20 Hz,
          // HC off at 1 / 20 kHz; user m01989).
          row.ampGraphicEqLoCut = (block->ampGraphicEq.getLowCutoffHz() <= 0.0f)
                                      ? 0.0
                                      : 0.02 +
                                            std::log(block->ampGraphicEq.getLowCutoffHz() / 20.0) /
                                            std::log(15.0) * 0.98;
          row.ampGraphicEqHiCut = (block->ampGraphicEq.getHighCutoffHz() <= 0.0f)
                                      ? 1.0
                                      : std::log(block->ampGraphicEq.getHighCutoffHz() / 2000.0) /
                                            std::log(10.0) * 0.98;
          row.ampPresence = block->ampPowerTone.getPresence();
          row.ampDensity = block->ampPowerTone.getDensity();
          row.ampEnhancerDryWet = block->ampEnhancer.getDryWet();
          row.ampEnhancerThickness = block->ampEnhancer.getThickness();
          row.ampEnhancerBody = block->ampEnhancer.getBody();
          row.ampEnhancerBrilliance = block->ampEnhancer.getBrilliance();
        }
        out.push_back(std::move(row));
      }
    };

    branched = chainBranch.active;
    merged = chainMerge.active;
    if (branched)
      copyLane(ChainSide::Head, head);
    copyLane(ChainSide::Left, left);
    if (stereo)
      copyLane(ChainSide::Right, right);
    if (merged)
      copyLane(ChainSide::Tail, tail);

    canUndo = chainHistory.canUndo();
    canRedo = chainHistory.canRedo();
    if (audition)
      auditionBlockId = audition->blockId;
    canPaste = blockClipboardSettings.isValid();
    atDefault = isChainAtDefault();
    presetId = activePresetId;
    presetName = activePresetName;
    if (merged)
      mergeMono = !stereo || !stereoOut || mergeTailHasNam();
    activeSide = chainSideName(activeEditSide());
  }

  // Lock released; build the payload.
  auto serializeChain = [](const std::vector<BlockRow>& rows) {
    juce::Array<juce::var> chainArray;
    for (const auto& row : rows) {
      if (row.rtFailed)
        juce::Logger::writeToLog("[Model] Processing failed for block " + row.id +
                                 "; block disabled");

      juce::DynamicObject::Ptr item = new juce::DynamicObject();
      item->setProperty("blockId", row.id);

      if (row.isInsert) {
        item->setProperty("kind", "insert");
        chainArray.add(juce::var(item.get()));
        continue;
      }

      if (row.isEffect) {
        item->setProperty("kind", "effect");
        item->setProperty("effectKind", effectKindToString(row.effectKind));
        juce::DynamicObject::Ptr params = new juce::DynamicObject();
        params->setProperty("enabled", row.enabled);
        params->setProperty("inputGain", row.inputGain);
        params->setProperty("outputGain", row.outputGain);
        params->setProperty("mix", row.mix);
        params->setProperty("eq", row.eq);
        params->setProperty("delayTimeMs", row.delayTimeMs);
        params->setProperty("delayBpm", row.delayBpm);
        params->setProperty("delaySubdivision", row.delaySubdivision);
        params->setProperty("delaySynced", row.delaySynced);
        params->setProperty("delayMode", row.delayMode);
        params->setProperty("delayPing", row.delayPing);
        params->setProperty("delayHeads", row.delayHeads);
        params->setProperty("delayChip", row.delayChip);
        params->setProperty("delayMod", row.delayMod);
        params->setProperty("delayMmRateHz", row.delayMmRateHz);
        params->setProperty("delayMagRateHz", row.delayMagRateHz);
        params->setProperty("delayRateHz", row.delayRateHz);

        params->setProperty("delayFeedback", row.delayFeedback);
        params->setProperty("delayDamping", row.delayDamping);
        params->setProperty("delaySpread", row.delaySpread);
        params->setProperty("studioDelayMode", row.studioDelayMode);
        params->setProperty("studioDelayTimeMs", row.studioDelayTimeMs);
        params->setProperty("studioDelayFeedback", row.studioDelayFeedback);
        params->setProperty("studioDelayTone", row.studioDelayTone);
        params->setProperty("studioDelaySpread", row.studioDelaySpread);
        params->setProperty("studioDelayMod", row.studioDelayMod);
        params->setProperty("studioDelayDensity", row.studioDelayDensity);
        params->setProperty("studioDelayDucking", row.studioDelayDucking);
        params->setProperty("studioDelayEqLow", row.studioDelayEqLow);
        params->setProperty("studioDelayDiffSize", row.studioDelayDiffSize);
        params->setProperty("studioDelayColorDrive", row.studioDelayColorDrive);
        params->setProperty("studioDelayColorAge", row.studioDelayColorAge);
        params->setProperty("studioDelayStyle", row.studioDelayStyle);
        params->setProperty("studioDelayTapA", row.studioDelayTapA);
        params->setProperty("studioDelayTapB", row.studioDelayTapB);
        params->setProperty("studioDelayTapC", row.studioDelayTapC);
        params->setProperty("studioDelayTapD", row.studioDelayTapD);
        params->setProperty("studioDelayModRate", row.studioDelayModRate);
        params->setProperty("studioDelayDcBlock", row.studioDelayDcBlock);
        params->setProperty("studioDelayWidth", row.studioDelayWidth);
        params->setProperty("studioDelayAir", row.studioDelayAir);
        params->setProperty("overdriveMode", row.overdriveMode);
        params->setProperty("overdriveDrive", row.overdriveDrive);
        params->setProperty("overdriveTone", row.overdriveTone);
        params->setProperty("overdriveLevel", row.overdriveLevel);
        params->setProperty("retroReverbMode", row.retroReverbMode);
        params->setProperty("retroReverbDecay", row.retroReverbDecay);
        params->setProperty("retroReverbPre", row.retroReverbPre);
        params->setProperty("retroReverbDiffusion", row.retroReverbDiffusion);
        params->setProperty("retroReverbCrossover", row.retroReverbCrossover);
        params->setProperty("retroReverbTreble", row.retroReverbTreble);
        params->setProperty("retroReverbMid", row.retroReverbMid);
        params->setProperty("retroReverbBass", row.retroReverbBass);
        params->setProperty("retroReverbModRate", row.retroReverbModRate);
        params->setProperty("retroReverbModDepth", row.retroReverbModDepth);
        params->setProperty("retroReverbDirt", row.retroReverbDirt);
        params->setProperty("retroReverbWidth", row.retroReverbWidth);
        params->setProperty("retroReverbAlt", row.retroReverbAlt);
        params->setProperty("studioCompressorMode", row.studioCompressorMode);
        params->setProperty("studioCompressorThreshold", row.studioCompressorThreshold);
        params->setProperty("studioCompressorRatio", row.studioCompressorRatio);
        params->setProperty("studioCompressorAttack", row.studioCompressorAttack);
        params->setProperty("studioCompressorRelease", row.studioCompressorRelease);
        params->setProperty("studioCompressorMakeup", row.studioCompressorMakeup);
        params->setProperty("studioCompressorMix", row.studioCompressorMix);
        params->setProperty("studioCompressorKnee", row.studioCompressorKnee);
        params->setProperty("studioCompressorDrive", row.studioCompressorDrive);
        params->setProperty("studioCompressorSag", row.studioCompressorSag);
        params->setProperty("studioCompressorZeroLatency", row.studioCompressorZeroLatency);
        params->setProperty("studioCompressorScHp", row.studioCompressorScHp);
        params->setProperty("studioCompressorEqLowFreq", row.studioCompressorEqLowFreq);
        params->setProperty("studioCompressorEqLowGain", row.studioCompressorEqLowGain);
        params->setProperty("studioCompressorEqMidFreq", row.studioCompressorEqMidFreq);
        params->setProperty("studioCompressorEqMidGain", row.studioCompressorEqMidGain);
        params->setProperty("studioCompressorEqMidQ", row.studioCompressorEqMidQ);
        params->setProperty("studioCompressorEqHighFreq", row.studioCompressorEqHighFreq);
        params->setProperty("studioCompressorEqHighGain", row.studioCompressorEqHighGain);
        params->setProperty("studioCompressorHighQuality", row.studioCompressorHighQuality);
        params->setProperty("studioCompressorLatencyMode", row.studioCompressorLatencyMode);
        params->setProperty("studioReverbMode", row.studioReverbMode);
        params->setProperty("studioReverbDecay", row.studioReverbDecay);
        params->setProperty("studioReverbPre", row.studioReverbPre);
        params->setProperty("studioReverbSize", row.studioReverbSize);
        params->setProperty("studioReverbDiffusion", row.studioReverbDiffusion);
        params->setProperty("studioReverbLoCut", row.studioReverbLoCut);
        params->setProperty("studioReverbHiCut", row.studioReverbHiCut);
        params->setProperty("studioReverbTone", row.studioReverbTone);
        params->setProperty("studioReverbWidth", row.studioReverbWidth);
        params->setProperty("studioReverbModRate", row.studioReverbModRate);
        params->setProperty("studioReverbModDepth", row.studioReverbModDepth);
        params->setProperty("studioReverbDuck", row.studioReverbDuck);
        params->setProperty("studioReverbSpace", row.studioReverbSpace);
        params->setProperty("bbdDelayMode", row.bbdDelayMode);
        params->setProperty("bbdDelayTime", row.bbdDelayTime);
        params->setProperty("bbdDelayFeedback", row.bbdDelayFeedback);
        params->setProperty("bbdDelayTone", row.bbdDelayTone);
        params->setProperty("bbdDelayModRate", row.bbdDelayModRate);
        params->setProperty("bbdDelayModDepth", row.bbdDelayModDepth);
        params->setProperty("bbdDelayWidth", row.bbdDelayWidth);
        params->setProperty("bbdDelayGrain", row.bbdDelayGrain);
        params->setProperty("bbdDelayDirt", row.bbdDelayDirt);
        params->setProperty("bbdDelayTime2", row.bbdDelayTime2);
        params->setProperty("bbdDelayTime3", row.bbdDelayTime3);
        params->setProperty("bbdDelayLevel2", row.bbdDelayLevel2);
        params->setProperty("bbdDelayLevel3", row.bbdDelayLevel3);
        params->setProperty("bbdDelayTap2", row.bbdDelayTap2);
        params->setProperty("bbdDelayTap3", row.bbdDelayTap3);
        params->setProperty("bbdDelayTap1", row.bbdDelayTap1);
        params->setProperty("tapeEchoHead1", row.tapeEchoHead1);
        params->setProperty("tapeEchoHead2", row.tapeEchoHead2);
        params->setProperty("tapeEchoHead3", row.tapeEchoHead3);
        params->setProperty("tapeEchoRev", row.tapeEchoRev);
        params->setProperty("tapeEchoRate", row.tapeEchoRate);
        params->setProperty("tapeEchoIntensity", row.tapeEchoIntensity);
        params->setProperty("tapeEchoInput", row.tapeEchoInput);
        params->setProperty("tapeEchoRecord", row.tapeEchoRecord);
        params->setProperty("tapeEchoAge", row.tapeEchoAge);
        params->setProperty("tapeEchoNoise", row.tapeEchoNoise);
        params->setProperty("tapeEchoHum", row.tapeEchoHum);
        params->setProperty("tapeEchoWow", row.tapeEchoWow);
        params->setProperty("tapeEchoBass", row.tapeEchoBass);
        params->setProperty("tapeEchoTreble", row.tapeEchoTreble);
        params->setProperty("tapeEchoEchoLevel", row.tapeEchoEchoLevel);
        params->setProperty("tapeEchoReverbLevel", row.tapeEchoReverbLevel);
        params->setProperty("tapeEchoSpring", row.tapeEchoSpring);
        params->setProperty("tapeEchoSync", row.tapeEchoSync);
        params->setProperty("tapeEchoEchoPan", row.tapeEchoEchoPan);
        params->setProperty("tapeEchoReverbPan", row.tapeEchoReverbPan);
        params->setProperty("tapeEchoDwell", row.tapeEchoDwell);
        params->setProperty("tapeEchoSpringSize", row.tapeEchoSpringSize);
        params->setProperty("tapeEchoSpringDecay", row.tapeEchoSpringDecay);
        params->setProperty("tapeEchoSpringDark", row.tapeEchoSpringDark);
        params->setProperty("tapeEchoSpringDiffuse", row.tapeEchoSpringDiffuse);
        params->setProperty("tapeEchoWidth", row.tapeEchoWidth);
        params->setProperty("tapeEchoDetune", row.tapeEchoDetune);
        params->setProperty("tapeEchoMode", row.tapeEchoMode);
        params->setProperty("tapeEchoPingPong", row.tapeEchoPingPong);
        params->setProperty("imperatorDrive", row.imperatorDrive);
        params->setProperty("imperatorTone", row.imperatorTone);
        params->setProperty("imperatorPresence", row.imperatorPresence);
        params->setProperty("imperatorVolume", row.imperatorVolume);
        params->setProperty("imperatorClipMode", row.imperatorClipMode);
        params->setProperty("imperatorSupply", row.imperatorSupply);
        params->setProperty("timotheosDrive", row.timotheosDrive);
        params->setProperty("timotheosBass", row.timotheosBass);
        params->setProperty("timotheosTone", row.timotheosTone);
        params->setProperty("timotheosLevel", row.timotheosLevel);
        params->setProperty("timotheosClip", row.timotheosClip);
        params->setProperty("timotheosSupply", row.timotheosSupply);
        params->setProperty("echoBoostVolume", row.echoBoostVolume);
        params->setProperty("echoBoostMode", row.echoBoostMode);
        params->setProperty("echoBoostInputTrim", row.echoBoostInputTrim);
        params->setProperty("echoBoostOutputTrim", row.echoBoostOutputTrim);
        params->setProperty("echoBoostTrimLink", row.echoBoostTrimLink);
        params->setProperty("echoBoostOutputLoad", row.echoBoostOutputLoad);
        params->setProperty("studioChorusMode", row.studioChorusMode);
params->setProperty("studioChorusRate", row.studioChorusRate);
        params->setProperty("studioChorusDepth", row.studioChorusDepth);
        params->setProperty("studioChorusOffset", row.studioChorusOffset);
        params->setProperty("studioChorusWidth", row.studioChorusWidth);
        params->setProperty("studioChorusColor", row.studioChorusColor);
        params->setProperty("studioChorusTone", row.studioChorusTone);
        params->setProperty("studioChorusInput", row.studioChorusInput);
        params->setProperty("studioChorusOutput", row.studioChorusOutput);
        params->setProperty("studioChorusPan", row.studioChorusPan);
        params->setProperty("studioChorusDelay", row.studioChorusDelay);
        params->setProperty("studioChorusHpf", row.studioChorusHpf);
        params->setProperty("uniModSpeed", row.uniModSpeed);
        params->setProperty("uniModIntensity", row.uniModIntensity);
        params->setProperty("uniModSwirl", row.uniModSwirl);
        params->setProperty("uniModDrive", row.uniModDrive);
        params->setProperty("uniModMatch", row.uniModMatch);
        params->setProperty("uniModTone", row.uniModTone);
        params->setProperty("uniModFeedback", row.uniModFeedback);
        params->setProperty("uniModSpread", row.uniModSpread);
        params->setProperty("uniModWidth", row.uniModWidth);
        params->setProperty("uniModMode", row.uniModMode);
        params->setProperty("uniModSpeedDiv2", row.uniModSpeedDiv2);
        params->setProperty("uniModBig", row.uniModBig);
        params->setProperty("juneChorusC1Enable", row.juneChorusC1Enable);
        params->setProperty("juneChorusC2Enable", row.juneChorusC2Enable);
        params->setProperty("juneChorusC1Rate", row.juneChorusC1Rate);
        params->setProperty("juneChorusC2Rate", row.juneChorusC2Rate);
        params->setProperty("juneChorusDepth", row.juneChorusDepth);
        params->setProperty("juneChorusC1Time", row.juneChorusC1Time);
        params->setProperty("juneChorusC2Time", row.juneChorusC2Time);
        params->setProperty("juneChorusC1Tone", row.juneChorusC1Tone);
        params->setProperty("juneChorusC2Tone", row.juneChorusC2Tone);
        params->setProperty("juneChorusFeedback", row.juneChorusFeedback);
        params->setProperty("juneChorusWidth", row.juneChorusWidth);
        params->setProperty("juneChorusC1Level", row.juneChorusC1Level);
        params->setProperty("juneChorusC2Level", row.juneChorusC2Level);
        params->setProperty("juneChorusMode", row.juneChorusMode);
  // Vibrato
  params->setProperty("vibratoRate", row.vibratoRate);
  params->setProperty("vibratoDepth", row.vibratoDepth);
  params->setProperty("vibratoTime", row.vibratoTime);
  params->setProperty("vibratoSpread", row.vibratoSpread);
  params->setProperty("vibratoTone", row.vibratoTone);
  params->setProperty("vibratoFeedback", row.vibratoFeedback);
  params->setProperty("vibratoMode", row.vibratoMode);
  // Phaser
  params->setProperty("phaserRate", row.phaserRate);
  params->setProperty("phaserDepth", row.phaserDepth);
  params->setProperty("phaserFeedback", row.phaserFeedback);
  params->setProperty("phaserTone", row.phaserTone);
  params->setProperty("phaserMode", row.phaserMode);
  // AutoWah
  params->setProperty("autowahSensitivity", row.autoWahSensitivity);
  params->setProperty("autowahAttack", row.autoWahAttack);
  params->setProperty("autowahRelease", row.autoWahRelease);
  params->setProperty("autowahMinFreq", row.autoWahMinFreq);
  params->setProperty("autowahMaxFreq", row.autoWahMaxFreq);
  params->setProperty("autowahResonance", row.autoWahResonance);
  params->setProperty("autowahMode", row.autoWahMode);
  params->setProperty("autowahDirection", row.autoWahDirection);
        params->setProperty("bbdChorusMix", row.bbdChorusMix);
        params->setProperty("bbdChorusDelay", row.bbdChorusDelay);
        params->setProperty("bbdChorusRegen", row.bbdChorusRegen);
        params->setProperty("bbdChorusStages", row.bbdChorusStages);
        params->setProperty("bbdChorusWave", row.bbdChorusWave);
        params->setProperty("bbdChorusSlowRate", row.bbdChorusSlowRate);
        params->setProperty("bbdChorusFastRate", row.bbdChorusFastRate);
        params->setProperty("bbdChorusDepth", row.bbdChorusDepth);
        params->setProperty("bbdChorusDetune", row.bbdChorusDetune);
        params->setProperty("bbdChorusAA", row.bbdChorusAA);
        params->setProperty("bbdChorusLpfFreq", row.bbdChorusLpfFreq);
        params->setProperty("bbdChorusLpfQ", row.bbdChorusLpfQ);
        params->setProperty("bbdChorusWidth", row.bbdChorusWidth);
        params->setProperty("bbdChorusClarity", row.bbdChorusClarity);
        params->setProperty("bbdChorusClean", row.bbdChorusClean);
        params->setProperty("bbdChorusMode", row.bbdChorusMode);
        params->setProperty("c1ChorusLevel", row.c1ChorusLevel);
        params->setProperty("c1ChorusMode", row.c1ChorusMode);
        params->setProperty("c1ChorusIntensity", row.c1ChorusIntensity);
        params->setProperty("c1ChorusVibDepth", row.c1ChorusVibDepth);
        params->setProperty("c1ChorusVibRate", row.c1ChorusVibRate);
        params->setProperty("c1ChorusStereoSpread", row.c1ChorusStereoSpread);
        params->setProperty("stress8InputGain", row.stress8InputGain);
        params->setProperty("stress8Threshold", row.stress8Threshold);
        params->setProperty("stress8Attack", row.stress8Attack);
        params->setProperty("stress8Release", row.stress8Release);
        params->setProperty("stress8Ratio", row.stress8Ratio);
        params->setProperty("stress8DetectorMode", row.stress8DetectorMode);
        params->setProperty("stress8AudioMode", row.stress8AudioMode);
        params->setProperty("stress8DynamicsMode", row.stress8DynamicsMode);
        params->setProperty("stress8Hpf", row.stress8Hpf);
        params->setProperty("stress8OutputGain", row.stress8OutputGain);
        params->setProperty("stress8EqLowGain", row.stress8EqLowGain);
        params->setProperty("stress8EqLowFreq", row.stress8EqLowFreq);
        params->setProperty("stress8EqMidGain", row.stress8EqMidGain);
        params->setProperty("stress8EqMidFreq", row.stress8EqMidFreq);
        params->setProperty("stress8EqMidQ", row.stress8EqMidQ);
        params->setProperty("stress8EqHighGain", row.stress8EqHighGain);
        params->setProperty("stress8EqHighFreq", row.stress8EqHighFreq);
        params->setProperty("stress8InputTrim", row.stress8InputTrim);
        params->setProperty("stress8StereoLink", row.stress8StereoLink);
        params->setProperty("ampSpringDrive", row.ampSpringDrive);
        // In-law marker (the BbdChorus clarity-live pattern): saves/JSON
        // without it carry the OLD unipolar 0..+24 drive face; the loaders
        // remap once (ProcessorState + ChainState) and new writes stamp this.
        params->setProperty("ampSpringInLawV1", 1);
        params->setProperty("ampSpringHpf", row.ampSpringHpf);
        params->setProperty("ampSpringLpf", row.ampSpringLpf);
        params->setProperty("ampSpringPreampType", row.ampSpringPreampType);
        params->setProperty("ampSpringPredelay", row.ampSpringPredelay);
        params->setProperty("ampSpringTension", row.ampSpringTension);
        params->setProperty("ampSpringDecay", row.ampSpringDecay);
        params->setProperty("ampSpringExcitation", row.ampSpringExcitation);
        params->setProperty("ampSpringWidth", row.ampSpringWidth);
        params->setProperty("ampSpringDucking", row.ampSpringDucking);
        params->setProperty("ampSpringMid", row.ampSpringMid);
        params->setProperty("ampSpringPresence", row.ampSpringPresence);
        params->setProperty("ampSpringVolume", row.ampSpringVolume);
        params->setProperty("ampSpringModel", row.ampSpringModel);
        params->setProperty("ampSpringMixMode", row.ampSpringMixMode);
        params->setProperty("ampSpringModRate", row.ampSpringModRate);
        params->setProperty("ampSpringModDepth", row.ampSpringModDepth);
        params->setProperty("epTapeDelay", row.epTapeDelay);
        params->setProperty("epTapeSustain", row.epTapeSustain);
        params->setProperty("epTapeRecord", row.epTapeRecord);
        params->setProperty("epTapeVolume", row.epTapeVolume);
        params->setProperty("epTapeBass", row.epTapeBass);
        params->setProperty("epTapeTreble", row.epTapeTreble);
        params->setProperty("epTapeVarispeed", row.epTapeVarispeed);
        params->setProperty("epTapeNoise", row.epTapeNoise);
        params->setProperty("epTapeDucking", row.epTapeDucking);
        params->setProperty("epTapeAge", row.epTapeAge);
        params->setProperty("epTapeInGain", row.epTapeInGain);
        params->setProperty("epTapeOutGain", row.epTapeOutGain);
        params->setProperty("epTapeMix", row.epTapeMix);
        params->setProperty("epTapeMode", row.epTapeMode);
        params->setProperty("epTapePreampType", row.epTapePreampType);
        params->setProperty("epTapeMid", row.epTapeMid);
        params->setProperty("epTapeWow", row.epTapeWow);
        params->setProperty("epTapeFlutter", row.epTapeFlutter);
        params->setProperty("epTapeHead1", row.epTapeHead1);
        params->setProperty("epTapeHead2", row.epTapeHead2);
        params->setProperty("epTapeHead3", row.epTapeHead3);
        params->setProperty("rackDelayTime", row.rackDelayTime);
        params->setProperty("rackDelayLevel1", row.rackDelayLevel1);
        params->setProperty("rackDelayFeedback", row.rackDelayFeedback);
        params->setProperty("rackDelayDrive", row.rackDelayDrive);
        params->setProperty("rackDelayHigh", row.rackDelayHigh);
        params->setProperty("rackDelayDark", row.rackDelayDark);
        params->setProperty("rackDelayBits", row.rackDelayBits);
        params->setProperty("rackDelayWidth", row.rackDelayWidth);
        params->setProperty("rackDelayTime2", row.rackDelayTime2);
        params->setProperty("rackDelayLevel2", row.rackDelayLevel2);
        params->setProperty("rackDelayTap1", row.rackDelayTap1);
        params->setProperty("rackDelayTap2", row.rackDelayTap2);
        params->setProperty("rackDelayTime3", row.rackDelayTime3);
        params->setProperty("rackDelayLevel3", row.rackDelayLevel3);
        params->setProperty("rackDelayTap3", row.rackDelayTap3);
        params->setProperty("rackDelayTime2x", row.rackDelayTime2x);
        params->setProperty("rackDelayRate48", row.rackDelayRate48);
        params->setProperty("rackDelayModRate", row.rackDelayModRate);
        params->setProperty("rackDelayModDepth", row.rackDelayModDepth);
        params->setProperty("rackDelayNoise", row.rackDelayNoise);
        params->setProperty("rackDelayVint", row.rackDelayVint);
        params->setProperty("rackDelayMode", row.rackDelayMode);
        params->setProperty("rackDelayPingPong", row.rackDelayPingPong);
        params->setProperty("rackReverbMode", row.rackReverbMode);
        params->setProperty("rackReverbDecay", row.rackReverbDecay);
        params->setProperty("rackReverbDamp", row.rackReverbDamp);
        params->setProperty("rackReverbPre", row.rackReverbPre);
        params->setProperty("rackReverbDiffuse", row.rackReverbDiffuse);
        params->setProperty("rackReverbEarly", row.rackReverbEarly);
        params->setProperty("rackReverbLate", row.rackReverbLate);
        params->setProperty("rackReverbSize", row.rackReverbSize);
        params->setProperty("rackReverbBits", row.rackReverbBits);
        params->setProperty("rackReverbNoise", row.rackReverbNoise);
        params->setProperty("rackReverbDark", row.rackReverbDark);
        params->setProperty("rackReverbHp", row.rackReverbHp);
        params->setProperty("rackReverbDrive", row.rackReverbDrive);
        params->setProperty("rackReverbWidth", row.rackReverbWidth);
        params->setProperty("rackReverbRate48", row.rackReverbRate48);
        params->setProperty("rackReverbModRate", row.rackReverbModRate);
        params->setProperty("rackReverbModDepth", row.rackReverbModDepth);
        params->setProperty("rackReverbVint", row.rackReverbVint);
        params->setProperty("springSize", row.springSize);
        params->setProperty("springResonance", row.springResonance);
        params->setProperty("springDamping", row.springDamping);
        params->setProperty("springCoupling", row.springCoupling);
        params->setProperty("springSpread", row.springSpread);
        params->setProperty("springPitch", row.springPitch);
        params->setProperty("springCoils", row.springCoils);
        params->setProperty("springStages", row.springStages);
        params->setProperty("springModRate", row.springModRate);
        params->setProperty("springModDepth", row.springModDepth);
        params->setProperty("springWidth", row.springWidth);
        params->setProperty("springReverbMode", row.springReverbMode);
        params->setProperty("oceanSize", row.oceanSize);
        params->setProperty("oceanFeedback", row.oceanFeedback);
        params->setProperty("oceanDamping", row.oceanDamping);
        params->setProperty("oceanLoCut", row.oceanLoCut);
        params->setProperty("oceanPreDiffuse", row.oceanPreDiffuse);
        params->setProperty("oceanTankDiffuse", row.oceanTankDiffuse);
        params->setProperty("oceanModRate", row.oceanModRate);
        params->setProperty("oceanModDepth", row.oceanModDepth);
        params->setProperty("oceanSpread", row.oceanSpread);
        params->setProperty("oceanBloom", row.oceanBloom);
        params->setProperty("oceanReverbMode", row.oceanReverbMode);
        params->setProperty("fetRatio", row.fetRatio);
        params->setProperty("fetThreshold", row.fetThreshold);
        params->setProperty("fetAttack", row.fetAttack);
        params->setProperty("fetRelease", row.fetRelease);
        params->setProperty("fetSag", row.fetSag);
        params->setProperty("fetScHp", row.fetScHp);
        params->setProperty("fetScLp", row.fetScLp);
        params->setProperty("fetBody", row.fetBody);
        params->setProperty("fetMid", row.fetMid);
        params->setProperty("fetPresence", row.fetPresence);
        params->setProperty("fetSat", row.fetSat);
        params->setProperty("fetDetect", row.fetDetect);
        params->setProperty("fetMode", row.fetMode);
        params->setProperty("fetPreset", row.fetPreset);
        params->setProperty("chorusRateHz", row.chorusRateHz);
        params->setProperty("chorusDepthMs", row.chorusDepthMs);
        params->setProperty("chorusSpread", row.chorusSpread);
        params->setProperty("chorusTone", row.chorusTone);
        params->setProperty("chorusWave", row.chorusWave);
        params->setProperty("chorusWaveV2", row.chorusWave);
        params->setProperty("tremoloRateHz", row.tremoloRateHz);
        params->setProperty("tremoloDepth", row.tremoloDepth);
        params->setProperty("tremoloTone", row.tremoloTone);
        params->setProperty("tremoloSpread", row.tremoloSpread);
        params->setProperty("ampTremoloStyle", row.ampTremoloStyle);
        params->setProperty("ampTremoloRateHz", row.ampTremoloRateHz);
        params->setProperty("ampTremoloDepth", row.ampTremoloDepth);
        params->setProperty("ampTremoloGainDb", row.ampTremoloGainDb);
        params->setProperty("tremoloWave", row.tremoloWave);
        params->setProperty("tremoloWaveV2", row.tremoloWave);
        params->setProperty("waveLevel", row.waveLevel);
        params->setProperty("waveShape", row.waveShape);
        params->setProperty("waveMode", row.waveMode);
        params->setProperty("waveBurstRate", row.waveBurstRate);
        params->setProperty("waveBurstMs", row.waveBurstMs);
        params->setProperty("volume", row.volume);
        params->setProperty("compRatio", row.compRatio);
        params->setProperty("compAttackMs", row.compAttackMs);
        params->setProperty("compReleaseMs", row.compReleaseMs);
        params->setProperty("compToneDb", row.compToneDb);
        params->setProperty("compScHpHz", row.compScHpHz);
        params->setProperty("compThresholdDb", row.compThresholdDb);
        params->setProperty("compMode", row.compMode);
        params->setProperty("compType", row.compType);
        params->setProperty("compMbc", row.compMbc);
        params->setProperty("compClip", row.compClip);
        params->setProperty("compKnee", row.compKnee);
        params->setProperty("reverbDecayMs", row.reverbDecayMs);
        params->setProperty("reverbPreMs", row.reverbPreMs);
        params->setProperty("reverbDry", row.reverbDry);
        params->setProperty("reverbTone", row.reverbTone);
        params->setProperty("reverbSize", row.reverbSize);
        params->setProperty("reverbWidth", row.reverbWidth);
        params->setProperty("reverbMode", row.reverbMode);
        // 2026-10-15: the UI JSON round trip must carry the same mode-order v2
        // marker the ValueTree save does (ProcessorState.cpp) -- without it the
        // ChainState::parseItem remap (ChainState.cpp:203) misfired on every UI
        // save/load, shuffling stored modes (e.g. Hall 4 -> Chamber 3).
        params->setProperty("reverbModeOrderV1", 1);
        params->setProperty("reverbType0", row.reverbType0);
        params->setProperty("reverbType1", row.reverbType1);
        params->setProperty("reverbType2", row.reverbType2);
        params->setProperty("reverbType3", row.reverbType3);
        params->setProperty("reverbType4", row.reverbType4);
        params->setProperty("reverbType5", row.reverbType5);
        params->setProperty("reverbDensity", row.reverbDensity);
        params->setProperty("reverbMod", row.reverbMod);
        params->setProperty("reverbSharedMod", row.reverbSharedMod);
        params->setProperty("reverbWave", row.reverbWave);
        params->setProperty("reverbSprings", row.reverbSprings);
        params->setProperty("reverbSag", row.reverbSag);
        params->setProperty("reverbBright", row.reverbBright);
        params->setProperty("reverbBloom", row.reverbBloom);
        params->setProperty("reverbEarly", row.reverbEarly);
        params->setProperty("reverbAir", row.reverbAir);
        params->setProperty("reverbVolley", row.reverbVolley);
        params->setProperty("reverbBass", row.reverbBass);
        params->setProperty("reverbBuild", row.reverbBuild);
        params->setProperty("reverbSpace", row.reverbSpace);
        params->setProperty("reverbLoCut", row.reverbLoCut);
        params->setProperty("convGain", row.convGain);
        params->setProperty("convWidth", row.convWidth);
        params->setProperty("convDry", row.convDry);
        params->setProperty("convWidthMono", row.convWidthMono);
        params->setProperty("convWidthStereo", row.convWidthStereo);
        params->setProperty("convIrChannels", row.convIrChannels);
        params->setProperty("convStartS", row.convStartS);
        params->setProperty("convEndS", row.convEndS);
        params->setProperty("convPitch", row.convPitch);
        params->setProperty("convPreMs", row.convPreMs);
        params->setProperty("convFadeIn", row.convFadeIn);
        params->setProperty("convFadeOut", row.convFadeOut);
        params->setProperty("convInCurve", row.convInCurve);
        params->setProperty("convOutCurve", row.convOutCurve);
        params->setProperty("convMod", row.convMod);
        // Convolution block's loaded IR (display only; the IR data itself
        // is session and does not persist). Item-level, like parseItem
        // reads it.
        if (row.convIrName.isNotEmpty())
          item->setProperty("convIrName", row.convIrName);
        if (row.convIrPath.isNotEmpty())
          item->setProperty("convIrPath", row.convIrPath);
        if (row.convIrLoaded)
          item->setProperty("convIrLoaded", true);
        if (row.convSeconds > 0.0)
          item->setProperty("convSeconds", row.convSeconds);
        if (row.convRawSeconds > 0.0)
          item->setProperty("convRawSeconds", row.convRawSeconds);
        // Cabinet block: the blend/gain/phase params ride the params object
        // (like the conv params); the per-slot IR identity is item-level
        // (display only + restore path; the IR data itself is session and
        // does not persist).
        params->setProperty("cabBlend", row.cabBlend);
        params->setProperty("cabAutoAlign", row.cabAutoAlign ? 1.0 : 0.0);
        params->setProperty("cabLevelA", row.cabLevelA);
        params->setProperty("cabLevelB", row.cabLevelB);
        params->setProperty("cabPanA", row.cabPanA);
        params->setProperty("cabPanB", row.cabPanB);
        params->setProperty("cabSmoothA", row.cabSmoothA);
        params->setProperty("cabSmoothB", row.cabSmoothB);
        params->setProperty("cabLpA", row.cabLpA);
        params->setProperty("cabLpB", row.cabLpB);
        params->setProperty("cabHpA", row.cabHpA);
        params->setProperty("cabHpB", row.cabHpB);
        params->setProperty("cabLowA", row.cabLowA);
        params->setProperty("cabLowB", row.cabLowB);
        params->setProperty("cabMidA", row.cabMidA);
        params->setProperty("cabMidB", row.cabMidB);
        params->setProperty("cabHighA", row.cabHighA);
        params->setProperty("cabHighB", row.cabHighB);
        params->setProperty("cabPunchA", row.cabPunchA);
        params->setProperty("cabPunchB", row.cabPunchB);
        params->setProperty("cabPhaseTimeA", row.cabPhaseTimeA);
        params->setProperty("cabPhaseTimeB", row.cabPhaseTimeB);
        if (row.cabIrNameA.isNotEmpty())
          item->setProperty("cabIrNameA", row.cabIrNameA);
        if (row.cabIrNameB.isNotEmpty())
          item->setProperty("cabIrNameB", row.cabIrNameB);
        if (row.cabIrPathA.isNotEmpty())
          item->setProperty("cabIrPathA", row.cabIrPathA);
        if (row.cabIrPathB.isNotEmpty())
          item->setProperty("cabIrPathB", row.cabIrPathB);
        if (row.cabIrLoadedA)
          item->setProperty("cabIrLoadedA", true);
        if (row.cabIrLoadedB)
          item->setProperty("cabIrLoadedB", true);
        if (row.cabSecondsA > 0.0)
          item->setProperty("cabSecondsA", row.cabSecondsA);
        if (row.cabSecondsB > 0.0)
          item->setProperty("cabSecondsB", row.cabSecondsB);
        item->setProperty("params", juce::var(params.get()));
        chainArray.add(juce::var(item.get()));
        continue;
      }

      item->setProperty("kind", "tone");

      // Slim tone summary, nested (not spread) so runtime fields never
      // collide with tone fields. Built once when the tone was set (see
      // makeToneSummary) and shipped by reference.
      juce::var toneVar = row.toneSummary;
      if (!toneVar.isObject()) {
        // Corrupt toneJson: emit a minimal stand-in so the UI's `tone`
        // field is always an object.
        juce::DynamicObject::Ptr fallback = new juce::DynamicObject();
        fallback->setProperty("id", row.toneId);
        fallback->setProperty("title", "Tone " + juce::String(row.toneId));
        fallback->setProperty("models", juce::Array<juce::var>());
        toneVar = juce::var(fallback.get());
      }
      item->setProperty("tone", toneVar);

      item->setProperty("activeModelId", row.activeModelId);
      item->setProperty("loaded", row.loaded);
      item->setProperty("loadFailed", row.loadFailed);
      item->setProperty("modelLoading", row.modelLoading);
      // Long (reverb-like) IR: drives the UI's Mix knob default/Alt-click
      // reset and the Out knob help (long IRs carry no -18 dB pad).
      item->setProperty("irLong", row.irLong);
      // How an IR block runs its file: "stereo", or "mono-<why>". The block
      // card shows it and offers the stereo/mono choice where there is one.
      if (row.irImage.isNotEmpty())
        item->setProperty("irImage", row.irImage);

      if (row.hasInputDbu)
        item->setProperty("inputLevelDbu", row.inputDbu);
      if (row.hasOutputDbu)
        item->setProperty("outputLevelDbu", row.outputDbu);

      juce::DynamicObject::Ptr params = new juce::DynamicObject();
      params->setProperty("enabled", row.enabled);
      params->setProperty("normalize", row.normalize);
      params->setProperty("slimSize", row.slimSize);
      params->setProperty("inputGain", row.inputGain);
      params->setProperty("outputGain", row.outputGain);
      params->setProperty("mix", row.mix);
      params->setProperty("eq", row.eq);
      if (row.isNamAmp) {
        // The flag the UI's ChainState::parseItem keys off (boolean(params,
        // "namAmp")) — without it every block parses as a plain tone and the
        // NAM Amp face never shows.
        params->setProperty("namAmp", true);
        params->setProperty("ampFilterMode", row.ampFilterMode);
        params->setProperty("ampToneStackStyle", row.ampToneStackStyle);
        params->setProperty("ampToneStackPre", row.ampToneStackPre);
        params->setProperty("ampToneStackEnabled", row.ampToneStackEnabled);
        params->setProperty("ampToneStackStatic", row.ampToneStackStatic);
        params->setProperty("ampToneStackBass", row.ampToneStackBass);
        params->setProperty("ampToneStackMid", row.ampToneStackMid);
        params->setProperty("ampToneStackTreb", row.ampToneStackTreb);
        params->setProperty("ampGraphicEqB0", row.ampGraphicEqB0);
        params->setProperty("ampGraphicEqB1", row.ampGraphicEqB1);
        params->setProperty("ampGraphicEqB2", row.ampGraphicEqB2);
        params->setProperty("ampGraphicEqB3", row.ampGraphicEqB3);
        params->setProperty("ampGraphicEqB4", row.ampGraphicEqB4);
        params->setProperty("ampGraphicEqOn", row.ampGraphicEqOn);
        params->setProperty("ampGraphicEqLoCut", row.ampGraphicEqLoCut);
        params->setProperty("ampGraphicEqHiCut", row.ampGraphicEqHiCut);
        params->setProperty("ampPresence", row.ampPresence);
        params->setProperty("ampDensity", row.ampDensity);
        params->setProperty("ampEnhancerDryWet", row.ampEnhancerDryWet);
        params->setProperty("ampEnhancerThickness", row.ampEnhancerThickness);
        params->setProperty("ampEnhancerBody", row.ampEnhancerBody);
        params->setProperty("ampEnhancerBrilliance", row.ampEnhancerBrilliance);
      }
      item->setProperty("params", juce::var(params.get()));

      chainArray.add(juce::var(item.get()));
    }
    return chainArray;
  };

  juce::DynamicObject::Ptr state = new juce::DynamicObject();
  state->setProperty("revision", static_cast<int>(revision));
  state->setProperty("chain", serializeChain(left));
  if (stereo)
    state->setProperty("chainRight", serializeChain(right));
  // The shared lanes; each present exactly when its routing (`branch`,
  // `merge`) is.
  if (branched)
    state->setProperty("chainHead", serializeChain(head));
  if (merged)
    state->setProperty("chainTail", serializeChain(tail));
  // History flags ride along with the chain state: they only ever change
  // together with a revision bump (mutation, undo/redo or a state load).
  state->setProperty("canUndo", canUndo);
  state->setProperty("canRedo", canRedo);
  // Whether the in-app block clipboard holds a copied block (Paste enabled
  // on insert slots). The clipboard snapshot is self-contained, so this
  // stays true across preset switches and after the source block is gone.
  state->setProperty("canPasteBlock", canPaste);
  // True when nothing distinguishes this state from a fresh instance (see
  // isChainAtDefault); the top bar's New button greys out on it.
  state->setProperty("atDefault", atDefault);
  if (presetId.isNotEmpty()) {
    juce::DynamicObject::Ptr preset = new juce::DynamicObject();
    preset->setProperty("id", presetId);
    preset->setProperty("name", presetName);
    state->setProperty("preset", juce::var(preset.get()));
  }
  state->setProperty("stereoEnabled", stereo);
  // The block playing an auditioned tone, while one is up (see
  // beginAudition): a tone block of the lanes below that is not part of the
  // chain until it is committed.
  if (!auditionBlockId.empty())
    state->setProperty("auditionBlockId", juce::String(auditionBlockId));
  // Routing. `branch`: `chainHead` holds the blocks ahead of the branch
  // point, which feed both chains. `merge`: `chainTail` holds the blocks
  // after the merge point; `mono` says the chains are summed to one signal
  // there (a NAM in the tail, or a mono rig) instead of placed on a stereo
  // bus by the pans. Both are objects so they can grow fields.
  if (branched)
    state->setProperty("branch", juce::var(new juce::DynamicObject()));
  if (merged) {
    juce::DynamicObject::Ptr merge = new juce::DynamicObject();
    merge->setProperty("mono", mergeMono);
    state->setProperty("merge", juce::var(merge.get()));
  }
  state->setProperty("activeSide", activeSide);
  // True when a real stereo source feeds the plugin (stereo host bus or a
  // stereo standalone input device); drives the faceplate input-mode button
  // and the dual input meters.
  state->setProperty("stereoInput", stereoInputDetected.load());
  // Output-side twin: false on a mono rig (mono host bus, or a one-channel
  // standalone output device). Spread is idle then (the UI greys it out),
  // and stereo chains are summed to mono (see processImageStage): the UI
  // dims the pans and shows the MONO chip on the pan rail.
  state->setProperty("stereoOutput", stereoOutputDetected.load());
  // True in the standalone app; gates standalone-only settings.
  state->setProperty("standalone", isStandalone());
  state->setProperty("inputMode", inputModeToString(getInputMode()));
  // True while dual mono is actually running (mode selected on a mono chain
  // with a stereo source *and* a stereo rig; see dualMonoEngaged). The UI
  // shows stereo output meters and the Balance control, and dims Spread.
  state->setProperty("dualMonoActive", dualMonoEngaged());
  // Spread's placement on a mono chain: before the chain (two voices, one
  // per side of the double) or after it (see setSpreadPre).
  state->setProperty("spreadPre", isSpreadPre());
  // True while an enabled IR block runs in true stereo, so a mono chain puts
  // two different channels out. The UI shows stereo output meters.
  state->setProperty("stereoIrActive", stereoIr);
  // Machine-wide settings ride this payload because they change together
  // with a revision bump, like everything else Settings displays.
  state->setProperty("namSlimSizeDefault", namSlimSizeDefault.load());
  state->setProperty("multiCore", multiCoreEnabled.load());
  // The EQ editor mirrors the biquad math client-side; block EQs run in the
  // chain domain, so the drawn curve must use the live chain rate (48 kHz x
  // oversampling factor), not the host rate (see ChainDomain.h).
  state->setProperty("sampleRate", chainSampleRate());
  return state.get();
}

juce::var TONE3000Processor::getMeterLevels() const {
  juce::DynamicObject::Ptr root = new juce::DynamicObject();
  // Main meters ship as [L, R] pairs (mono sources report L == R). The UI
  // store derives the combined mono value as max(L, R).
  auto channelPair = [](float l, float r) {
    juce::Array<juce::var> pair;
    pair.add(l);
    pair.add(r);
    return juce::var(pair);
  };
  root->setProperty("input", channelPair(inputMeterLevelL.load(), inputMeterLevelR.load()));
  root->setProperty("output", channelPair(outputMeterLevelL.load(), outputMeterLevelR.load()));
  // Audio-callback load as a 0..1 proportion (the hint bar shows it as a %).
  root->setProperty("cpu", loadMeasurer.getLoadAsProportion());
  // Stereo-image output correlation (-1..1, 1 when the engine is idle) for
  // the mono-compatibility meter: whichever image engine the mode runs
  // (Spread in mono, the Align deck in stereo; on a merged rig Align runs
  // at the merge point). Riding this poll costs no extra call.
  juce::DynamicObject::Ptr blocks = new juce::DynamicObject();
  {
    // Meter values are atomics; the lock only guards chain iteration and
    // the routing state. Hold time is a few property writes, so contention
    // with the audio thread is negligible even at per-frame polling rates.
    juce::ScopedLock lock(chainMutex);
    root->setProperty("correlation", !stereoEnabled.load()    ? spreadCorrelation.value()
                                     : mergeMixing() ? mergeMixer.correlation()
                                                            : stereoOffset.correlation());
    for (const auto& chain : lanes) {
      for (const auto& block : chain) {
        if (block->type == ChainBlockType::INSERT)
          continue;
        juce::DynamicObject::Ptr levels = new juce::DynamicObject();
        levels->setProperty("in", block->inputMeterDb.load());
        // "out" is the louder channel; "outLR" keeps the two apart.
        const float outL = block->outputMeterDbL.load(), outR = block->outputMeterDbR.load();
        levels->setProperty("out", std::max(outL, outR));
        levels->setProperty("outLR", channelPair(outL, outR));
        // Compressor gain reduction (reduction amount, dB 0..60, 0 = idle)
        // rides the same poll (Studio Compressor, FET Compressor and
        // Stress-8); absent for every other kind.
        if (block->effectKind == EffectKind::StudioCompressor)
          levels->setProperty("gr", block->studioCompGrMeterDb.load());
        else if (block->effectKind == EffectKind::FetCompressor)
          levels->setProperty("gr", block->fetGrMeterDb.load());
        else if (block->effectKind == EffectKind::Stress8)
          levels->setProperty("gr", block->stress8GrMeterDb.load());
        blocks->setProperty(juce::String(block->id), juce::var(levels.get()));
      }
    }
  }
  root->setProperty("blocks", juce::var(blocks.get()));
  return root.get();
}

// ####################
// STEREO MODE
// ####################
void TONE3000Processor::setStereoMode(bool enabled) {
  // Mono ↔ stereo rewires the whole routing (one chain on both channels ↔
  // two independent lanes) with no single block to fade, so mute-splice like
  // reorder. Cheap early-out first: no fade when nothing changes.
  if (stereoEnabled.load() == enabled)
    return;

  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  if (stereoEnabled.load() == enabled)
    return;

  pushChainHistory();

  auto& right = lane(ChainSide::Right);
  stereoEnabled.store(enabled);

  if (!enabled)
    pendingAddSide = ChainSide::Left;

  // The routing and the shared lanes stay as they are: mono mode plays the
  // Left path through the same rig. The tail's baseline counts the chains
  // the mode shows.
  alignLaneLengths();
  enforceBranchInputMode();

  // Make sure the right chain's engines are ready to run in the chain domain.
  if (enabled)
    prepareChain(right);

  // Dual mono only applies to a mono chain, so with it selected the mode
  // switch moves the NAM voice requirement (see wantedNamVoices): rebuild
  // the engines and hold this fade until they land, like a preset load.
  if (requeueNamEnginesForVoiceCount())
    editFade.releaseWhenChainLoadsSettle();

  bumpChainRevision();
  DBG("Stereo mode " << (enabled ? "enabled" : "disabled"));
}

// ####################
// CHAIN ROUTING
// ####################

// Give every lane its shape for the routing. On screen the rig is rows of
// slots in three sections: the head, the chains side by side, the tail.
//
//  - A shared lane without its routing (a stale restore) would be
//    unreachable: its blocks go back to their home chain.
//  - A row always ends in the baseline of free slots (normalizeLaneInserts),
//    counted against the columns ahead of it. That is the tail on a merged
//    rig, the chains otherwise.
//  - The lanes ahead of the last one (the head; the chains of a merged rig)
//    hold exactly what the user put in them, and at least one slot: an
//    empty one is a dry path. Nothing is added to or trimmed from them, so
//    a branch or merge point sits straight against their end blocks, and
//    an empty slot dragged in stays where it was dropped.
//
// Pure bookkeeping: callers own history/revision/fade.
void TONE3000Processor::alignLaneLengths() {
  Lane& head = lane(ChainSide::Head);
  Lane& left = lane(ChainSide::Left);
  Lane& right = lane(ChainSide::Right);
  Lane& tail = lane(ChainSide::Tail);

  if (!chainBranch.active && !head.empty()) {
    // A head that held no tone was only its one empty slot: nothing to
    // return, and the home chain keeps its own slots where they are.
    if (!std::all_of(head.begin(), head.end(), isInsertBlock)) {
      Lane& home = lane(chainBranch.home);
      home.insert(home.begin(), std::make_move_iterator(head.begin()),
                  std::make_move_iterator(head.end()));
    }
    head.clear();
  }
  if (!chainMerge.active && !tail.empty()) {
    Lane& home = lane(chainMerge.home);
    home.insert(home.end(), std::make_move_iterator(tail.begin()),
                std::make_move_iterator(tail.end()));
    tail.clear();
  }

  const auto keepOneSlot = [](Lane& l) {
    if (l.empty())
      l.push_back(makeInsertBlock());
  };
  if (chainBranch.active)
    keepOneSlot(head);
  const int headColumns = static_cast<int>(head.size());

  if (!chainMerge.active) {
    normalizeLaneInserts(left, headColumns);
    normalizeLaneInserts(right, headColumns);
    return;
  }
  // A merge side that holds no tone blocks keeps exactly ONE slot (the dry
  // path, pinned by the merge tests). With persistent gaps an emptied side
  // holds several inserts, so collapse any all-insert side to a single slot
  // (this also covers the empty-lane case keepOneSlot used to pad).
  const auto collapseInsertOnlySide = [](Lane& l) {
    if (std::all_of(l.begin(), l.end(), isInsertBlock)) {
      l.clear();
      l.push_back(makeInsertBlock());
    }
  };
  collapseInsertOnlySide(left);
  collapseInsertOnlySide(right);
  const size_t chainColumns = stereoEnabled.load() ? std::max(left.size(), right.size()) : left.size();
  normalizeLaneInserts(tail, headColumns + static_cast<int>(chainColumns));
}

// Make a routing: stereo mode, on a slot of the Left or the Right chain,
// while the rig has none of that kind. A branch takes that chain's blocks
// up to and including the slot into the head; a merge takes the blocks
// past the slot into the tail.
bool TONE3000Processor::setSharedLane(SharedLane& shared, ChainSide laneSide,
                                      const juce::String& side, const std::string& afterBlockId) {
  // Rerouting the chains is structural (no single block to fade), so
  // mute-splice like reorder.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  const auto home = chainSideFromName(side);
  const bool onChain = home == ChainSide::Left || home == ChainSide::Right;
  const int afterIdx =
      stereoEnabled.load() && onChain ? slotIndexIn(lane(*home), afterBlockId) : -1;
  if (shared.active || afterIdx < 0) {
    DBG("Routing rejected: already set, or not a slot of a chain in stereo mode");
    return false;
  }

  pushChainHistory();

  Lane& chain = lane(*home);
  Lane& sharedBlocks = lane(laneSide);
  const auto cut = chain.begin() + afterIdx + 1;
  if (laneSide == ChainSide::Head) {
    sharedBlocks.assign(std::make_move_iterator(chain.begin()), std::make_move_iterator(cut));
    chain.erase(chain.begin(), cut);
  } else {
    sharedBlocks.assign(std::make_move_iterator(cut), std::make_move_iterator(chain.end()));
    chain.erase(cut, chain.end());
    // The merge sits straight against both chains' last blocks: the free
    // slots they ended in are the tail's from here on.
    for (const ChainSide s : {ChainSide::Left, ChainSide::Right}) {
      Lane& l = lane(s);
      while (l.size() > 1 && isInsertBlock(l.back()))
        l.pop_back();
    }
  }
  shared = {true, *home};
  alignLaneLengths();
  enforceBranchInputMode();

  bumpChainRevision();
  DBG("Chains " << (laneSide == ChainSide::Head ? "branched" : "merged") << " after block "
                << afterBlockId << " of the " << side << " chain");
  return true;
}

bool TONE3000Processor::setChainBranch(const juce::String& side,
                                       const std::string& afterBlockId) {
  return setSharedLane(chainBranch, ChainSide::Head, side, afterBlockId);
}

bool TONE3000Processor::setChainMerge(const juce::String& side,
                                      const std::string& afterBlockId) {
  return setSharedLane(chainMerge, ChainSide::Tail, side, afterBlockId);
}

// Shared by the two clear calls: the shared lane's blocks return to their
// home chain (alignLaneLengths moves them).
bool TONE3000Processor::clearSharedLane(SharedLane& shared, ChainSide laneSide) {
  {
    juce::ScopedLock lock(chainMutex);
    if (!shared.active || !stereoEnabled.load())
      return false;  // nothing to clear: no fade, no history entry
  }

  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);
  if (!shared.active || !stereoEnabled.load())
    return false;

  pushChainHistory();
  shared.active = false;
  if (pendingAddSide == laneSide)
    pendingAddSide = shared.home;
  alignLaneLengths();
  bumpChainRevision();
  return true;
}

bool TONE3000Processor::clearChainBranch() {
  return clearSharedLane(chainBranch, ChainSide::Head);
}

bool TONE3000Processor::clearChainMerge() {
  return clearSharedLane(chainMerge, ChainSide::Tail);
}

void TONE3000Processor::setActiveEditChain(const juce::String& side) {
  juce::ScopedLock lock(chainMutex);
  if (const auto named = chainSideFromName(side))
    pendingAddSide = *named;
  bumpChainRevision();
}

bool TONE3000Processor::swapChains() {
  // Both chains change output channel at once; mute-splice like reorder.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  if (!stereoEnabled.load())
    return false;

  pushChainHistory();
  // Insert slots travel with their lane (ids are lane-agnostic UUIDs, so
  // global uniqueness is preserved); each lane's slot invariant moves
  // wholesale with its blocks.
  std::swap(lane(ChainSide::Left), lane(ChainSide::Right));

  // The shared lanes stay where they are; only their home chains moved.
  chainBranch.home = otherSide(chainBranch.home);
  chainMerge.home = otherSide(chainMerge.home);
  alignLaneLengths();

  // Polarity flips describe the captures, so they travel with their lanes
  // (pans stay put: they're image placement, not chain state).
  auto* invLeft = parameters.getParameter("chainInvertLeft");
  auto* invRight = parameters.getParameter("chainInvertRight");
  if (invLeft != nullptr && invRight != nullptr && invLeft->getValue() != invRight->getValue()) {
    const float left = invLeft->getValue();
    invLeft->setValueNotifyingHost(invRight->getValue());
    invRight->setValueNotifyingHost(left);
  }

  bumpChainRevision();
  DBG("Swapped Left/Right chains");
  return true;
}

bool TONE3000Processor::setBlockParam(const std::string& blockId, const juce::String& param,
                                      double value) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type == ChainBlockType::INSERT)
    return false;

  // The EP Tape ERASE control is a momentary ACTION, not a stored param:
  // it zero-fills the tape rings + the sound-on-sound loop through the
  // engine's erase() (the message-thread contract is the same one the
  // epTape* param arms ride -- chainMutex held). No state change, no undo
  // entry, no whitelist round-trip -- fire and forget (the gallery tile's
  // ERASE button + the node strip's header-slot Erase button both ride
  // this arm; the value is ignored -- the action IS the call).
  if (param == "epTapeErase") {
    if (block->effectKind != EffectKind::EpTape)
      return false;
    block->eptape.erase();
    return true;
  }

  // Validate before recording history, so failed calls never leave an entry.
  const bool isEffectParam = param == "delayTimeMs" || param == "delayFeedback" ||
                             param == "delayDamping" || param == "delaySpread" || param == "chorusRateHz" ||
                             param == "chorusDepthMs" || param == "chorusSpread" ||
                             param == "chorusTone" || param == "chorusWave" ||
                             param == "delayBpm" || param == "delaySubdivision" ||
                             param == "delaySynced" || param == "delayMode" || param == "delayPing" || param == "delayHeads" || param == "delayChip" || param == "delayMod" || param == "delayMmRateHz" || param == "delayMagRateHz" || param == "delayRateHz" || param == "studioDelayMode" || param == "studioDelayTimeMs" || param == "studioDelayFeedback" || param == "studioDelayTone" || param == "studioDelaySpread" || param == "studioDelayMod" || param == "studioDelayDensity" || param == "studioDelayDucking" || param == "studioDelayModRate" || param == "studioDelayEqLow" || param == "studioDelayDiffSize" || param == "studioDelayColorDrive" || param == "studioDelayColorAge" || param == "studioDelayStyle" || param == "studioDelayTapA" || param == "studioDelayTapB" || param == "studioDelayTapC" || param == "studioDelayTapD" || param == "studioDelayWidth" || param == "studioDelayAir" || param == "overdriveMode" || param == "overdriveDrive" || param == "overdriveTone" || param == "overdriveLevel" || param == "retroReverbMode" || param == "retroReverbDecay" || param == "retroReverbPre" || param == "retroReverbDiffusion" || param == "retroReverbCrossover" || param == "retroReverbTreble" || param == "retroReverbMid" || param == "retroReverbBass" || param == "retroReverbModRate" || param == "retroReverbModDepth" || param == "retroReverbDirt" || param == "retroReverbWidth" || param == "retroReverbAlt" || param == "studioCompressorMode" || param == "studioCompressorThreshold" || param == "studioCompressorRatio" || param == "studioCompressorAttack" || param == "studioCompressorRelease" || param == "studioCompressorMakeup" || param == "studioCompressorMix" || param == "studioCompressorKnee" || param == "studioCompressorDrive" || param == "studioCompressorSag" || param == "studioCompressorZeroLatency" || param == "studioCompressorScHp" || param == "studioCompressorEqLowFreq" || param == "studioCompressorEqLowGain" || param == "studioCompressorEqMidFreq" || param == "studioCompressorEqMidGain" || param == "studioCompressorEqMidQ" || param == "studioCompressorEqHighFreq" || param == "studioCompressorEqHighGain" || param == "studioCompressorHighQuality" || param == "studioCompressorLatencyMode" || param == "studioReverbMode" || param == "studioReverbDecay" || param == "studioReverbPre" || param == "studioReverbSize" || param == "studioReverbDiffusion" || param == "studioReverbLoCut" || param == "studioReverbHiCut" || param == "studioReverbTone" || param == "studioReverbWidth" || param == "studioReverbModRate" || param == "studioReverbModDepth" || param == "studioReverbDuck" || param == "studioReverbSpace" || param == "bbdDelayMode" || param == "bbdDelayTime" || param == "bbdDelayFeedback" || param == "bbdDelayTone" || param == "bbdDelayModRate" || param == "bbdDelayModDepth" || param == "bbdDelayWidth" || param == "bbdDelayGrain" || param == "bbdDelayDirt" || param == "bbdDelayTime2" || param == "bbdDelayTime3" || param == "bbdDelayLevel2" || param == "bbdDelayLevel3" || param == "bbdDelayTap2" || param == "bbdDelayTap3" || param == "bbdDelayTap1" || param == "tapeEchoHead1" || param == "tapeEchoHead2" || param == "tapeEchoHead3" || param == "tapeEchoRev" || param == "tapeEchoRate" || param == "tapeEchoIntensity" || param == "tapeEchoInput" || param == "tapeEchoRecord" || param == "tapeEchoAge" || param == "tapeEchoNoise" || param == "tapeEchoHum" || param == "tapeEchoWow" || param == "tapeEchoBass" || param == "tapeEchoTreble" || param == "tapeEchoEchoLevel" || param == "tapeEchoReverbLevel" || param == "tapeEchoSpring" || param == "tapeEchoSync" || param == "tapeEchoEchoPan" || param == "tapeEchoReverbPan" || param == "tapeEchoDwell" || param == "tapeEchoSpringSize" || param == "tapeEchoSpringDecay" || param == "tapeEchoSpringDark" || param == "tapeEchoSpringDiffuse" || param == "tapeEchoWidth" || param == "tapeEchoDetune" || param == "tapeEchoMode" || param == "tapeEchoPingPong" || param == "studioChorusMode" || param == "studioChorusRate" || param == "studioChorusDepth" || param == "studioChorusOffset" || param == "studioChorusWidth" || param == "studioChorusColor" || param == "studioChorusTone" || param == "studioChorusInput" || param == "studioChorusOutput" || param == "studioChorusPan" || param == "studioChorusDelay" || param == "studioChorusHpf" || param == "juneChorusC1Enable" || param == "juneChorusC2Enable" || param == "juneChorusC1Rate" || param == "juneChorusC2Rate" || param == "juneChorusC1Level" || param == "juneChorusC2Level" || param == "juneChorusDepth" || param == "juneChorusC1Time" || param == "juneChorusC2Time" || param == "juneChorusC1Tone" || param == "juneChorusC2Tone" || param == "juneChorusFeedback" || param == "juneChorusWidth" || param == "juneChorusMode" || param == "bbdChorusMix" || param == "bbdChorusDelay" || param == "bbdChorusRegen" || param == "bbdChorusStages" || param == "bbdChorusWave" || param == "bbdChorusSlowRate" || param == "bbdChorusFastRate" || param == "bbdChorusDepth" || param == "bbdChorusDetune" || param == "bbdChorusAA" || param == "bbdChorusLpfFreq" || param == "bbdChorusLpfQ" || param == "bbdChorusWidth" || param == "bbdChorusClarity" || param == "bbdChorusClean" || param == "bbdChorusMode" || param == "c1ChorusLevel" || param == "c1ChorusMode" || param == "c1ChorusIntensity" || param == "c1ChorusVibDepth" || param == "c1ChorusVibRate" || param == "c1ChorusStereoSpread" || param == "stress8InputGain" || param == "stress8InputTrim" || param == "stress8Threshold" || param == "stress8Attack" || param == "stress8Release" || param == "stress8Ratio" || param == "stress8DetectorMode" || param == "stress8AudioMode" || param == "stress8DynamicsMode" || param == "stress8Hpf" || param == "stress8OutputGain" || param == "stress8EqLowGain" || param == "stress8EqLowFreq" || param == "stress8EqMidGain" || param == "stress8EqMidFreq" || param == "stress8EqMidQ" || param == "stress8EqHighGain" || param == "stress8EqHighFreq" || param == "stress8StereoLink" || param == "ampSpringDrive" || param == "ampSpringHpf" || param == "ampSpringLpf" || param == "ampSpringPreampType" || param == "ampSpringPredelay" || param == "ampSpringTension" || param == "ampSpringDecay" || param == "ampSpringExcitation" || param == "ampSpringWidth" || param == "ampSpringDucking" || param == "ampSpringMid" || param == "ampSpringPresence" || param == "ampSpringVolume" || param == "ampSpringModel" || param == "ampSpringMixMode" || param == "ampSpringModRate" || param == "ampSpringModDepth" || param == "epTapeDelay" || param == "epTapeSustain" || param == "epTapeRecord" || param == "epTapeVolume" || param == "epTapeBass" || param == "epTapeTreble" || param == "epTapeVarispeed" || param == "epTapeNoise" || param == "epTapeDucking" || param == "epTapeAge" || param == "epTapeInGain" || param == "epTapeOutGain" || param == "epTapeMix" || param == "epTapeMode" || param == "epTapePreampType" || param == "epTapeMid" || param == "epTapeWow" || param == "epTapeFlutter" || param == "epTapeHead1" || param == "epTapeHead2" || param == "epTapeHead3" || param == "rackDelayTime" || param == "rackDelayLevel1" || param == "rackDelayFeedback" || param == "rackDelayDrive" || param == "rackDelayHigh" || param == "rackDelayDark" || param == "rackDelayBits" || param == "rackDelayWidth" || param == "rackDelayTime2" || param == "rackDelayLevel2" || param == "rackDelayTap1" || param == "rackDelayTap2" || param == "rackDelayTime3" || param == "rackDelayLevel3" || param == "rackDelayTap3" || param == "rackDelayTime2x" || param == "rackDelayRate48" || param == "rackDelayModRate" || param == "rackDelayModDepth" || param == "rackDelayNoise" || param == "rackDelayVint" || param == "rackDelayMode" || param == "rackDelayPingPong" || param == "rackReverbMode" || param == "rackReverbDecay" || param == "rackReverbDamp" || param == "rackReverbPre" || param == "rackReverbDiffuse" || param == "rackReverbEarly" || param == "rackReverbLate" || param == "rackReverbSize" || param == "rackReverbBits" || param == "rackReverbNoise" || param == "rackReverbDark" || param == "rackReverbHp" || param == "rackReverbDrive" || param == "rackReverbWidth" || param == "rackReverbRate48" || param == "rackReverbModRate" || param == "rackReverbModDepth" || param == "rackReverbVint" || param == "rackReverbFreeze" || param == "springSize" || param == "springResonance" || param == "springDamping" || param == "springCoupling" || param == "springSpread" || param == "springPitch" || param == "springCoils" || param == "springStages" || param == "springModRate" || param == "springModDepth" || param == "springWidth" || param == "springReverbMode" || param == "oceanSize" || param == "oceanFeedback" || param == "oceanDamping" || param == "oceanLoCut" || param == "oceanPreDiffuse" || param == "oceanTankDiffuse" || param == "oceanModRate" || param == "oceanModDepth" || param == "oceanSpread" || param == "oceanBloom" || param == "oceanReverbMode" || param == "fetRatio" || param == "fetThreshold" || param == "fetAttack" || param == "fetRelease" || param == "fetSag" || param == "fetScHp" || param == "fetScLp" || param == "fetBody" || param == "fetMid" || param == "fetPresence" || param == "fetSat" || param == "fetDetect" || param == "fetMode" || param == "fetPreset" || param == "tremoloRateHz" || param == "imperatorDrive" || param == "imperatorTone" || param == "imperatorPresence" || param == "imperatorVolume" || param == "imperatorClipMode" || param == "imperatorSupply" || param == "timotheosDrive" || param == "timotheosBass" || param == "timotheosTone" || param == "timotheosLevel" || param == "timotheosClip" || param == "timotheosSupply" || param == "echoBoostVolume" || param == "echoBoostMode" || param == "echoBoostInputTrim" || param == "echoBoostOutputTrim" || param == "echoBoostTrimLink" || param == "echoBoostOutputLoad" ||
                             param == "tremoloDepth" || param == "tremoloTone" ||
                             param == "tremoloSpread" || param == "tremoloWave" ||
                             param == "ampTremoloStyle" || param == "ampTremoloRateHz" ||
                             param == "ampTremoloDepth" || param == "ampTremoloGainDb" ||
                             param == "waveLevel" || param == "waveShape" || param == "waveMode" || param == "waveBurstRate" || param == "waveBurstMs" ||
                             param == "volume" ||
                             param == "compRatio" || param == "compAttackMs" ||
                             param == "compReleaseMs" || param == "compToneDb" ||
                             param == "compScHpHz" || param == "compThresholdDb" || param == "compMode" || param == "compType" || param == "compMbc" || param == "compClip" || param == "compKnee" || param == "reverbDecayMs" || param == "reverbPreMs" || param == "reverbDry" || param == "reverbTone" || param == "reverbSize" || param == "reverbWidth" || param == "reverbMode" || param == "reverbType0" || param == "reverbType1" || param == "reverbType2" || param == "reverbType3" || param == "reverbType4" || param == "reverbType5" || param == "reverbDensity" || param == "reverbMod" || param == "reverbSharedMod" || param == "reverbWave" || param == "reverbSprings" || param == "reverbSag" || param == "reverbBright" || param == "reverbBloom" || param == "reverbEarly" || param == "reverbAir" || param == "reverbVolley" || param == "reverbBass" || param == "reverbBuild" || param == "reverbSpace" || param == "reverbLoCut" || param == "convGain" || param == "convDry" || param == "convWidth" || param == "convStartS" || param == "convEndS" || param == "convPitch" || param == "convPreMs" || param == "convFadeIn" || param == "convFadeOut" || param == "convInCurve" || param == "convOutCurve" || param == "convMod" || param == "cabBlend" || param == "cabLevelA" || param == "cabLevelB" || param == "cabPhaseTimeA" || param == "cabPhaseTimeB" || param == "cabAutoAlign" || param == "cabPanA" || param == "cabPanB" || param == "cabSmoothA" || param == "cabSmoothB" || param == "cabLpA" || param == "cabLpB" || param == "cabHpA" || param == "cabHpB" || param == "cabLowA" || param == "cabLowB" || param == "cabMidA" || param == "cabMidB" || param == "cabHighA" || param == "cabHighB" || param == "cabPunchA" || param == "cabPunchB" ||
                             param == "uniModSpeed" || param == "uniModIntensity" || param == "uniModSwirl" ||
                             param == "uniModDrive" || param == "uniModMatch" || param == "uniModTone" ||
                             param == "uniModFeedback" || param == "uniModSpread" || param == "uniModWidth" ||
                              param == "vibratoRate" || param == "vibratoDepth" ||
                              param == "vibratoTime" || param == "vibratoSpread" ||
                              param == "vibratoTone" || param == "vibratoFeedback" ||
                              param == "vibratoMode" ||
                              param == "phaserRate" || param == "phaserDepth" ||
                              param == "phaserFeedback" || param == "phaserTone" ||
                              param == "phaserMode" ||
                              param == "autowahSensitivity" ||
                              param == "autowahAttack" ||
                              param == "autowahRelease" ||
                              param == "autowahMinFreq" ||
                              param == "autowahMaxFreq" ||
                              param == "autowahResonance" ||
                              param == "autowahMode" ||
                              param == "autowahDirection" ||
                             param == "uniModMode" || param == "uniModSpeedDiv2" ||
                             param == "uniModBig";
  const bool isContinuous = param == "inputGain" || param == "outputGain" || param == "mix" ||
                            isEffectParam ||
                            param == "ampToneStackBass" || param == "ampToneStackMid" ||
                            param == "ampToneStackTreb" || param == "ampGraphicEqB0" ||
                            param == "ampGraphicEqB1" || param == "ampGraphicEqB2" ||
                            param == "ampGraphicEqB3" || param == "ampGraphicEqB4" ||
                            param == "ampGraphicEqLoCut" || param == "ampGraphicEqHiCut" ||
                            param == "ampPresence" || param == "ampDensity" ||
                            param == "ampEnhancerDryWet" || param == "ampEnhancerThickness" ||
                            param == "ampEnhancerBody" || param == "ampEnhancerBrilliance";
  // Mode/type selects are one-shot menu picks, not knob drags — they resync
  // immediately (the mode text must follow the sound, not the gesture-settle
  // window), and each pick is its own undo step.
  const bool isDiscreteEffect = param == "delayMode" || param == "studioDelayMode" || param == "overdriveMode" || param == "retroReverbMode" || param == "retroReverbAlt" || param == "studioCompressorMode" || param == "studioCompressorZeroLatency" || param == "studioCompressorHighQuality" || param == "studioCompressorLatencyMode" || param == "studioReverbMode" || param == "studioReverbSpace" || param == "studioChorusMode" || param == "bbdDelayMode" || param == "bbdDelayTap2" || param == "bbdDelayTap3" || param == "bbdDelayTap1" || param == "springReverbMode" || param == "oceanReverbMode" || param == "tapeEchoHead1" || param == "tapeEchoHead2" || param == "tapeEchoHead3" || param == "tapeEchoRev" || param == "tapeEchoRecord" || param == "tapeEchoAge" || param == "tapeEchoSync" || param == "tapeEchoHum" || param == "tapeEchoSpring" || param == "tapeEchoMode" || param == "tapeEchoPingPong" || param == "juneChorusC1Enable" || param == "juneChorusC2Enable" || param == "juneChorusMode" || param == "bbdChorusMode" || param == "c1ChorusMode" || param == "stress8Ratio" || param == "stress8DetectorMode" || param == "stress8AudioMode" || param == "stress8DynamicsMode" || param == "ampSpringPreampType" || param == "ampSpringModel" || param == "ampSpringMixMode" || param == "epTapeMode" || param == "epTapePreampType" || param == "epTapeHead1" || param == "epTapeHead2" || param == "epTapeHead3" || param == "bbdChorusStages" || param == "bbdChorusWave" || param == "rackDelayTap1" || param == "rackDelayTap2" || param == "rackDelayTap3" || param == "rackDelayTime2x" || param == "rackDelayRate48" || param == "rackDelayVint" || param == "rackDelayMode" || param == "rackDelayPingPong" || param == "rackReverbMode" || param == "rackReverbVint" || param == "rackReverbFreeze" || param == "uniModMode" || param == "uniModSpeedDiv2" || param == "uniModBig" || param == "vibratoMode" || param == "phaserMode" || param == "autowahMode" || param == "autowahDirection" || param == "imperatorClipMode" || param == "imperatorSupply" || param == "timotheosClip" || param == "timotheosSupply" || param == "echoBoostMode" || param == "echoBoostTrimLink" || param == "echoBoostOutputLoad" || param == "compMode" || param == "fetMode" || param == "fetPreset" ||
                                param == "reverbMode" || param == "reverbType0" ||
                                param == "reverbType1" || param == "reverbType2" ||
                                param == "reverbType3" || param == "reverbType4" ||
                                param == "reverbType5" ||
                                param == "ampFilterMode" || param == "ampToneStackStyle" ||
                                param == "ampToneStackPre" || param == "ampToneStackEnabled" ||
                                param == "ampToneStackStatic" ||
                                param == "ampGraphicEqOn";
  const bool isKnown = isContinuous || param == "enabled" || param == "normalize" ||
                       param.startsWith("amp");
  if (!isKnown) {
    DBG("setBlockParam: unknown param: " << param);
    return false;
  }

  // Continuous params coalesce a whole knob drag into one undo step.
  pushChainHistory(isContinuous && !isDiscreteEffect ? "param:" + juce::String(blockId) + ":" + param
                                                     : juce::String());

  if (param == "enabled") {
    block->enabled = value > 0.5;
    // Q-F1: updateLatency's NAM baked-latency sum filters on `enabled`, so
    // a power toggle moves the host-PDC report. Wake the message thread to
    // re-run it (idempotent; handleAsyncUpdate re-reads state under
    // chainMutex). MIDI stomps route through here too, so this one wake
    // covers both toggle paths.
    triggerAsyncUpdate();
  } else if (param == "normalize") {
    block->normalizeEnabled = value > 0.5;
  } else if (param == "inputGain") {
    block->inputGainNormalized = juce::jlimit(0.0f, 1.0f, static_cast<float>(value));
  } else if (param == "outputGain") {
    block->outputGainNormalized = juce::jlimit(0.0f, 1.0f, static_cast<float>(value));
  } else if (param == "mix") {
    block->mixNormalized = juce::jlimit(0.0f, 1.0f, static_cast<float>(value));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampFilterMode") {
    block->ampFilter.setMode(static_cast<AmpHeadInputFilter::Mode>(
        juce::jlimit(0, 2, static_cast<int>(value))));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampToneStackStyle") {
    block->ampToneStack.setStyle(
        juce::jlimit(0, AmpHeadToneStack::kNumStyles - 1, static_cast<int>(value)));
    block->ampPowerTone.setCircuit(
        AmpHeadToneStack::toneStack(block->ampToneStack.getStyle()).id);
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampToneStackPre") {
    block->ampToneStack.setPre(value > 0.5);
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampToneStackStatic") {
    block->ampToneStack.setStaticVoicing(value > 0.5);
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampToneStackEnabled") {
    block->ampToneStack.setEnabled(value > 0.5);
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampGraphicEqOn") {
    block->ampGraphicEq.setEnabled(value > 0.5);
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampToneStackBass") {
    block->ampToneStack.setBandGain(0, juce::jlimit(0.0f, 10.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampToneStackMid") {
    block->ampToneStack.setBandGain(1, juce::jlimit(0.0f, 10.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampToneStackTreb") {
    block->ampToneStack.setBandGain(2, juce::jlimit(0.0f, 10.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param.startsWith("ampGraphicEqB")) {
    const int band = (param == "ampGraphicEqB0") ? 0 :
                     (param == "ampGraphicEqB1") ? 1 :
                     (param == "ampGraphicEqB2") ? 2 :
                     (param == "ampGraphicEqB3") ? 3 : 4;
    block->ampGraphicEq.setBandGain(band,
                                    juce::jlimit(-10.0f, 10.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampGraphicEqLoCut") {
    // Deadzone 0..2% -> Off; active 2..100% -> 20..300 Hz log (user m02417).
    const double v = static_cast<double>(juce::jlimit(0.0, 1.0, value));
    block->ampGraphicEq.setLowCutoffHz(
        static_cast<float>(v <= 0.02 ? 0.0
                                     : 20.0 * std::pow(15.0, (v - 0.02) / 0.98)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampGraphicEqHiCut") {
    // Active 0..98% -> 2k..20k Hz log (clockwise = brighter); deadzone
    // 98..100% -> Off (user m02417).
    const double v = static_cast<double>(juce::jlimit(0.0, 1.0, value));
    block->ampGraphicEq.setHighCutoffHz(
        static_cast<float>(v >= 0.98 ? 0.0 : 2000.0 * std::pow(10.0, v / 0.98)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampPresence") {
    block->ampPowerTone.setPresence(juce::jlimit(0.0f, 10.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampDensity") {
    block->ampPowerTone.setDensity(juce::jlimit(0.0f, 10.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampEnhancerDryWet") {
    block->ampEnhancer.setDryWet(juce::jlimit(0.0f, 1.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampEnhancerThickness") {
    block->ampEnhancer.setThickness(juce::jlimit(0.0f, 1.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampEnhancerBody") {
    block->ampEnhancer.setBody(juce::jlimit(0.0f, 1.0f, static_cast<float>(value)));
  } else if (block->type == ChainBlockType::NAM_AMP && param == "ampEnhancerBrilliance") {
    block->ampEnhancer.setBrilliance(juce::jlimit(0.0f, 1.0f, static_cast<float>(value)));
  } else if (param == "delayTimeMs") {
    block->delayTimeMs =
        juce::jlimit(Delay::kMinTimeMs, Delay::kKnobMaxTimeMs, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delayFeedback") {
    block->delayFeedback =
        juce::jlimit(Delay::kMinFeedback, Delay::kMaxFeedback, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delayDamping") {
    block->delayDamping =
        juce::jlimit(Delay::kMinDamping, Delay::kMaxDamping, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delaySpread") {
    block->delaySpread =
        juce::jlimit(Delay::kMinSpread, Delay::kMaxSpread, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delayBpm") {
    block->delayBpm = juce::jlimit(Delay::kMinBpm, Delay::kMaxBpm, value);
    if (block->delaySynced)
      block->delayTimeMs = Delay::noteDurationMs(block->delayBpm, block->delaySubdivision);
    block->delay.setParams(block->delayParams());
  } else if (param == "delaySubdivision") {
    block->delaySubdivision = juce::jlimit(0, Delay::kNumSubdivisions - 1, (int)value);
    if (block->delaySynced)
      block->delayTimeMs = Delay::noteDurationMs(block->delayBpm, block->delaySubdivision);
    block->delay.setParams(block->delayParams());
  } else if (param == "delaySynced") {
    block->delaySynced = value > 0.5;
    block->delay.setParams(block->delayParams());
  } else if (param == "delayMode") {
    block->delayMode = static_cast<int>(juce::jlimit(0, Delay::kNumModes - 1, (int)value));
    block->delay.setParams(block->delayParams());
  } else if (param == "delayPing") {
    block->delayPing = juce::jlimit(Delay::kMinSig, Delay::kMaxSig, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delayHeads") {
    block->delayHeads = juce::jlimit(Delay::kMinSig, Delay::kMaxSig, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delayChip") {
    block->delayChip = juce::jlimit(Delay::kMinSig, Delay::kMaxSig, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delayMod") {
    block->delayMod = juce::jlimit(Delay::kMinSig, Delay::kMaxSig, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delayMmRateHz") {
    block->delayMmRateHz = juce::jlimit(Delay::kRateMinHz, Delay::kRateMaxHz, value);
    block->delay.setParams(block->delayParams());  // live: the MemGuy knob must reach the engine now, not on the next mode trip
  } else if (param == "delayMagRateHz") {
    block->delayMagRateHz = juce::jlimit(Delay::kRateMinHz, Delay::kRateMaxHz, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "delayRateHz") {
    block->delayRateHz =
        juce::jlimit(Delay::kRateMinHz, Delay::kRateMaxHz, value);
    block->delay.setParams(block->delayParams());
  } else if (param == "studioDelayMode") {
    block->studioDelayMode = juce::jlimit(0, StudioDelay::kNumModes - 1, (int)value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayTimeMs") {
    block->studioDelayTimeMs =
        juce::jlimit(StudioDelay::kMinTimeMs, StudioDelay::kMaxTimeMs, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayFeedback") {
    block->studioDelayFeedback =
        juce::jlimit(StudioDelay::kMinFeedback, StudioDelay::kMaxFeedback, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayTone") {
    block->studioDelayTone =
        juce::jlimit(StudioDelay::kMinTone, StudioDelay::kMaxTone, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelaySpread") {
    block->studioDelaySpread =
        juce::jlimit(StudioDelay::kMinSpread, StudioDelay::kMaxSpread, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayMod") {
    block->studioDelayMod =
        juce::jlimit(StudioDelay::kMinMod, StudioDelay::kMaxMod, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayDensity") {
    block->studioDelayDensity =
        juce::jlimit(StudioDelay::kMinDensity, StudioDelay::kMaxDensity, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayDucking") {
    block->studioDelayDucking =
        juce::jlimit(StudioDelay::kMinDucking, StudioDelay::kMaxDucking, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayEqLow") {
    block->studioDelayEqLow = juce::jlimit(0.0, 1.0, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayDiffSize") {
    block->studioDelayDiffSize = juce::jlimit(0.0, 1.0, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayColorDrive") {
    block->studioDelayColorDrive = juce::jlimit(0.0, 1.0, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayColorAge") {
    block->studioDelayColorAge = juce::jlimit(0.0, 1.0, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayStyle") {
    // 5-detent scale (KnobScale.h studioDelayStyle) stores the 0..4 int directly;
    // the value here is the raw stored value (0..4), not a 0..1 knob pos.
    block->studioDelayStyle = juce::jlimit(0, StudioDelay::kNumStyles - 1, (int)(value + 0.5));
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayTapA") {
    block->studioDelayTapA = value >= 0.5;
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayTapB") {
    block->studioDelayTapB = value >= 0.5;
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayTapC") {
    block->studioDelayTapC = value >= 0.5;
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayTapD") {
    block->studioDelayTapD = value >= 0.5;
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayWidth") {
    block->studioDelayWidth = juce::jlimit(0.0, 1.0, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayAir") {
    block->studioDelayAir = juce::jlimit(0.0, 1.0, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "studioDelayModRate") {
    block->studioDelayModRate =
        juce::jlimit(0.0, 1.0, value);
    block->studioDelay.setParams(block->studioDelayParams());
  } else if (param == "overdriveMode") {
    block->overdriveMode = juce::jlimit(0, Overdrive::kNumModes - 1, (int)value);
    block->overdrive.setParams(block->overdriveParams());
  } else if (param == "overdriveDrive") {
    block->overdriveDrive = juce::jlimit(0.0, 1.0, value);
    block->overdrive.setParams(block->overdriveParams());
  } else if (param == "overdriveTone") {
    block->overdriveTone = juce::jlimit(0.0, 1.0, value);
    block->overdrive.setParams(block->overdriveParams());
  } else if (param == "overdriveLevel") {
    block->overdriveLevel = juce::jlimit(0.0, 1.0, value);
    block->overdrive.setParams(block->overdriveParams());
  } else if (param == "retroReverbMode") {
    block->retroReverbMode = juce::jlimit(0, RetroReverb::kNumModes - 1, (int)value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbDecay") {
    block->retroReverbDecay = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbPre") {
    block->retroReverbPre = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbDiffusion") {
    block->retroReverbDiffusion = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbCrossover") {
    block->retroReverbCrossover = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbTreble") {
    block->retroReverbTreble = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbMid") {
    block->retroReverbMid = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbBass") {
    block->retroReverbBass = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbModRate") {
    block->retroReverbModRate = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbModDepth") {
    block->retroReverbModDepth = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbDirt") {
    block->retroReverbDirt = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbWidth") {
    block->retroReverbWidth = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "retroReverbAlt") {
    block->retroReverbAlt = juce::jlimit(0.0, 1.0, value);
    block->retroReverb.setParams(block->retroReverbParams());
  } else if (param == "studioCompressorMode") {
    const int scMode =
        juce::jlimit(0, StudioCompressor::kNumModes - 1, (int)value);
    if (scMode != block->studioCompressorMode) {
      // A mode change resets the character-specific voicing to that mode's
      // factory defaults (OPTO's additive ratio/attack/release -> the right
      // end 1.0 = original; FET BLUE -> its -10 dB threshold). Not done on
      // restore — that path sets the block fields directly from saved state.
      const StudioCompressor::Params d = StudioCompressor::defaultsForMode(scMode);
      block->studioCompressorThreshold = d.threshold;
      block->studioCompressorRatio = d.ratio;
      block->studioCompressorAttack = d.attack;
      block->studioCompressorRelease = d.release;
    }
    block->studioCompressorMode = scMode;
    block->studioCompressor.setParams(block->studioCompressorParams());
    // With High Quality on, the per-mode base latency differs (OPTO 73 vs 67
    // chain samples), so a mode switch can move the reported PDC latency:
    // re-report it now (the same wake the HQ toggle branch below uses)
    // instead of leaving setLatencySamples() on the previous mode's number
    // until an unrelated async event. Idempotent per updateLatency's
    // contract; with HQ off every mode reports exactly 0, so the default
    // path is unaffected.
    triggerAsyncUpdate();
  } else if (param == "studioCompressorThreshold") {
    block->studioCompressorThreshold = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorRatio") {
    block->studioCompressorRatio = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorAttack") {
    block->studioCompressorAttack = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorRelease") {
    block->studioCompressorRelease = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorMakeup") {
    block->studioCompressorMakeup = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorMix") {
    block->studioCompressorMix = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorKnee") {
    block->studioCompressorKnee = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorDrive") {
    block->studioCompressorDrive = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorSag") {
    block->studioCompressorSag = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorZeroLatency") {
    // 0/1 toggle (1.0 = the engine's latency pad is OFF, the default).
    block->studioCompressorZeroLatency = value > 0.5 ? 1.0 : 0.0;
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorScHp") {
    block->studioCompressorScHp = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorEqLowFreq") {
    block->studioCompressorEqLowFreq = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorEqLowGain") {
    block->studioCompressorEqLowGain = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorEqMidFreq") {
    block->studioCompressorEqMidFreq = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorEqMidGain") {
    block->studioCompressorEqMidGain = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorEqMidQ") {
    block->studioCompressorEqMidQ = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorEqHighFreq") {
    block->studioCompressorEqHighFreq = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorEqHighGain") {
    block->studioCompressorEqHighGain = juce::jlimit(0.0, 1.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
  } else if (param == "studioCompressorHighQuality") {
    // LEGACY 0/1 toggle: superseded by studioCompressorLatencyMode; kept as a
    // tolerated no-op so an old host automation of the retired param stays
    // inert instead of erroring.
    block->studioCompressorHighQuality = value > 0.5 ? 1.0 : 0.0;
  } else if (param == "studioCompressorLatencyMode") {
    // Three-way latency-mode cycle (0 = None, 1 = Stan (default), 2 = HQ). The
    // engine's latency mode moves with it, and the move retires/restores real
    // latency: re-report it to the host PDC now (the same wake the power
    // toggle uses) instead of waiting for the next unrelated change
    // (setBlockParam("enabled") etc.).
    block->studioCompressorLatencyMode = juce::jlimit(0.0, 2.0, value);
    block->studioCompressor.setParams(block->studioCompressorParams());
    triggerAsyncUpdate();
  } else if (param == "studioReverbMode") {
    block->studioReverbMode = juce::jlimit(0, StudioReverb::kNumModes - 1, (int)value);
    // A voice change re-seeds the mod knobs to the new voice's built-in mod
    // (its factory row's mod_rate/mod_depth through the ported 0..1 knob
    // math). Subsequent knob writes are not overridden — only mode changes
    // and state restores re-seed (same helper, see applyBlockSettings).
    block->studioReverbSeedVoiceMod();
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbDecay") {
    block->studioReverbDecay = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbPre") {
    block->studioReverbPre = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbSize") {
    block->studioReverbSize = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbDiffusion") {
    block->studioReverbDiffusion = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbLoCut") {
    block->studioReverbLoCut = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbHiCut") {
    block->studioReverbHiCut = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbTone") {
    block->studioReverbTone = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbWidth") {
    block->studioReverbWidth = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbModRate") {
    block->studioReverbModRate = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbModDepth") {
    block->studioReverbModDepth = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbDuck") {
    block->studioReverbDuck = juce::jlimit(0.0, 1.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "studioReverbSpace") {
    block->studioReverbSpace = juce::jlimit(0.0, 2.0, value);
    block->studioReverb.setParams(block->studioReverbParams());
  } else if (param == "bbdDelayMode") {
    // The mode wave (2026-12): clamp to the enum range (the save contract),
    // then MIRROR the mode's ENTRY seed onto the block fields ONLY on an
    // actual live transition (the engine's latch edge), so the knob positions
    // and the serialized state show what the DSP runs -- BbdDelay::
    // applyEntrySeed is the single source of truth (the tapeEchoMode setter
    // pattern). Restore paths go through setParamsFromState, which never
    // fires the seed.
    const int newMode = juce::jlimit(0, BbdDelay::kNumModes - 1, (int)value);
    const bool intoMode = (newMode != block->bbdDelayMode);
    block->bbdDelayMode = newMode;
    if (intoMode) {
      BbdDelay::Params seeded = block->bbdDelayParams();
      BbdDelay::applyEntrySeed(seeded, newMode);
      block->bbdDelayTime = seeded.time;
      block->bbdDelayFeedback = seeded.feedback;
      block->bbdDelayTone = seeded.tone;
      block->bbdDelayModRate = seeded.modRate;
      block->bbdDelayModDepth = seeded.modDepth;
      block->bbdDelayWidth = seeded.width;
      block->bbdDelayGrain = seeded.grain;
      block->bbdDelayDirt = seeded.dirt;
      block->bbdDelayTime2 = seeded.time2;
      block->bbdDelayTime3 = seeded.time3;
      block->bbdDelayLevel2 = seeded.level2;
      block->bbdDelayLevel3 = seeded.level3;
      block->bbdDelayTap2 = seeded.tap2;
      block->bbdDelayTap3 = seeded.tap3;
      block->bbdDelayTap1 = seeded.tap1;
    }
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayTime") {
    block->bbdDelayTime = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayFeedback") {
    block->bbdDelayFeedback = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayTone") {
    block->bbdDelayTone = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayModRate") {
    block->bbdDelayModRate = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayModDepth") {
    block->bbdDelayModDepth = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayWidth") {
    block->bbdDelayWidth = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayGrain") {
    block->bbdDelayGrain = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayDirt") {
    block->bbdDelayDirt = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayTime2") {
    block->bbdDelayTime2 = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayTime3") {
    block->bbdDelayTime3 = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayLevel2") {
    block->bbdDelayLevel2 = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayLevel3") {
    block->bbdDelayLevel3 = juce::jlimit(0.0, 1.0, value);
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayTap2") {
    // 0/1 toggle (the rackDelayTap2 law): snap, the engine glides the gain.
    block->bbdDelayTap2 = (value >= 0.5) ? 1.0 : 0.0;
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayTap3") {
    block->bbdDelayTap3 = (value >= 0.5) ? 1.0 : 0.0;
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "bbdDelayTap1") {
    // 0/1 toggle for the MAIN read (default ON): snap, the engine glides the
    // gate; feedback recirculation is unaffected by the gate.
    block->bbdDelayTap1 = (value >= 0.5) ? 1.0 : 0.0;
    block->bbdDelay.setParams(block->bbdDelayParams());
  } else if (param == "tapeEchoHead1") {
    block->tapeEchoHead1 = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoHead2") {
    block->tapeEchoHead2 = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoHead3") {
    block->tapeEchoHead3 = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoRev") {
    block->tapeEchoRev = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoRate") {
    block->tapeEchoRate = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoIntensity") {
    block->tapeEchoIntensity = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoInput") {
    block->tapeEchoInput = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoRecord") {
    block->tapeEchoRecord = value >= 0.5 ? 1.0 : 0.0;
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoAge") {
    block->tapeEchoAge = juce::jlimit(0.0, 2.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoNoise") {
    block->tapeEchoNoise = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoHum") {
    block->tapeEchoHum = value >= 0.5 ? 1.0 : 0.0;
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoWow") {
    block->tapeEchoWow = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoBass") {
    block->tapeEchoBass = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoTreble") {
    block->tapeEchoTreble = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoEchoLevel") {
    block->tapeEchoEchoLevel = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoReverbLevel") {
    block->tapeEchoReverbLevel = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoSpring") {
    block->tapeEchoSpring = value >= 0.5 ? 1.0 : 0.0;
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoSync") {
    block->tapeEchoSync = value >= 0.5 ? 1.0 : 0.0;
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoEchoPan") {
    block->tapeEchoEchoPan = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoReverbPan") {
    block->tapeEchoReverbPan = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoDwell") {
    block->tapeEchoDwell = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoSpringSize") {
    block->tapeEchoSpringSize = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoSpringDecay") {
    block->tapeEchoSpringDecay = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoSpringDark") {
    block->tapeEchoSpringDark = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoSpringDiffuse") {
    block->tapeEchoSpringDiffuse = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoWidth") {
    block->tapeEchoWidth = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoDetune") {
    block->tapeEchoDetune = juce::jlimit(0.0, 1.0, value);
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoMode") {
    // The mode wave (2026-12): clamp to the enum range (the save contract),
    // then MIRROR the mode's ENTRY fidelity seed onto the block fields ONLY
    // on an actual live transition (the engine's latch edge), so the knob
    // positions and the serialized state show what the DSP runs --
    // TapeEcho::applyEntrySeed is the single source of truth (the engine's
    // own setParams fires the same table on its modeChanged edge). Restore
    // paths go through setParamsFromState, which never fires the seed.
    const int newMode = juce::jlimit(0, TapeEcho::kNumModes - 1, (int)value);
    const bool intoMode = (newMode != block->tapeEchoMode);
    block->tapeEchoMode = newMode;
    if (intoMode) {
      // Mirror the seeded entry set onto the block fields (unseeded fields
      // round-trip unchanged); the engine's own setParams below fires the
      // identical table on its edge, so DSP and knobs cannot diverge.
      TapeEcho::Params seeded = block->tapeEchoParams();
      TapeEcho::applyEntrySeed(seeded, newMode);
      block->tapeEchoHead1 = seeded.head1;
      block->tapeEchoHead2 = seeded.head2;
      block->tapeEchoHead3 = seeded.head3;
      block->tapeEchoRev = seeded.rev;
      block->tapeEchoRate = seeded.rate;
      block->tapeEchoIntensity = seeded.intensity;
      block->tapeEchoInput = seeded.input;
      block->tapeEchoRecord = seeded.record;
      block->tapeEchoAge = seeded.age;
      block->tapeEchoNoise = seeded.noise;
      block->tapeEchoHum = seeded.hum;
      block->tapeEchoWow = seeded.wow;
      block->tapeEchoBass = seeded.bass;
      block->tapeEchoTreble = seeded.treble;
      block->tapeEchoEchoLevel = seeded.echoLevel;
      block->tapeEchoReverbLevel = seeded.reverbLevel;
      block->tapeEchoSpring = seeded.spring;
      block->tapeEchoSync = seeded.sync;
      block->tapeEchoEchoPan = seeded.echoPan;
      block->tapeEchoReverbPan = seeded.reverbPan;
      block->tapeEchoDwell = seeded.dwell;
      block->tapeEchoSpringSize = seeded.springSize;
      block->tapeEchoSpringDecay = seeded.springDecay;
      block->tapeEchoSpringDark = seeded.springDark;
      block->tapeEchoSpringDiffuse = seeded.springDiffuse;
      block->tapeEchoWidth = seeded.width;
      block->tapeEchoDetune = seeded.detune;
    }
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "tapeEchoPingPong") {
    // Ping-pong toggle (round 2, the rackDelayPingPong precedent): clamp to
    // 0/1 and push. NO entry-seed mirror -- PP is an independent toggle
    // (the engine's setParams clamps pingPong the same way).
    block->tapeEchoPingPong = (value >= 0.5) ? 1.0 : 0.0;
    block->tapeEcho.setParams(block->tapeEchoParams());
  } else if (param == "imperatorDrive") {
    block->imperatorDrive = juce::jlimit(0.0, 1.0, value);
    block->imperator.setParams(block->imperatorParams());
  } else if (param == "imperatorTone") {
    block->imperatorTone = juce::jlimit(0.0, 1.0, value);
    block->imperator.setParams(block->imperatorParams());
  } else if (param == "imperatorPresence") {
    block->imperatorPresence = juce::jlimit(0.0, 1.0, value);
    block->imperator.setParams(block->imperatorParams());
  } else if (param == "imperatorVolume") {
    block->imperatorVolume = juce::jlimit(0.0, 1.0, value);
    block->imperator.setParams(block->imperatorParams());
  } else if (param == "imperatorClipMode") {
    block->imperatorClipMode =
        juce::jlimit(0, Imperator::kNumClipModes - 1, (int)value);
    block->imperator.setParams(block->imperatorParams());
  } else if (param == "imperatorSupply") {
    block->imperatorSupply =
        juce::jlimit(0, Imperator::kNumSupplies - 1, (int)value);
    block->imperator.setParams(block->imperatorParams());
  } else if (param == "timotheosDrive") {
    block->timotheosDrive = juce::jlimit(0.0, 1.0, value);
    block->timotheos.setParams(block->timotheosParams());
  } else if (param == "timotheosBass") {
    block->timotheosBass = juce::jlimit(0.0, 1.0, value);
    block->timotheos.setParams(block->timotheosParams());
  } else if (param == "timotheosTone") {
    block->timotheosTone = juce::jlimit(0.0, 1.0, value);
    block->timotheos.setParams(block->timotheosParams());
  } else if (param == "timotheosLevel") {
    block->timotheosLevel = juce::jlimit(0.0, 1.0, value);
    block->timotheos.setParams(block->timotheosParams());
  } else if (param == "timotheosClip") {
    block->timotheosClip =
        juce::jlimit(0, Timotheos::kNumClipModes - 1, (int)value);
    block->timotheos.setParams(block->timotheosParams());
  } else if (param == "timotheosSupply") {
    block->timotheosSupply =
        juce::jlimit(0, Timotheos::kNumSupplies - 1, (int)value);
    block->timotheos.setParams(block->timotheosParams());
  } else if (param == "echoBoostVolume") {
    block->echoBoostVolume = juce::jlimit(0.0, 1.0, value);
    block->echoBoost.setParams(block->echoBoostParams());
  } else if (param == "echoBoostMode") {
    block->echoBoostMode =
        juce::jlimit(0, EchoBoost::kNumToneModes - 1, (int)value);
    block->echoBoost.setParams(block->echoBoostParams());
  } else if (param == "echoBoostInputTrim") {
    block->echoBoostInputTrim = juce::jlimit(0.0, 1.0, value);
    block->echoBoost.setParams(block->echoBoostParams());
  } else if (param == "echoBoostOutputTrim") {
    block->echoBoostOutputTrim = juce::jlimit(0.0, 1.0, value);
    block->echoBoost.setParams(block->echoBoostParams());
  } else if (param == "echoBoostTrimLink") {
    block->echoBoostTrimLink = value >= 0.5 ? 1.0 : 0.0;
    block->echoBoost.setParams(block->echoBoostParams());
  } else if (param == "echoBoostOutputLoad") {
    block->echoBoostOutputLoad =
        juce::jlimit(0, EchoBoost::kNumLoads - 1, (int)value);
    block->echoBoost.setParams(block->echoBoostParams());
  } else if (param == "studioChorusMode") {
    block->studioChorusMode = juce::jlimit(0, StudioChorus::kNumModes - 1, (int)value);
  } else if (param == "studioChorusRate") {
    block->studioChorusRate = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusDepth") {
    block->studioChorusDepth = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusOffset") {
    block->studioChorusOffset = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusWidth") {
    block->studioChorusWidth = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusColor") {
    block->studioChorusColor = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusTone") {
    block->studioChorusTone = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusInput") {
    block->studioChorusInput = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusOutput") {
    block->studioChorusOutput = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusPan") {
    block->studioChorusPan = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusDelay") {
    block->studioChorusDelay = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "studioChorusHpf") {
    block->studioChorusHpf = juce::jlimit(0.0, 1.0, value);
    block->studioChorus.setParams(block->studioChorusParams());
  } else if (param == "uniModSpeed") {
    block->uniModSpeed = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModIntensity") {
    block->uniModIntensity = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModSwirl") {
    block->uniModSwirl = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModDrive") {
    block->uniModDrive = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModMatch") {
    block->uniModMatch = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModTone") {
    block->uniModTone = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModFeedback") {
    block->uniModFeedback = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModSpread") {
    block->uniModSpread = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModWidth") {
    block->uniModWidth = juce::jlimit(0.0, 1.0, value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModMode") {
    block->uniModMode = juce::jlimit(0, UniMod::kNumModes - 1, (int)value);
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModSpeedDiv2") {
    block->uniModSpeedDiv2 = value >= 0.5 ? 1 : 0;
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "uniModBig") {
    block->uniModBig = value >= 0.5 ? 1 : 0;
    block->uniMod.setParams(block->uniModParams());
  } else if (param == "juneChorusMode") {
    // The June mode wave (2026-12): clamp to the enum range (the save
    // contract) and push to the engine -- the engine's latch edge fires
    // resetModeDynamics() on a live transition. ZERO ENTRY SEEDS (the
    // 2026-12 zero-seed ruling): NO knob field is mirrored onto the mode --
    // the knobs stay where the user put them and the mode's character comes
    // from engine-internal always-on floors. The row copy / ValueTree push
    // paths keep the row in sync like every other param.
    block->juneChorusMode =
        juce::jlimit(0, JuneChorus::kNumModes - 1, (int)value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "vibratoRate") {
    block->vibratoRate = juce::jlimit(0.0, 1.0, value);
    block->vibrato.setParams(block->vibratoParams());
  } else if (param == "vibratoDepth") {
    block->vibratoDepth = juce::jlimit(0.0, 1.0, value);
    block->vibrato.setParams(block->vibratoParams());
  } else if (param == "vibratoTime") {
    block->vibratoTime = juce::jlimit(0.0, 1.0, value);
    block->vibrato.setParams(block->vibratoParams());
  } else if (param == "vibratoSpread") {
    block->vibratoSpread = juce::jlimit(0.0, 1.0, value);
    block->vibrato.setParams(block->vibratoParams());
  } else if (param == "vibratoTone") {
    block->vibratoTone = juce::jlimit(0.0, 1.0, value);
    block->vibrato.setParams(block->vibratoParams());
  } else if (param == "vibratoFeedback") {
    block->vibratoFeedback = juce::jlimit(0.0, 1.0, value);
    block->vibrato.setParams(block->vibratoParams());
  } else if (param == "vibratoMode") {
    // The mode axis: clamp to the enum range (the save contract) and push to
    // the engine -- the engine's latch edge fires resetModeDynamics() on a
    // live transition. ZERO ENTRY SEEDS (the 2026-12 zero-seed ruling): NO
    // knob field is mirrored onto the mode; the mode's character comes from
    // engine-internal always-on floors.
    block->vibratoMode = juce::jlimit(
        0, Vibrato::kNumModes - 1, static_cast<int>(value));
    block->vibrato.setParams(block->vibratoParams());
  } else if (param == "phaserRate") {
    block->phaserRate = juce::jlimit(0.0, 1.0, value);
    block->phaser.setParams(block->phaserParams());
  } else if (param == "phaserDepth") {
    block->phaserDepth = juce::jlimit(0.0, 1.0, value);
    block->phaser.setParams(block->phaserParams());
  } else if (param == "phaserFeedback") {
    block->phaserFeedback = juce::jlimit(0.0, 1.0, value);
    block->phaser.setParams(block->phaserParams());
  } else if (param == "phaserTone") {
    block->phaserTone = juce::jlimit(0.0, 1.0, value);
    block->phaser.setParams(block->phaserParams());
  } else if (param == "phaserMode") {
    // The mode axis: clamp to the enum range (the save contract) and push to
    // the engine -- the engine's latch edge fires resetModeDynamics() on a
    // live transition. ZERO ENTRY SEEDS: NO knob field is mirrored onto the
    // mode; the mode's character comes from the engine's mode table.
    block->phaserMode = juce::jlimit(
        0, Phaser::kNumModes - 1, static_cast<int>(value));
    block->phaser.setParams(block->phaserParams());
  } else if (param == "autowahSensitivity") {
    block->autoWahSensitivity = juce::jlimit(0.0, 1.0, value);
    block->autowah.setParams(block->autowahParams());
  } else if (param == "autowahAttack") {
    block->autoWahAttack = juce::jlimit(0.0, 1.0, value);
    block->autowah.setParams(block->autowahParams());
  } else if (param == "autowahRelease") {
    block->autoWahRelease = juce::jlimit(0.0, 1.0, value);
    block->autowah.setParams(block->autowahParams());
  } else if (param == "autowahMinFreq") {
    block->autoWahMinFreq = juce::jlimit(0.0, 1.0, value);
    block->autowah.setParams(block->autowahParams());
  } else if (param == "autowahMaxFreq") {
    block->autoWahMaxFreq = juce::jlimit(0.0, 1.0, value);
    block->autowah.setParams(block->autowahParams());
  } else if (param == "autowahResonance") {
    block->autoWahResonance = juce::jlimit(0.0, 1.0, value);
    block->autowah.setParams(block->autowahParams());
  } else if (param == "autowahMode") {
    // The mode axis: clamp to the enum range (the save contract) and push to
    // the engine -- the engine's latch edge fires resetModeDynamics() on a
    // live transition. ZERO ENTRY SEEDS: NO knob field is mirrored onto the
    // mode; the mode's character comes from the engine's mode table.
    block->autoWahMode = juce::jlimit(
        0, AutoWah::kNumModes - 1, static_cast<int>(value));
    block->autowah.setParams(block->autowahParams());
  } else if (param == "autowahDirection") {
    // The direction axis (Up/Down): same symbolic clamp + push contract.
    block->autoWahDirection = juce::jlimit(
        0, AutoWah::kNumDirections - 1, static_cast<int>(value));
    block->autowah.setParams(block->autowahParams());
  } else if (param == "juneChorusC1Enable") {
    block->juneChorusC1Enable = value >= 0.5 ? 1.0 : 0.0;
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC2Enable") {
    block->juneChorusC2Enable = value >= 0.5 ? 1.0 : 0.0;
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC1Rate") {
    block->juneChorusC1Rate = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC2Rate") {
    block->juneChorusC2Rate = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC1Level") {
    block->juneChorusC1Level = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC2Level") {
    block->juneChorusC2Level = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusDepth") {
    block->juneChorusDepth = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC1Time") {
    block->juneChorusC1Time = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC2Time") {
    block->juneChorusC2Time = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC1Tone") {
    block->juneChorusC1Tone = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusC2Tone") {
    block->juneChorusC2Tone = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusFeedback") {
    block->juneChorusFeedback = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "juneChorusWidth") {
    block->juneChorusWidth = juce::jlimit(0.0, 1.0, value);
    block->juneChorus.setParams(block->juneChorusParams());
  } else if (param == "bbdChorusMix") {
    block->bbdChorusMix = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusDelay") {
    block->bbdChorusDelay = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusRegen") {
    block->bbdChorusRegen = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusStages") {
    block->bbdChorusStages = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusWave") {
    block->bbdChorusWave = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusSlowRate") {
    block->bbdChorusSlowRate = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusFastRate") {
    block->bbdChorusFastRate = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusDepth") {
    block->bbdChorusDepth = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusDetune") {
    block->bbdChorusDetune = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusAA") {
    block->bbdChorusAA = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusLpfFreq") {
    block->bbdChorusLpfFreq = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusLpfQ") {
    block->bbdChorusLpfQ = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusWidth") {
    block->bbdChorusWidth = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusClarity") {
    block->bbdChorusClarity = juce::jlimit(0.0, 1.0, value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusClean") {
    block->bbdChorusClean = (value > 0.5) ? 1.0 : 0.0;
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "bbdChorusMode") {
    // Mode wave: zero-seed (user law) -- the whole action is the mode push;
    // no knob is mirrored, setParams edge fires resetModeDynamics.
    block->bbdChorusMode = juce::jlimit(0, BbdChorus::kNumModes - 1, (int) value);
    block->bbdChorus.setParams(block->bbdChorusParams());
  } else if (param == "c1ChorusLevel") {
    block->c1ChorusLevel = juce::jlimit(0.0, 1.0, value);
    block->c1Chorus.setParams(block->c1ChorusParams());
  } else if (param == "c1ChorusMode") {
    // Mode wave: zero-seed (user law) -- the whole action is the mode push;
    // no knob is mirrored, setParams edge fires resetModeDynamics.
    block->c1ChorusMode = juce::jlimit(0, C1Chorus::kNumModes - 1, (int) value);
    block->c1Chorus.setParams(block->c1ChorusParams());
  } else if (param == "c1ChorusIntensity") {
    block->c1ChorusIntensity = juce::jlimit(0.0, 1.0, value);
    block->c1Chorus.setParams(block->c1ChorusParams());
  } else if (param == "c1ChorusVibDepth") {
    block->c1ChorusVibDepth = juce::jlimit(0.0, 1.0, value);
    block->c1Chorus.setParams(block->c1ChorusParams());
  } else if (param == "c1ChorusVibRate") {
    block->c1ChorusVibRate = juce::jlimit(0.0, 1.0, value);
    block->c1Chorus.setParams(block->c1ChorusParams());
  } else if (param == "c1ChorusStereoSpread") {
    block->c1ChorusStereoSpread = juce::jlimit(0.0, 1.0, value);
    block->c1Chorus.setParams(block->c1ChorusParams());
  } else if (param == "stress8InputGain") {
    block->stress8InputGain = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8InputTrim") {
    block->stress8InputTrim = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8Threshold") {
    block->stress8Threshold = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8Attack") {
    block->stress8Attack = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8Release") {
    block->stress8Release = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8Ratio") {
    block->stress8Ratio = juce::jlimit(0, Stress8DSP::kNumRatios - 1, (int) value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8DetectorMode") {
    block->stress8DetectorMode = juce::jlimit(0, Stress8DSP::kNumDetectorModes - 1, (int) value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8AudioMode") {
    block->stress8AudioMode = juce::jlimit(0, Stress8DSP::kNumAudioModes - 1, (int) value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8DynamicsMode") {
    block->stress8DynamicsMode = juce::jlimit(0, Stress8DSP::kNumDynamicsModes - 1, (int) value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8Hpf") {
    block->stress8Hpf = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8OutputGain") {
    block->stress8OutputGain = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8EqLowGain") {
    block->stress8EqLowGain = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8EqLowFreq") {
    block->stress8EqLowFreq = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8EqMidGain") {
    block->stress8EqMidGain = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8EqMidFreq") {
    block->stress8EqMidFreq = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8EqMidQ") {
    block->stress8EqMidQ = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8EqHighGain") {
    block->stress8EqHighGain = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8EqHighFreq") {
    block->stress8EqHighFreq = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "stress8StereoLink") {
    // LEGACY: the engine always links the stereo detector; the field is kept
    // so older states/presets load without error (nothing feeds it in).
    block->stress8StereoLink = juce::jlimit(0.0, 1.0, value);
    block->stress8.setParams(block->stress8Params());
  } else if (param == "ampSpringDrive") {
    block->ampSpringDrive = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringHpf") {
    block->ampSpringHpf = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringLpf") {
    block->ampSpringLpf = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringPreampType") {
    block->ampSpringPreampType =
        juce::jlimit(0, AmpSpringDSP::kNumPreampTypes - 1, (int) value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringPredelay") {
    block->ampSpringPredelay = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringTension") {
    block->ampSpringTension = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringDecay") {
    block->ampSpringDecay = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringExcitation") {
    block->ampSpringExcitation = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringWidth") {
    block->ampSpringWidth = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringDucking") {
    block->ampSpringDucking = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringMid") {
    block->ampSpringMid = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringPresence") {
    block->ampSpringPresence = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringVolume") {
    block->ampSpringVolume = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringModel") {
    block->ampSpringModel =
        juce::jlimit(0, AmpSpringDSP::kNumModels - 1, (int) value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringMixMode") {
    block->ampSpringMixMode =
        juce::jlimit(0, AmpSpringDSP::kNumMixModes - 1, (int) value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringModRate") {
    block->ampSpringModRate = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "ampSpringModDepth") {
    block->ampSpringModDepth = juce::jlimit(0.0, 1.0, value);
    block->ampSpring.setParams(block->ampSpringParams());
  } else if (param == "epTapeDelay") {
    block->epTapeDelay = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeSustain") {
    block->epTapeSustain = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeRecord") {
    block->epTapeRecord = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeVolume") {
    block->epTapeVolume = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeBass") {
    block->epTapeBass = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeTreble") {
    block->epTapeTreble = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeVarispeed") {
    block->epTapeVarispeed = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeNoise") {
    block->epTapeNoise = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeDucking") {
    block->epTapeDucking = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeAge") {
    block->epTapeAge = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeInGain") {
    block->epTapeInGain = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeOutGain") {
    block->epTapeOutGain = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeMix") {
    block->epTapeMix = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeMode") {
    // Mode axis: no entry seeds (the engine re-inits its transport kernels
    // on a mode-transition edge inside setParams), so a plain clamp + push.
    block->epTapeMode =
        juce::jlimit(0, EpTapeDSP::kNumModes - 1, (int) value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapePreampType") {
    block->epTapePreampType =
        juce::jlimit(0, EpTapeDSP::kNumPreampTypes - 1, (int) value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeMid") {
    block->epTapeMid = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeWow") {
    block->epTapeWow = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeFlutter") {
    block->epTapeFlutter = juce::jlimit(0.0, 1.0, value);
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeHead1") {
    // The head toggles are DISCRETE 0/1 routing (the tapeEchoHead pattern):
    // snap; the engine normalizes the playback sum by the active-head count
    // (the head-count loop-gain law), so the toggles stay level-stable.
    block->epTapeHead1 = (value >= 0.5) ? 1.0 : 0.0;
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeHead2") {
    block->epTapeHead2 = (value >= 0.5) ? 1.0 : 0.0;
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "epTapeHead3") {
    block->epTapeHead3 = (value >= 0.5) ? 1.0 : 0.0;
    block->eptape.setParams(block->epTapeParams());
  } else if (param == "rackDelayTime") {
    block->rackDelayTime = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayLevel1") {
    block->rackDelayLevel1 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayFeedback") {
    block->rackDelayFeedback = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayDrive") {
    block->rackDelayDrive = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayHigh") {
    block->rackDelayHigh = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayDark") {
    block->rackDelayDark = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayBits") {
    block->rackDelayBits = juce::jlimit(0.0, 3.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayWidth") {
    block->rackDelayWidth = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayTime2") {
    block->rackDelayTime2 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayLevel2") {
    block->rackDelayLevel2 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayTap1") {
    block->rackDelayTap1 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayTap2") {
    block->rackDelayTap2 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayTime3") {
    block->rackDelayTime3 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayLevel3") {
    block->rackDelayLevel3 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayTap3") {
    block->rackDelayTap3 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayTime2x") {
    block->rackDelayTime2x = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayRate48") {
    block->rackDelayRate48 = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayModRate") {
    block->rackDelayModRate = juce::jlimit(0.01, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayModDepth") {
    block->rackDelayModDepth = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayNoise") {
    block->rackDelayNoise = juce::jlimit(0.0, 1.0, value);
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayVint") {
    block->rackDelayVint = (value >= 0.5) ? 1.0 : 0.0;
    // The Vint latch: re-seed the three fidelity block fields to the OPPOSITE
    // preset so the knob positions (and the serialized state) reflect the
    // loaded values, mirroring openModeMenu's mode re-seed push. After the
    // latch the knobs stay free (a later manual knob move is not overridden).
    // 1 = 24 kHz / 12-bit / 80 Hz vintage floor; 0 = 48 kHz / 24-bit / 20 Hz
    // hi-fi. NOISE IS NOT IN THE SET (2026-12 user design ruling): it is
    // solely a user-dialled control, neither latch direction touches it.
    if (block->rackDelayVint >= 0.5) {
      block->rackDelayRate48 = 0.0;     // 24 kHz internal
      block->rackDelayBits = 1.0;       // 12-bit detent
      block->rackDelayHigh = 1.0 / 3.0; // 80 Hz vintage floor
    } else {
      block->rackDelayRate48 = 1.0;     // 48 kHz internal
      block->rackDelayBits = 3.0;       // 24-bit detent
      block->rackDelayHigh = 0.0;       // 20 Hz
    }
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayMode") {
    // The mode wave (2026-12): clamp to the enum range (the save contract),
    // then MIRROR the mode's ENTRY fidelity seed onto the fidelity block
    // fields so the knob positions and the serialized state show what the DSP
    // runs -- RackDelay::kModeEntersVintage is the single source of truth (the
    // engine's own setParams fires the same table on its modeChanged edge).
    // ONLY on an actual live transition (the engine's latch edge; the Vint
    // latch branch above is the same mirror pattern). Restore paths go
    // through setParamsFromState, which never fires the preset.
    const int newMode = juce::jlimit(0, RackDelay::kNumModes - 1, (int)value);
    const bool intoMode = (newMode != block->rackDelayMode);
    block->rackDelayMode = newMode;
    if (intoMode) {
      if (RackDelay::modeEntersVintage(newMode)) {
        block->rackDelayVint = 1.0;          // the latch's vintage side exactly
        block->rackDelayRate48 = 0.0;        // 24 kHz internal
        block->rackDelayBits = 1.0;          // 12-bit detent
        block->rackDelayHigh = 1.0 / 3.0;    // 80 Hz vintage floor
      } else {
        block->rackDelayVint = 0.0;
        block->rackDelayRate48 = 1.0;     // 48 kHz internal
        block->rackDelayBits = 3.0;       // 24-bit detent
        block->rackDelayHigh = 0.0;       // 20 Hz
      }
    }
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackDelayPingPong") {
    block->rackDelayPingPong = (value >= 0.5) ? 1.0 : 0.0;
    block->rackDelay.setParams(block->rackDelayParams());
  } else if (param == "rackReverbMode") {
    block->rackReverbMode = juce::jlimit(0, RackReverb::kNumModes - 1, (int)value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbDecay") {
    block->rackReverbDecay = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbDamp") {
    block->rackReverbDamp = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbPre") {
    block->rackReverbPre = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbDiffuse") {
    block->rackReverbDiffuse = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbEarly") {
    block->rackReverbEarly = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbLate") {
    block->rackReverbLate = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbSize") {
    block->rackReverbSize = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbBits") {
    block->rackReverbBits = juce::jlimit(0.0, 3.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbNoise") {
    block->rackReverbNoise = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbDark") {
    block->rackReverbDark = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbHp") {
    block->rackReverbHp = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbDrive") {
    block->rackReverbDrive = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbWidth") {
    block->rackReverbWidth = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbRate48") {
    block->rackReverbRate48 = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbModRate") {
    block->rackReverbModRate = juce::jlimit(0.01, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbModDepth") {
    block->rackReverbModDepth = juce::jlimit(0.0, 1.0, value);
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbVint") {
    block->rackReverbVint = (value >= 0.5) ? 1.0 : 0.0;
    // The Vint latch: re-seed the four fidelity block fields to the OPPOSITE
    // preset so the knob positions (and the serialized state) reflect the
    // loaded values, mirroring openModeMenu's mode re-seed push. After the
    // latch the knobs stay free (a later manual knob move is not overridden).
    // 1 = 24 kHz / 12-bit / 80 Hz vintage floor; 0 = 48 kHz / 24-bit / clean /
    // 20 Hz hi-fi.
    if (block->rackReverbVint >= 0.5) {
      block->rackReverbRate48 = 0.0;   // 24 kHz internal
      block->rackReverbBits = 1.0;     // 12-bit detent
      block->rackReverbNoise = 0.0;    // dither OFF (noise 0 generates nothing)
      block->rackReverbHp = 0.125;     // 80 Hz vintage floor
    } else {
      block->rackReverbRate48 = 1.0;   // 48 kHz internal
      block->rackReverbBits = 3.0;     // 24-bit detent
      block->rackReverbNoise = 0.0;    // dither OFF (noise 0 generates nothing)
      block->rackReverbHp = 0.0;       // 20 Hz
    }
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "rackReverbFreeze") {
    // Wave D: the Freeze latch (transient -- deliberately NOT serialized
    // state; see RackReverb::Params.frozen). 1 = hold the tail (the wrapper
    // replays the recorded snapshot loop while the engine state pauses);
    // 0 = live. Released implicitly by an internal-rate (24k/48k or Vint)
    // flip and by reset(); a state restore lands live.
    block->rackReverbFreeze = (value >= 0.5) ? 1.0 : 0.0;
    block->rackReverb.setParams(block->rackReverbParams());
  } else if (param == "springSize") {
    block->springSize = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springResonance") {
    block->springResonance = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springDamping") {
    block->springDamping = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springCoupling") {
    block->springCoupling = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springSpread") {
    block->springSpread = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springPitch") {
    block->springPitch = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springCoils") {
    block->springCoils = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springStages") {
    block->springStages = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springModRate") {
    block->springModRate = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springModDepth") {
    block->springModDepth = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springWidth") {
    block->springWidth = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, value);
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "springReverbMode") {
    block->springReverbMode = juce::jlimit(0, SpringReverb::kNumModes - 1, (int)std::round(value));
    block->springReverb.setParams(block->springReverbParams());
  } else if (param == "oceanSize") {
    block->oceanSize = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanFeedback") {
    block->oceanFeedback = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanDamping") {
    block->oceanDamping = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanLoCut") {
    block->oceanLoCut = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanPreDiffuse") {
    block->oceanPreDiffuse = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanTankDiffuse") {
    block->oceanTankDiffuse = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanModRate") {
    block->oceanModRate = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanModDepth") {
    block->oceanModDepth = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanSpread") {
    block->oceanSpread = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanBloom") {
    block->oceanBloom = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, value);
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "oceanReverbMode") {
    block->oceanReverbMode = juce::jlimit(0, OceanReverb::kNumModes - 1, (int)std::round(value));
    block->oceanReverb.setParams(block->oceanReverbParams());
  } else if (param == "fetRatio") {
    // Ratio change re-bases the threshold to the button's internal value
    // (4:1 -> -24, 8:1 -> -18, 12:1 -> -12, 20:1 -> -6 dB); the user's
    // fine-tune on top persists until the NEXT ratio change. The UI fires
    // onChange on every drag move even when the snapped detent is
    // unchanged, so re-base ONLY when the quantised detent index actually
    // changes -- a same-detent write must not clobber the fine-tune
    // (the documented contract in FetCompressor.h: "persists until the
    // next ratio change").
    const int prevDetent = FetCompressor::ratioIndexFromNorm(block->fetRatio);
    block->fetRatio = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    const int newDetent = FetCompressor::ratioIndexFromNorm(block->fetRatio);
    if (newDetent != prevDetent)
      block->fetThreshold = FetCompressor::baselineThresholdNorm(newDetent);
    block->pushFetCompressor();
  } else if (param == "fetThreshold") {
    block->fetThreshold = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetAttack") {
    block->fetAttack = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetRelease") {
    block->fetRelease = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetSag") {
    block->fetSag = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetScHp") {
    block->fetScHp = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetScLp") {
    block->fetScLp = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetBody") {
    block->fetBody = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetMid") {
    block->fetMid = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetPresence") {
    block->fetPresence = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetSat") {
    block->fetSat = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetMode") {
    // The CIRCUIT axis (INDEPENDENT of the detect knob and the preset axis):
    // an int 0..kNumCircuitModes-1 in the engine's circuitModeName order.
    // pushFetCompressor carries it to the engine via setCircuitMode (a mode
    // CHANGE re-seeds the detectors there; the 2 ms gain glide absorbs the
    // level step).
    block->fetMode = juce::jlimit(0, FetCompressor::kNumCircuitModes - 1, (int)std::round(value));
    block->pushFetCompressor();
  } else if (param == "fetDetect") {
    // The DETECT knob: 0..1 stored, 5 engine detents (the engine quantises
    // with detectIndexFromNorm; the UI scale snaps writes to k/4).
    block->fetDetect = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, value);
    block->pushFetCompressor();
  } else if (param == "fetPreset") {
    // The preset LABEL: the engine keeps no preset state -- the UI pushes the
    // Preset11 values through the fet* branches (ratio FIRST, threshold
    // SECOND, so the ratio re-base cannot clobber the preset's threshold).
    // This branch only records the int (rackReverbMode shape, minus the
    // setParams push: nothing in fetCompressorParams() reads fetPreset).
    block->fetPreset = juce::jlimit(0, FetCompressor::kNumPresets - 1, (int)std::round(value));
  } else if (param == "chorusRateHz") {
    block->chorusRateHz =
        juce::jlimit(Chorus::kMinRateHz, Chorus::kMaxRateHz, value);
    block->chorus.setParams({block->chorusRateHz, block->chorusDepthMs,
                             block->chorusSpread,
                             0.5 + block->chorusTone * (1.0 / 36.0),  // REAL dB -> 0..1 (DSP form; uniform +-18 face)
                             block->chorusWave});
  } else if (param == "chorusDepthMs") {
    block->chorusDepthMs =
        juce::jlimit(Chorus::kMinDepthMs, Chorus::kMaxDepthMs, value);
    block->chorus.setParams({block->chorusRateHz, block->chorusDepthMs,
                             block->chorusSpread,
                             0.5 + block->chorusTone * (1.0 / 36.0),  // REAL dB -> 0..1 (DSP form; uniform +-18 face)
                             block->chorusWave});
  } else if (param == "chorusSpread") {
    block->chorusSpread =
        juce::jlimit(Chorus::kMinSpread, Chorus::kMaxSpread, value);
    block->chorus.setParams({block->chorusRateHz, block->chorusDepthMs,
                             block->chorusSpread,
                             0.5 + block->chorusTone * (1.0 / 36.0),  // REAL dB -> 0..1 (DSP form; uniform +-18 face)
                             block->chorusWave});
  } else if (param == "chorusTone") {
    // Chorus Tone state stores REAL dB (-18 dark .. 0 flat .. +18 bright), like
    // the Compressor's own tone; the DSP gets the 0..1 form at its boundary.
    block->chorusTone = juce::jlimit(-18.0, 18.0, value);
    block->chorus.setParams({block->chorusRateHz, block->chorusDepthMs,
                             block->chorusSpread,
                             0.5 + block->chorusTone * (1.0 / 36.0),  // REAL dB -> 0..1 (DSP form; uniform +-18 face)
                             block->chorusWave});
  } else if (param == "chorusWave") {
    block->chorusWave =
        static_cast<int>(juce::jlimit(Chorus::kMinWave, Chorus::kMaxWave, value));
    block->chorus.setParams({block->chorusRateHz, block->chorusDepthMs,
                             block->chorusSpread,
                             0.5 + block->chorusTone * (1.0 / 36.0),  // REAL dB -> 0..1 (DSP form; uniform +-18 face)
                             block->chorusWave});
  } else if (param == "tremoloRateHz") {
    block->tremoloRateHz = juce::jlimit(Tremolo::kMinRateHz, Tremolo::kMaxRateHz, value);
    block->tremolo.setParams({block->tremoloRateHz, block->tremoloDepth,
                             block->tremoloSpread, 0.5 + block->tremoloTone * (1.0 / 36.0),  // dB -> 0..1
                             block->tremoloWave});
  } else if (param == "tremoloDepth") {
    block->tremoloDepth = juce::jlimit(Tremolo::kMinDepth, Tremolo::kMaxDepth, value);
    block->tremolo.setParams({block->tremoloRateHz, block->tremoloDepth,
                             block->tremoloSpread, 0.5 + block->tremoloTone * (1.0 / 36.0),  // dB -> 0..1
                             block->tremoloWave});
  } else if (param == "tremoloWave") {
    block->tremoloWave = (int)juce::jlimit(Tremolo::kMinWave, Tremolo::kMaxWave, value);
    block->tremolo.setParams({block->tremoloRateHz, block->tremoloDepth,
                             block->tremoloSpread, 0.5 + block->tremoloTone * (1.0 / 36.0),  // dB -> 0..1
                             block->tremoloWave});

  } else if (param == "tremoloTone") {
    // REAL dB convention (like the Compressor/Chorus tones): -18 dark .. 0
    // flat .. +18 bright; the DSP gets its 0..1 form in the setParams call.
    block->tremoloTone = juce::jlimit(-18.0, 18.0, value);
    block->tremolo.setParams({block->tremoloRateHz, block->tremoloDepth,
                             block->tremoloSpread, 0.5 + block->tremoloTone * (1.0 / 36.0),
                             block->tremoloWave});
  } else if (param == "tremoloSpread") {
    block->tremoloSpread = juce::jlimit(Tremolo::kMinSpread, Tremolo::kMaxSpread, value);
    block->tremolo.setParams({block->tremoloRateHz, block->tremoloDepth,
                             block->tremoloSpread, 0.5 + block->tremoloTone * (1.0 / 36.0),
                             block->tremoloWave});
  } else if (param == "ampTremoloStyle") {
    // Real units on the face (Hz, 0..1, dB) — the engine clamps again in
    // AmpTremolo::setParams; the funnel keeps the aggregate in one place.
    block->ampTremoloStyle = (int)juce::jlimit(0, AmpTremolo::kNumStyles - 1, (int)value);
    block->ampTremolo.setParams(block->ampTremoloParams());
  } else if (param == "ampTremoloRateHz") {
    block->ampTremoloRateHz = juce::jlimit(AmpTremolo::kMinRateHz, AmpTremolo::kMaxRateHz, value);
    block->ampTremolo.setParams(block->ampTremoloParams());
  } else if (param == "ampTremoloDepth") {
    block->ampTremoloDepth = juce::jlimit(AmpTremolo::kMinDepth, AmpTremolo::kMaxDepth, value);
    block->ampTremolo.setParams(block->ampTremoloParams());
  } else if (param == "ampTremoloGainDb") {
    block->ampTremoloGainDb = juce::jlimit(AmpTremolo::kMinGainDb, AmpTremolo::kMaxGainDb, value);
    block->ampTremolo.setParams(block->ampTremoloParams());
  } else if (param == "waveLevel") {
    block->waveLevel = juce::jlimit(Wave::kMinLevel, Wave::kMaxLevel, value);
    block->wave.setParams({block->waveLevel, block->waveShape, block->waveMode, block->waveBurstRate, block->waveBurstMs});
  } else if (param == "waveShape") {
    block->waveShape = juce::jlimit(Wave::kMinShape, Wave::kMaxShape, (int)value);
    block->wave.setParams({block->waveLevel, block->waveShape, block->waveMode, block->waveBurstRate, block->waveBurstMs});
  } else if (param == "waveMode") {
    block->waveMode = juce::jlimit(Wave::kMinMode, Wave::kMaxMode, (int)value);
    block->wave.setParams({block->waveLevel, block->waveShape, block->waveMode, block->waveBurstRate, block->waveBurstMs});
  } else if (param == "waveBurstRate") {
    block->waveBurstRate = juce::jlimit(Wave::kMinBurstRate, Wave::kMaxBurstRate, value);
    block->wave.setParams({block->waveLevel, block->waveShape, block->waveMode, block->waveBurstRate, block->waveBurstMs});
  } else if (param == "waveBurstMs") {
    block->waveBurstMs = juce::jlimit(Wave::kMinBurstMs, Wave::kMaxBurstMs, value);
    block->wave.setParams({block->waveLevel, block->waveShape, block->waveMode, block->waveBurstRate, block->waveBurstMs});
  } else if (param == "volume") {
    // Stored normalised over ±24 dB (0.5 = 0 dB, scales::gainDb()); the
    // engine takes real dB.
    block->volume = juce::jlimit(0.0, 1.0, value);
    block->vol.setParams({Volume::kMinDb + block->volume * (Volume::kMaxDb - Volume::kMinDb)});


  } else if (param == "compRatio") {
    block->compRatio = juce::jlimit(Compressor::kMinRatio, Compressor::kMaxRatio, value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compAttackMs") {
    block->compAttackMs = juce::jlimit(Compressor::kMinAttackMs, Compressor::kMaxAttackMs, value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compReleaseMs") {
    block->compReleaseMs = juce::jlimit(Compressor::kMinReleaseMs, Compressor::kMaxReleaseMs, value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compToneDb") {
    block->compToneDb = juce::jlimit(Compressor::kMinToneDb, Compressor::kMaxToneDb, value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compScHpHz") {
    block->compScHpHz = juce::jlimit(Compressor::kMinScHp, Compressor::kMaxScHp, value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compThresholdDb") {
    block->compThresholdDb =
        juce::jlimit(Compressor::kMinThresholdDb, Compressor::kMaxThresholdDb, value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compMode") {
    block->compMode = juce::jlimit(0, Compressor::kNumModes - 1, (int)value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compType") {
    block->compType = static_cast<int>(value);  // state keeps the selection verbatim; the engine clamps (setParams/numTypes)
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compMbc") {
    block->compMbc = value > 0.5;
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compClip") {
    block->compClip = juce::jlimit(Compressor::kMinClip, Compressor::kMaxClip, value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "compKnee") {
    block->compKnee = juce::jlimit(Compressor::kMinKneeDb, Compressor::kMaxKneeDb, value);
    block->compressor.setParams({block->compMode, block->compRatio, block->compAttackMs,
                                 block->compReleaseMs, block->compToneDb, block->compScHpHz,
                                 block->compThresholdDb, block->compMbc,
                                 block->compClip, block->compKnee, block->compType});
  } else if (param == "reverbDecayMs") {
    block->reverbDecayMs = juce::jlimit(Reverb::kMinDecayMs, Reverb::kMaxDecayMs, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbPreMs") {
    block->reverbPreMs = juce::jlimit(Reverb::kMinPreMs, Reverb::kMaxPreMs, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbTone") {
    block->reverbTone = juce::jlimit(Reverb::kMinTone, Reverb::kMaxTone, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbSize") {
    block->reverbSize = juce::jlimit(Reverb::kMinSize, Reverb::kMaxSize, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbWidth") {
    block->reverbWidth = juce::jlimit(Reverb::kMinWidth, Reverb::kMaxWidth, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbDry") {
    block->reverbDry = juce::jlimit(0.0, 1.0, value);
    // Like convDry: applied in the chain's mix loop (a dry-path gain); there
    // is no engine param for it, so no setParams() call here. Reverb block
    // only; the convolution block reads its own convDry.
  } else if (param == "reverbMode") {
    block->reverbMode = juce::jlimit(0, Reverb::kNumModes - 1, static_cast<int>(value));
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbType0") {
    block->reverbType0 = static_cast<int>(value);  // state keeps the selection verbatim; the engine clamps (setParams/numTypes)
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbType1") {
    block->reverbType1 = static_cast<int>(value);  // state keeps the selection verbatim; the engine clamps (setParams/numTypes)
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbType2") {
    block->reverbType2 = static_cast<int>(value);  // state keeps the selection verbatim; the engine clamps (setParams/numTypes)
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbType3") {
    block->reverbType3 = static_cast<int>(value);  // state keeps the selection verbatim; the engine clamps (setParams/numTypes)
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbType4") {
    block->reverbType4 = static_cast<int>(value);  // state keeps the selection verbatim; the engine clamps (setParams/numTypes)
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbType5") {
    block->reverbType5 = static_cast<int>(value);  // state keeps the selection verbatim; the engine clamps (setParams/numTypes)
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbDensity") {
    block->reverbDensity = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbMod") {
    block->reverbMod = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbSharedMod") {
    block->reverbSharedMod = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbWave") {
    block->reverbWave = static_cast<int>(juce::jlimit(0.0, Reverb::kNumWaves - 1.0, value));
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbSprings") {
    block->reverbSprings = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbSag") {
    block->reverbSag = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbBright") {
    block->reverbBright = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbBloom") {
    block->reverbBloom = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbEarly") {
    block->reverbEarly = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbAir") {
    block->reverbAir = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbVolley") {
    block->reverbVolley = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbBass") {
    block->reverbBass = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbBuild") {
    block->reverbBuild = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbSpace") {
    block->reverbSpace = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "reverbLoCut") {
    block->reverbLoCut = juce::jlimit(0.0, 1.0, value);
    block->reverb.setParams(block->reverbParams());
  } else if (param == "convDry") {
    block->convDry = juce::jlimit(0.0, 1.0, value);
    // convDry is applied in the chain's mix loop (a dry-path gain); there is
    // no engine param for it, so no setParams() call here.
  } else if (param == "convGain") {
    block->convGain = juce::jlimit(0.0, 1.0, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convWidth") {
    // User change: save the new width to BOTH the active slot (convWidth,
    // which the UI reads/writes) AND the storage slot matching the IR type
    // (mono -> convWidthMono, stereo -> convWidthStereo). The active width is
    // re-seeded from the storage slot on the next IR load (see
    // ChainBlock::convApplyIrType), so the user's per-IR-type choice survives
    // switching IRs.
    block->convSaveWidth(value);
    block->conv.setParams(block->convParams());
  } else if (param == "convStartS") {
    // Trim times are in seconds of the raw IR; clamp to the IR cap.
    block->convStartS = juce::jlimit(0.0, ConvolutionReverb::kMaxIrSeconds, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convEndS") {
    // 0 = to the end; otherwise clamp to the IR cap.
    block->convEndS = juce::jlimit(0.0, ConvolutionReverb::kMaxIrSeconds, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convPitch") {
    block->convPitch = juce::jlimit(0.0, 1.0, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convPreMs") {
    block->convPreMs = juce::jlimit(0.0, ConvolutionReverb::kMaxPreMs, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convFadeIn") {
    block->convFadeIn = juce::jlimit(0.0, 1.0, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convFadeOut") {
    block->convFadeOut = juce::jlimit(0.0, 1.0, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convInCurve") {
    block->convInCurve = juce::jlimit(0.0, 1.0, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convOutCurve") {
    block->convOutCurve = juce::jlimit(0.0, 1.0, value);
    block->conv.setParams(block->convParams());
  } else if (param == "convMod") {
    block->convMod = juce::jlimit(0.0, 1.0, value);
    block->conv.setParams(block->convParams());
  }
  // Cabinet (EffectKind::Cabinet): the continuous params (blend, per-IR
  // level, Phase Time) map straight onto the engine. (There is no manual
  // per-IR invert control — polarity comes from the auto-align flip only.)
  else if (param == "cabBlend") {
    block->cabBlend = juce::jlimit(0.0, 1.0, value);
    block->cab.setBlend(block->cabBlend);
  } else if (param == "cabLevelA") {
    block->cabLevelA = juce::jlimit(0.0, 1.0, value);
    block->cab.setSlotLevel(0, block->cabLevelA);
  } else if (param == "cabLevelB") {
    block->cabLevelB = juce::jlimit(0.0, 1.0, value);
    block->cab.setSlotLevel(1, block->cabLevelB);
  } else if (param == "cabPhaseTimeA") {
    block->cabPhaseTimeA = juce::jlimit(0.0, 3.0, value);
    block->cab.setSlotPhaseTime(0, block->cabPhaseTimeA);
  } else if (param == "cabPhaseTimeB") {
    block->cabPhaseTimeB = juce::jlimit(0.0, 3.0, value);
    block->cab.setSlotPhaseTime(1, block->cabPhaseTimeB);
  } else if (param == "cabAutoAlign") {
    block->cabAutoAlign = (value > 0.5);
    block->cab.setAutoAlign(block->cabAutoAlign);
    // Turning auto-align back ON re-runs it for the IRs already loaded
    // (realign() re-derives its decision from the pristine copies, so the
    // re-run is idempotent — a no-op when the same decision is applied).
    if (block->cabAutoAlign)
      block->cab.realign();
  } else if (param == "cabPanA") { block->cabPanA = juce::jlimit(0.0,1.0,value); block->cab.setSlotPan(0, block->cabPanA); }
  else if (param == "cabPanB") { block->cabPanB = juce::jlimit(0.0,1.0,value); block->cab.setSlotPan(1, block->cabPanB); }
  else if (param == "cabSmoothA") { block->cabSmoothA = juce::jlimit(0.0,1.0,value); block->cab.setSlotSmooth(0, block->cabSmoothA); }
  else if (param == "cabSmoothB") { block->cabSmoothB = juce::jlimit(0.0,1.0,value); block->cab.setSlotSmooth(1, block->cabSmoothB); }
  else if (param == "cabLpA") { block->cabLpA = juce::jlimit(0.0,1.0,value); block->cab.setSlotLowpass(0, block->cabLpA); }
  else if (param == "cabLpB") { block->cabLpB = juce::jlimit(0.0,1.0,value); block->cab.setSlotLowpass(1, block->cabLpB); }
  else if (param == "cabHpA") { block->cabHpA = juce::jlimit(0.0,1.0,value); block->cab.setSlotHighpass(0, block->cabHpA); }
  else if (param == "cabHpB") { block->cabHpB = juce::jlimit(0.0,1.0,value); block->cab.setSlotHighpass(1, block->cabHpB); }
  else if (param == "cabLowA") { block->cabLowA = juce::jlimit(0.0,1.0,value); block->cab.setSlotEqLow(0, block->cabLowA); }
  else if (param == "cabLowB") { block->cabLowB = juce::jlimit(0.0,1.0,value); block->cab.setSlotEqLow(1, block->cabLowB); }
  else if (param == "cabMidA") { block->cabMidA = juce::jlimit(0.0,1.0,value); block->cab.setSlotEqMid(0, block->cabMidA); }
  else if (param == "cabMidB") { block->cabMidB = juce::jlimit(0.0,1.0,value); block->cab.setSlotEqMid(1, block->cabMidB); }
  else if (param == "cabHighA") { block->cabHighA = juce::jlimit(0.0,1.0,value); block->cab.setSlotEqHigh(0, block->cabHighA); }
  else if (param == "cabHighB") { block->cabHighB = juce::jlimit(0.0,1.0,value); block->cab.setSlotEqHigh(1, block->cabHighB); }
  else if (param == "cabPunchA") { block->cabPunchA = juce::jlimit(0.0,1.0,value); block->cab.setSlotPunch(0, block->cabPunchA); }
  else if (param == "cabPunchB") { block->cabPunchB = juce::jlimit(0.0,1.0,value); block->cab.setSlotPunch(1, block->cabPunchB); }

  // Continuous drags settle into one bump after the gesture ends; discrete
  // toggles resync immediately.
  if (isContinuous && !isDiscreteEffect)
    deferredRevisionBump();
  else
    bumpChainRevision();
  return true;
}

bool TONE3000Processor::setBlockSlimSize(const std::string& blockId, double slimSize) {
  slimSize = juce::jlimit(0.0, 1.0, slimSize);

  // Cheap early-out first: no fade (and no history entry) when nothing
  // changes.
  {
    juce::ScopedLock lock(chainMutex);
    const ChainBlock* block = findBlockById(blockId);
    if (block == nullptr || !isNamLikeBlock(block->type)) {
      DBG("setBlockSlimSize: not a NAM block: " << blockId);
      return false;
    }
    if (block->namSlimSize == slimSize)
      return true;
  }

  // Retiering swaps the running engine's weights discontinuously and can
  // prewarm the new submodel while holding chainMutex, so mute-splice like
  // a structural edit; the fade keeps the audio thread off the lock (see
  // processBlock's try-lock) while the swap runs.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || !isNamLikeBlock(block->type))
    return false;
  if (block->namSlimSize == slimSize)
    return true;

  pushChainHistory();
  block->namSlimSize = slimSize;
  // A still-loading block only records the size here: the in-flight prepare
  // read the old value, and applyPreparedModelToChainBlock re-asserts the
  // block's size when that engine lands.
  if (block->namEngine != nullptr)
    block->namEngine->setSlimmableSize(slimSize);

  bumpChainRevision();
  return true;
}

bool TONE3000Processor::setBlockIrStereo(const std::string& blockId, bool stereo) {
  {
    juce::ScopedLock lock(chainMutex);
    const ChainBlock* block = findBlockById(blockId);
    if (block == nullptr || block->type != ChainBlockType::IR)
      return false;
    if (block->irStereoEnabled == stereo)
      return true;
  }

  // The two convolvers differ on the right channel, so switching mid-signal
  // would click: mute-splice like a structural edit.
  ChainEditFade editFade(*this);
  juce::ScopedLock lock(chainMutex);

  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type != ChainBlockType::IR)
    return false;
  if (block->irStereoEnabled == stereo)
    return true;

  pushChainHistory();
  block->irStereoEnabled = stereo;
  // The convolver coming back in last ran a while ago; drop its old tail.
  block->resetIr();

  bumpChainRevision();
  return true;
}

bool TONE3000Processor::toggleBlockPower(int position, bool rightLane) {
  // The Right chain only processes in stereo mode; a mapped right-block
  // stomp outside it must not edit chain state the user can't see.
  if (rightLane && !isStereoMode())
    return false;

  // Resolve the position to a block id under the lock, then route through
  // setBlockParam so a MIDI stomp is exactly a UI power click: undoable,
  // revision-bumped, same validation. Positions count the tone blocks of
  // that side's signal path: the head, the chain, the tail.
  std::string blockId;
  bool enabled = false;
  {
    juce::ScopedLock lock(chainMutex);
    int seen = 0;
    for (const ChainSide side :
         {ChainSide::Head, rightLane ? ChainSide::Right : ChainSide::Left, ChainSide::Tail}) {
      for (const auto& block : lane(side)) {
        if (block->type == ChainBlockType::INSERT || seen++ != position)
          continue;
        blockId = block->id;
        enabled = block->enabled;
      }
    }
  }
  if (blockId.empty())
    return false;  // path shorter than the mapped slot
  return setBlockParam(blockId, "enabled", enabled ? 0.0 : 1.0);
}

// ####################
// PER-BLOCK EQ
// ####################
bool TONE3000Processor::setBlockEqBand(const std::string& blockId, int bandIndex,
                                       const juce::var& bandVar) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type == ChainBlockType::INSERT)
    return false;
  if (!bandVar.isObject() || bandIndex < 0 || bandIndex >= BlockEq::kNumBands)
    return false;

  // A whole dot/slider drag coalesces into one undo step.
  pushChainHistory("eq:" + juce::String(blockId) + ":" + juce::String(bandIndex));

  if (!block->eq.setBandFromVar(bandIndex, bandVar))
    return false;

  // Band edits arrive at drag rate; converge pollers after the gesture ends.
  deferredRevisionBump();
  return true;
}

bool TONE3000Processor::setBlockEqEnabled(const std::string& blockId, bool enabled) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type == ChainBlockType::INSERT)
    return false;
  if (block->eq.isEnabled() == enabled)
    return true;

  pushChainHistory();
  block->eq.setEnabled(enabled);
  bumpChainRevision();
  return true;
}

bool TONE3000Processor::setBlockEqPre(const std::string& blockId, bool pre) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type == ChainBlockType::INSERT)
    return false;
  if (block->eq.isPre() == pre)
    return true;

  pushChainHistory();
  block->eq.setPre(pre);
  bumpChainRevision();
  return true;
}

bool TONE3000Processor::resetBlockEq(const std::string& blockId) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type == ChainBlockType::INSERT)
    return false;

  pushChainHistory();
  block->eq.resetToDefault();
  bumpChainRevision();
  return true;
}

bool TONE3000Processor::setBlockSpectrumEnabled(const std::string& blockId, bool enabled) {
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type == ChainBlockType::INSERT)
    return false;

  block->spectrum.setEnabled(enabled);
  return true;
}

juce::var TONE3000Processor::getBlockSpectrum(const std::string& blockId) {
  // getSpectrum does the FFT on this (message) thread over a lock-free ring,
  // so the chain lock is only held for the block lookup + analysis.
  juce::ScopedLock lock(chainMutex);
  ChainBlock* block = findBlockById(blockId);
  if (block == nullptr || block->type == ChainBlockType::INSERT)
    return {};

  return block->spectrum.getSpectrum();
}

void TONE3000Processor::disableAllBlockSpectrums() {
  juce::ScopedLock lock(chainMutex);
  for (auto& chain : lanes)
    for (auto& block : chain)
      block->spectrum.setEnabled(false);
}

void TONE3000Processor::setAccessToken(const juce::String& token, const juce::String& apiOrigin) {
  juce::ScopedLock lock(accessTokenMutex);
  accessToken = token;
  accessTokenOrigin = apiOrigin;
  DBG("TONE3000 access token updated (" << token.length() << " chars)");
}

juce::String TONE3000Processor::getAccessToken() const {
  juce::ScopedLock lock(accessTokenMutex);
  return accessToken;
}
