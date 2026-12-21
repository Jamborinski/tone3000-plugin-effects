// TileShot -- golden-screenshot tool for the gallery tiles.
//
// Renders ONE gallery tile with a deterministic fixture state straight into
// a juce::Image (same createComponentSnapshot path as UiTestbed --capture;
// no window is opened), so a layout change -- knob moved, label band
// collided, slot swapped -- shows up in the PNG before it shows up in a
// user's DAW. The approved baseline lives in goldens/ next to this file;
// approval is a human act (--regen), never CI. See docs/agents/ui-snapshots.md.
//
//   TileShot --list
//   TileShot --tile conv-full [--size 224] [--scale 2] [--out shot.png] [--ocr]
//   TileShot --golden shot.png goldens/conv-full.png [--tol 24] [--diff d.png]
//       exit 0: identical within tolerance
//       exit 1: mismatching pixels (bounds + % reported)
//       exit 2: usage / IO / size mismatch
//   TileShot --regen goldens/conv-full.png --from shot.png   (deliberate re-approval)
//
// Fixture states are built in code (no external files): the "loaded IR"
// kernels are the deterministic envelope below; the backend/session shape
// reuses the testbed fixtures (scenarios.json) exactly like --capture does.

#include <juce_gui_extra/juce_gui_extra.h>

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

#include "Compare.h"
#include "MockBackend.h"
#include "MockSession.h"
#include "model/ChainState.h"
#include "services/Services.h"
#include "views/gallery/EffectTile.h"
#include "views/gallery/GalleryGeometry.h"
#include "views/gallery/ToneTile.h"
#include "views/nodeview/NodeView.h"

namespace t3k::ui::testbed {

namespace {

// juce::var(ReferenceCountedObject*) is public (and owns: it incs the
// refcount); only the const-pointer overload is deleted, so keep the
// pointer non-const when we call it.
struct VarOfRef : juce::var {
  explicit VarOfRef(juce::ReferenceCountedObject* p) : juce::var(p) {}
};


// The deterministic fixture kernel -- a decaying exponential with a damped
// ~5 Hz bump across the first 150 ms (reads like a short plate; exact, no
// RNG, no file). L is the reference; R rides 14% below it so the stereo
// pair is legible in the plot; mono shots ship envL only.
juce::Array<juce::var> fixtureEnvelope(double seconds) {
  juce::Array<juce::var> env;
  const int points = 256;
  for (int i = 0; i < points; ++i) {
    const double t = seconds * i / (points - 1);
    const double bump = 0.25 * std::cos(2.0 * M_PI * 5.0 * t) * std::exp(-t / 0.15);
    env.add(juce::var(std::exp(-2.8 * t) * (1.0 + bump)));
  }
  return env;
}

juce::Array<juce::var> scaled(const juce::Array<juce::var>& in, double factor) {
  juce::Array<juce::var> out;
  for (int i = 0; i < in.size(); ++i)
    out.add(juce::var((double)in[i] * factor));
  return out;
}

// The backend { sampleRate, length, channels, envL, envR } shape
// (backend/Backend.h; length in SAMPLES -- the tile divides by the sample
// rate to read seconds).
juce::var fixtureKernel(double seconds, bool stereo) {
  const auto envL = fixtureEnvelope(seconds);
  auto* o = new juce::DynamicObject();
  o->setProperty("sampleRate", 48000.0);
  o->setProperty("length", 48000.0 * seconds);
  o->setProperty("channels", stereo ? 2 : 1);
  o->setProperty("envL", juce::var(envL));
  if (stereo)
    o->setProperty("envR", juce::var(scaled(envL, 0.86)));
  return VarOfRef(o);  // owning var; the deleted const* overload is avoided
}

constexpr const char* kFixtureIr = "NEVO - EMT 140, 1.5s.wav";

ChainItem convItem(bool loaded, double seconds, const char* name = kFixtureIr) {
  ChainItem item;
  item.blockId = "shot-conv";
  item.isInsert = false;
  item.isEffect = true;
  item.effectKind = "convolution";
  if (name != nullptr)
    item.convIrName = name;
  if (loaded) {
    item.convIrLoaded = true;
    item.convSeconds = seconds;
    item.convIrChannels = 2;  // the name line's " Stereo" readout
  }
  return item;
}

ChainItem effectItem(const juce::String& kind) {
  ChainItem item;
  item.blockId = "shot-" + kind.toStdString();
  item.isInsert = false;
  item.isEffect = true;
  item.effectKind = kind;
  return item;
}

ChainItem namItem(bool downloading) {
  ChainItem item;
  item.blockId = "shot-nam";
  item.isInsert = false;
  item.isEffect = false;  // isTone()
  item.tone.id = 1101;
  item.tone.title = "'02 Chime Combo Brilliant";
  item.tone.format = "nam";
  item.tone.models.push_back({21, "40W", juce::String()});
  item.tone.models.push_back({22, "25W", juce::String()});
  item.tone.modelsCount = 2;
  item.tone.a2ModelsCount = 2;
  item.activeModelId = downloading ? 22 : 21;
  item.loaded = !downloading;
  item.modelLoading = downloading;
  return item;
}

struct Shot {
  juce::String name;
  int size;
  juce::String state;
  std::function<ChainItem()> item;
  std::function<juce::var()> kernel;  // {} = the engine has no built kernel
  bool tone = false;
};

std::vector<Shot> shots() {
  const auto noKernel = [] { return juce::var(); };
  return {
      {"conv-full", gallery::kTileSize, "IR loaded (1.5 s stereo fixture kernel)",
       [] { return convItem(true, 1.5); }, [] { return fixtureKernel(1.5, true); }, false},
      {"conv-full-empty", gallery::kTileSize, "no IR built",
       [] { return convItem(false, 0.0, nullptr); }, noKernel, false},
      {"conv-full-long", gallery::kTileSize, "IR loaded at 4x length (6.0 s)",
       [] { return convItem(true, 6.0); }, [] { return fixtureKernel(6.0, true); }, false},
      {"conv-full-missing", gallery::kTileSize, "name set, engine has no IR (file missing)",
       [] { return convItem(false, 1.5); }, noKernel, false},
      {"conv-compact", gallery::kStereoTileSize, "stereo lanes (160 px), IR loaded",
       [] { return convItem(true, 1.5); }, [] { return fixtureKernel(1.5, true); }, false},
      {"conv-compact-mono", gallery::kStereoTileSize,
       "stereo lanes, MONO-IR kernel (one plot line)",
       [] { return convItem(true, 1.5); }, [] { return fixtureKernel(1.5, false); }, false},
      {"delay", gallery::kTileSize, "delay defaults (Digital/Ping)",
       [] { return effectItem("delay"); }, noKernel, false},
      {"ampTremolo", gallery::kTileSize,
       "amp tremolo defaults (Style rides the node-strip mode menu, not the face)",
       [] { return effectItem("ampTremolo"); }, noKernel, false},
      {"stress8", gallery::kTileSize,
       "Stress-8 defaults (faceplate icon; header carries the audio-character combo + GR meter)",
       [] { return effectItem("stress8"); }, noKernel, false},
      {"ampSpring", gallery::kTileSize,
       "Vintage Spring defaults (two-row face; header carries the PREAMP voice button + tank-model + mix-mode selects)",
       [] { return effectItem("ampspring"); }, noKernel, false},
      {"eptape", gallery::kTileSize,
       "EP Tape defaults (8x2 face; header carries the PREAMP popup + MODE combo -- the ERASE momentary is hidden per the 2026-12 tweak wave; the tape-head window under the title animates with the delay face -- the wobble is time-based, so goldens carry its phase)",
       [] { return effectItem("eptape"); }, noKernel, false},
      // Round-9 roster verification: the tank-model selector showing each new
      // variant name. The default tile carries Surf (slot 7 -- the factory
      // default since the Surf wave); the first three select the round-9
      // slots 4-6 and the Surf shot pins slot 7 explicitly so the rename is
      // visible in the header selector (the combo carries all eight names).
      {"ampSpring-glint", gallery::kTileSize,
       "Vintage Spring with the Glint tank selected (round-9 slot 4 -- selector shows the new name)",
       [] { auto i = effectItem("ampspring"); i.ampSpringModel = 4; return i; }, noKernel, false},
      {"ampSpring-tick", gallery::kTileSize,
       "Vintage Spring with the Tick tank selected (round-9 slot 5 -- selector shows the new name)",
       [] { auto i = effectItem("ampspring"); i.ampSpringModel = 5; return i; }, noKernel, false},
      {"ampSpring-tink", gallery::kTileSize,
       "Vintage Spring with the Tink tank selected (round-9 slot 6 -- selector shows the new name)",
       [] { auto i = effectItem("ampspring"); i.ampSpringModel = 6; return i; }, noKernel, false},
      {"ampSpring-surf", gallery::kTileSize,
       "Vintage Spring with the Surf tank selected (round-9 slot 7, the factory default -- selector shows the name)",
       [] { auto i = effectItem("ampspring"); i.ampSpringModel = 7; return i; }, noKernel, false},
      {"delay-shift", gallery::kTileSize, "delay shifted (Tape mode, 750 ms, Fb 65%)",
       [] {
         auto i = effectItem("delay");
         i.delayTimeMs = 750.0;
         i.delayFeedback = 0.65;
         i.delayMode = 1;
         return i;
       },
       noKernel, false},
      {"chorus", gallery::kTileSize, "chorus defaults", [] { return effectItem("chorus"); },
       noKernel, false},
      {"chorus-shift", gallery::kTileSize, "chorus shifted (6 Hz, depth 8 ms, saw)",
       [] {
         auto i = effectItem("chorus");
         i.chorusRateHz = 6.0;
         i.chorusDepthMs = 8.0;
         i.chorusWave = 2;
         return i;
       },
       noKernel, false},
      {"comp", gallery::kTileSize, "compressor defaults (VCA, KNEE)",
       [] { return effectItem("compressor"); }, noKernel, false},
      {"comp-shift", gallery::kTileSize, "compressor shifted (Opto -> CLIP, ratio 6, thr -12)",
       [] {
         auto i = effectItem("compressor");
         i.compMode = 2;
         i.compRatio = 6.0;
         i.compThresholdDb = -12.0;
         return i;
       },
       noKernel, false},
      {"fetComp", gallery::kTileSize, "FET Compressor defaults (8:1, -18 dB)",
       [] { return effectItem("fetCompressor"); }, noKernel, false},
      {"studioComp", gallery::kTileSize, "Studio Compressor defaults (OPTO mode)",
       [] { return effectItem("studioCompressor"); }, noKernel, false},
      {"studioComp-shift", gallery::kTileSize,
       "Studio Compressor shifted (DIGITAL mode, ratio 4, thr -18)",
       [] {
         auto i = effectItem("studioCompressor");
         i.studioCompressorMode = 6;
         i.studioCompressorRatio = 0.5;      // log 1..100 -> ~4:1
         i.studioCompressorThreshold = 0.7;  // ~-18 dB
         return i;
       },
       noKernel, false},
      {"studioChorus", gallery::kTileSize, "Studio Chorus defaults (mode 0)",
       [] { return effectItem("studioChorus"); }, noKernel, false},
      {"studioChorus-shift", gallery::kTileSize,
       "Studio Chorus shifted (mode 3, rate/depth up)",
       [] {
         auto i = effectItem("studioChorus");
         i.studioChorusMode = 3;
         i.studioChorusRate = 0.5;
         i.studioChorusDepth = 0.7;
         return i;
       },
       noKernel, false},
      {"uniMod", gallery::kTileSize, "Uni-Mod defaults (Chorus)",
       [] { return effectItem("uniMod"); }, noKernel, false},
      {"uniMod-fat", gallery::kTileSize,
       "Uni-Mod Fat on (defaults + uniModBig=1 -- the renamed Big toggle lit)",
       [] {
         auto i = effectItem("uniMod");
         i.uniModBig = 1;
         return i;
       }, noKernel, false},
      {"uniMod-shift", gallery::kTileSize,
       "Uni-Mod shifted (Vibrato, /2 on, intensity up)",
       [] {
         auto i = effectItem("uniMod");
         i.uniModMode = 1;
         i.uniModSpeedDiv2 = 1;
         i.uniModIntensity = 0.8;
         return i;
       },
       noKernel, false},
      {"fetComp-shift", gallery::kTileSize,
       "FET Compressor shifted (20:1, -6 dB re-base, sag 6 ms)",
       [] {
         auto i = effectItem("fetCompressor");
         i.fetRatio = 0.75;      // 20:1
         i.fetThreshold = 7.0 / 9.0;  // -6 dB (the 20:1 baseline)
         i.fetSag = 0.6;    // 6 ms
         return i;
       },
       noKernel, false},
      {"reverb", gallery::kTileSize, "reverb defaults (Plate)",
       [] { return effectItem("reverb"); }, noKernel, false},
      {"reverb-shift", gallery::kTileSize, "reverb shifted (Springs mode, 2400 ms decay)",
       [] {
         auto i = effectItem("reverb");
         i.reverbMode = 1;  // Springs (final order: Plate 0, Spring 1)
         i.reverbDecayMs = 2400.0;
         return i;
       },
       noKernel, false},
      {"springReverb", gallery::kTileSize, "spring reverb defaults",
       [] { return effectItem("springReverb"); }, noKernel, false},
      {"oceanReverb", gallery::kTileSize, "ocean reverb defaults",
       [] { return effectItem("oceanReverb"); }, noKernel, false},
      {"bbdDelay", gallery::kTileSize, "BBD delay defaults",
       [] { return effectItem("bbdDelay"); }, noKernel, false},
      {"studioDelay", gallery::kTileSize, "Studio Delay defaults (Digital, taps off)",
       [] { return effectItem("studioDelay"); }, noKernel, false},
      {"studioDelay-shift", gallery::kTileSize,
       "Studio Delay shifted (BBD mode, time/fb up)",
       [] {
         auto i = effectItem("studioDelay");
         i.studioDelayMode = 2;
         i.studioDelayTimeMs = 700.0;
         i.studioDelayFeedback = 0.65;
         return i;
       },
       noKernel, false},
      {"rackDelay", gallery::kTileSize, "Rack Delay defaults (vintage latch)",
       [] { return effectItem("rackDelay"); }, noKernel, false},
      {"nam", gallery::kTileSize, "NAM tone, model 40W loaded", [] { return namItem(false); },
       noKernel, true},
      {"nam-shift", gallery::kTileSize, "NAM tone, model 25W downloading (loading-dots state)",
       [] { return namItem(true); }, noKernel, true},
      // Wave / Volume (m07658 round): the 1-2 param faces. Wave default
      // level 0.25 (= -12 dBFS audition sine), shape 0 (sine); volume 0.5
      // = 0 dB.
      {"wave", gallery::kTileSize, "wave defaults (0.25 level, sine)",
       [] { return effectItem("wave"); }, noKernel, false},
      {"wave-shift", gallery::kTileSize, "wave shifted (0.9 level, square)",
       [] {
         auto i = effectItem("wave");
         i.waveLevel = 0.9;
         i.waveShape = 4;
         return i;
       },
       noKernel, false},
      {"volume", gallery::kTileSize, "volume default (0 dB)",
       [] { return effectItem("volume"); }, noKernel, false},
      {"volume-shift", gallery::kTileSize, "volume shifted (+12 dB)",
       [] {
         auto i = effectItem("volume");
         i.volume = 0.75;  // -24..+24 dB scale: 0.75 = +12 dB
         return i;
       },
       noKernel, false},
      // Echo Boost (the CycleToggle header row): the default shot shows the
      // block defaults (stored mode 2 = Tone Dark, load 0 = Style Vint, Link
      // off); the shifted shots walk each strip and the Link toggle. Stored
      // values only -- the tile owns the UI-side swap.
      {"echoBoost", gallery::kTileSize, "Echo Boost defaults (Tone Dark, Style Vint, Link off)",
       [] { return effectItem("echoBoost"); }, noKernel, false},
      {"echoBoost-tone-mid", gallery::kTileSize, "Tone strip on Mid (stored mode 1)",
       [] {
         auto i = effectItem("echoBoost");
         i.echoBoostMode = 1;
         return i;
       },
       noKernel, false},
      {"echoBoost-tone-bright", gallery::kTileSize, "Tone strip on Bright (stored mode 0)",
       [] {
         auto i = effectItem("echoBoost");
         i.echoBoostMode = 0;
         return i;
       },
       noKernel, false},
      {"echoBoost-style-vint", gallery::kTileSize, "Style strip on Vint (Tone held on Mid)",
       [] {
         auto i = effectItem("echoBoost");
         i.echoBoostMode = 1;
         i.echoBoostOutputLoad = 0;
         return i;
       },
       noKernel, false},
      {"echoBoost-style-mod", gallery::kTileSize, "Style strip on Mod (stored load 1)",
       [] {
         auto i = effectItem("echoBoost");
         i.echoBoostMode = 1;
         i.echoBoostOutputLoad = 1;
         return i;
       },
       noKernel, false},
      {"echoBoost-style-hifi", gallery::kTileSize, "Style strip on Hifi (stored load 2)",
       [] {
         auto i = effectItem("echoBoost");
         i.echoBoostMode = 1;
         i.echoBoostOutputLoad = 2;
         return i;
       },
       noKernel, false},
      {"echoBoost-link", gallery::kTileSize, "Link toggle on (trims mirrored)",
       [] {
         auto i = effectItem("echoBoost");
         i.echoBoostTrimLink = 1;
         return i;
       },
       noKernel, false},
      {"imperator", gallery::kTileSize, "Imperator defaults (Clip Soft, Supply 9V)",
       [] { return effectItem("imperator"); }, noKernel, false},
      {"imperator-shift", gallery::kTileSize, "Clip Hard + Supply 18V (non-default selects)",
       [] {
         auto i = effectItem("imperator");
         i.imperatorClipMode = 2;
         i.imperatorSupply = 2;
         return i;
       },
       noKernel, false},
      {"timotheos", gallery::kTileSize, "Timotheos defaults (Clip Open = stored 1, Supply 9V)",
       [] { return effectItem("timotheos"); }, noKernel, false},
      {"timotheos-hard", gallery::kTileSize, "Clip stored 0 (Hard, the LAST display cell)",
       [] {
         auto i = effectItem("timotheos");
         i.timotheosClip = 0;
         return i;
       },
       noKernel, false},
      {"timotheos-supply-18v", gallery::kTileSize, "Supply 18V selected (stored 2)",
       [] {
         auto i = effectItem("timotheos");
         i.timotheosSupply = 2;
         return i;
       },
       noKernel, false},
  };
}

const Shot* findShot(const std::vector<Shot>& all, const juce::String& name) {
  for (const auto& s : all)
    if (s.name == name)
      return &s;
  return nullptr;
}

// The one backend difference vs. MockBackend: TileShot drives the conv
// kernel itself (deterministic fixture per shot) instead of reading a live
// engine.
class ShotBackend : public MockBackend {
public:
  explicit ShotBackend(const juce::var& scenario) : MockBackend(scenario) {}
  void setConvPreview(const juce::var& v) { convPreview_ = v; }
  juce::var getConvPreview(const std::string&) override { return convPreview_; }

private:
  juce::var convPreview_;
};

// Services demands a Shell (the window that resizes for the chrome strips);
// a shot has no window, so the shell records nothing.
struct NoopShell : public Shell {
  void setExtraContentHeight(int, int) override {}
};

// The whole services stack kept alive for the duration of one shot.
struct ShotWorld {
  ShotBackend backend;
  MockSession session;
  NoopShell shell;
  UiPrefs prefs;
  Services services;

  ShotWorld(const juce::var& scenario, const juce::var& fixtures)
      : backend(scenario),
        session(scenario, fixtures),
        services(backend, session, shell, prefs, /*updateNotice*/ false) {}
  void setKernel(const juce::var& k) { backend.setConvPreview(k); }
  Services& get() { return services; }
};

}  // namespace

int runList() {
  std::cout << "TileShot tiles:" << std::endl;
  for (const auto& s : shots())
    std::cout << "  " << s.name.paddedRight(' ', 20) << s.size << " px -- " << s.state << std::endl;
  return 0;
}

int runTile(const juce::StringArray& a) {
  const auto cwd = juce::File::getCurrentWorkingDirectory();
  juce::File out;
  int size = 0;
  float scale = 2.0f;  // retina, like --capture
  bool ocr = false;
  for (int i = 2; i < a.size(); ++i) {
    if (a[i] == "--out" && i + 1 < a.size())
      out = cwd.getChildFile(a[++i]);
    else if (a[i] == "--size" && i + 1 < a.size())
      size = a[++i].getIntValue();
    else if (a[i] == "--scale" && i + 1 < a.size())
      scale = (float)a[++i].getDoubleValue();
    else if (a[i] == "--ocr")
      ocr = true;
  }

  // The spec must outlive its lookups: shots() is a temporary, so copy it
  // first and point into the local (a findShot over shots() would dangle).
  const auto all = shots();
  const auto* spec = findShot(all, a[1]);
  if (spec == nullptr) {
    std::cerr << "unknown tile '" << a[1] << "' (TileShot --list)" << std::endl;
    return 2;
  }
  if (size <= 0)
    size = spec->size;
  if (out == juce::File())
    out = cwd.getChildFile(spec->name + ".png");

  // The testbed fixtures give the mock backend/session the same shape
  // --capture runs with; everything the tiles read is deterministic and
  // nothing touches the network.
  juce::var root, scenario;
  const auto fixturesFile =
      juce::File(juce::String(T3K_TESTBED_FIXTURES)).getChildFile("scenarios.json");
  if (fixturesFile.existsAsFile()) {
    if (const auto parsed = juce::JSON::parse(fixturesFile.loadFileAsString()); !parsed.isVoid()) {
      root = parsed;
      if (const auto* scenes = parsed.getProperty("scenarios", juce::var()).getArray())
        if (scenes->size() > 0)
          scenario = scenes->getReference(0);  // var(var) copy; var(const RCO*) is deleted here
    }
  }
  if (scenario.isVoid()) {
    juce::DynamicObject empty;
    scenario = VarOfRef(&empty);
  }
  if (root.isVoid())
    root = scenario;

  ShotWorld world(scenario, root);
  world.setKernel(spec->kernel());
  const auto item = spec->item();

  // Put the tile's own block into the mock chain so the meter poll knows
  // it: meters keyed on the block id (the Studio Comp tile's GR meter,
  // MeterStore::blockGrId) then show the backend's frozen value in the
  // shot instead of the store's idle default. getChainState hands out live
  // references into the backend's chain (the runStrip pattern).
  if (item.isEffect) {
    const auto state = world.backend.getChainState(0);
    if (auto* blocks = state.getProperty("chain", juce::var()).getArray()) {
      juce::DynamicObject* o = new juce::DynamicObject();
      o->setProperty("blockId", juce::String(item.blockId));
      o->setProperty("kind", juce::String("effect"));
      o->setProperty("effectKind", juce::String(item.effectKind));
      blocks->add(VarOfRef(o));
    }
  }

  // --ocr: testbed-only high-contrast palette (pure black on pure white,
  // no alpha) for machine reading (Tesseract). Applied before the snapshot;
  // reset immediately after (see post-snapshot resetPalette) so nothing
  // downstream sees it. OCR renders are captures, never goldens.
  if (ocr)
    theme::applyPalette(theme::ocrPalette());

  juce::Component host;
  std::unique_ptr<GalleryTile> tile;
  if (spec->tone)
    tile = std::make_unique<ToneTile>(world.get(), item, size);
  else
    tile = std::make_unique<EffectTile>(world.get(), item, size);
  // Mirror GalleryLane's resync (setBlock after construction): without it the
  // tile keeps its constructor defaults and shots whose spec shifts a stored
  // value (the echoBoost strip walks) render the wrong state.
  if (auto* effect = dynamic_cast<EffectTile*>(tile.get())) effect->setBlock(item);
  tile->setBounds(0, 0, size, size);
  host.addAndMakeVisible(*tile);
  host.setSize(size, size);

  juce::MessageManager::getInstance()->runDispatchLoopUntil(400);  // async settle, like --capture
  const auto image = host.createComponentSnapshot(host.getLocalBounds(), true, scale);
  if (ocr)
    theme::resetPalette();

  out.deleteFile();
  juce::PNGImageFormat png;
  if (juce::FileOutputStream stream(out); !stream.openedOk()) {
    std::cerr << "cannot write " << out.getFullPathName() << std::endl;
    return 2;
  } else if (!png.writeImageToStream(image, stream)) {
    std::cerr << "PNG encode failed for " << out.getFullPathName() << std::endl;
    return 2;
  }
  std::cout << spec->name << " -> " << out.getFullPathName() << " (" << image.getWidth() << "x"
            << image.getHeight() << ")" << std::endl;
  return 0;
}

// --dump <tile>: every child control's bounds, for layout bugs. The pixels
// are the final word, but the component tree says WHERE each control actually
// is — the fastest way to find an overlap without squinting.
static juce::var shotFixtures(juce::var& rootOut) {
  juce::var scenario;
  const auto fixturesFile =
      juce::File(juce::String(T3K_TESTBED_FIXTURES)).getChildFile("scenarios.json");
  if (fixturesFile.existsAsFile()) {
    if (const auto parsed = juce::JSON::parse(fixturesFile.loadFileAsString()); !parsed.isVoid()) {
      rootOut = parsed;
      if (const auto* scenes = parsed.getProperty("scenarios", juce::var()).getArray())
        if (scenes->size() > 0)
          scenario = scenes->getReference(0);  // var(var) copy; var(const RCO*) is deleted here
    }
  }
  if (scenario.isVoid()) {
    juce::DynamicObject empty;
    scenario = VarOfRef(&empty);
  }
  if (rootOut.isVoid())
    rootOut = scenario;
  return scenario;
}
int runDump(const juce::StringArray& a) {
  if (a.size() < 2) {
    std::cout << "usage: TileShot --dump <tile> [--size N]\n";
    return 2;
  }
  // --size overrides the fixture's native size (the gallery only ships 224 /
  // 160, but resized() must hold at any width the lane can hand it).
  int size = 0;
  for (int i = 2; i < a.size(); ++i)
    if (a[i] == "--size" && i + 1 < a.size())
      size = a[++i].getIntValue();
  const auto all = shots();
  const auto* spec = findShot(all, a[1]);
  if (spec == nullptr) {
    std::cerr << "unknown tile '" << a[1] << "' (TileShot --list)" << std::endl;
    return 2;
  }
  if (size <= 0)
    size = spec->size;
  juce::var root;
  const auto scenario = shotFixtures(root);
  ShotWorld world(scenario, root);
  world.setKernel(spec->kernel());
  const auto item = spec->item();
  juce::Component host;
  std::unique_ptr<GalleryTile> tile;
  if (spec->tone)
    tile = std::make_unique<ToneTile>(world.get(), item, size);
  else
    tile = std::make_unique<EffectTile>(world.get(), item, size);
  tile->setBounds(0, 0, size, size);
  host.addAndMakeVisible(*tile);
  host.setSize(size, size);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(400);

  juce::String rep;
  std::function<void(juce::Component*, const juce::String&)> report =
      [&](juce::Component* c, const juce::String& indent) {
        juce::String tag = c->getName();
        if (tag.isEmpty())
          tag = c->getTitle();
        if (tag.isEmpty()) {
          auto* btn = dynamic_cast<juce::Button*>(c);
          if (btn != nullptr)
            tag = btn->getButtonText();
        }
        rep << indent << (tag.isEmpty() ? "(anon)" : tag)
            << "  @" << c->getX() << "," << c->getY() << "  " << c->getWidth() << "x" << c->getHeight()
            << (c->isVisible() ? "" : "  HIDDEN") << "\n";
        for (int i = 0; i < c->getNumChildComponents(); ++i)
          report(c->getChildComponent(i), indent + juce::String("  "));
      };
  report(tile.get(), juce::String());
  std::cout << rep.toStdString() << std::endl;
  return 0;
}

// runGolden / runRegen / TileShotApp continue the namespace t3k::ui::testbed

int runGolden(const juce::StringArray& a) {
  if (a.size() < 3) {
    std::cerr << "usage: TileShot --golden <candidate.png> <reference.png> [--tol N] [--diff d.png]"
              << std::endl;
    return 2;
  }
  const auto cwd = juce::File::getCurrentWorkingDirectory();
  int tolerance = 24;  // Compare's default: absorbs sub-pixel AA, not moved pixels
  juce::File diff;
  for (int i = 3; i < a.size(); ++i) {
    if (a[i] == "--tol" && i + 1 < a.size())
      tolerance = a[++i].getIntValue();
    else if (a[i] == "--diff" && i + 1 < a.size())
      diff = cwd.getChildFile(a[++i]);
  }
  const auto reference = cwd.getChildFile(a[2]);
  const auto candidate = cwd.getChildFile(a[1]);

  auto result = comparePngFiles(reference, candidate, diff == juce::File() ? juce::File() : diff);
  if (!result.ok) {
    std::cerr << "FAIL  " << result.error << std::endl;
    return 2;
  }
  const auto b = result.diffBounds();
  std::cout << juce::String::formatted(
                    "%d px mismatched of %dx%d (%.3f%%) | diff region (%d,%d)-(%d,%d) | "
                    "worst 64px tile %.1f%% at (%d,%d)",
                    static_cast<int>(result.mismatched), result.width, result.height,
                    result.mismatchPercent(), b.x0, b.y0, b.x1, b.y1, result.worstTilePercent,
                    result.worstTile.x, result.worstTile.y)
               << std::endl;
  if (result.mismatched > 0) {
    if (diff != juce::File())
      std::cout << "diff image: " << diff.getFullPathName() << std::endl;
    std::cout << "FAIL" << std::endl;
    return 1;
  }
  std::cout << "PASS" << std::endl;
  return 0;
}

int runRegen(const juce::StringArray& a) {
  juce::File golden;
  juce::File source;
  for (int i = 1; i < a.size(); ++i) {  // the golden's position is a[1]
    if (a[i] == "--from" && i + 1 < a.size())
      source = juce::File::getCurrentWorkingDirectory().getChildFile(a[++i]);
    else if (a[i] != "--regen" && golden == juce::File())
      golden = juce::File::getCurrentWorkingDirectory().getChildFile(a[i]);
  }
  if (golden == juce::File() || source == juce::File() || !source.existsAsFile()) {
    std::cerr << "usage: TileShot --regen <golden.png> --from <shot.png>" << std::endl;
    return 2;
  }
  if (golden == source) {
    std::cerr << "refusing to regen onto its own source" << std::endl;
    return 2;
  }
  golden.getParentDirectory().createDirectory();
  golden.deleteFile();
  if (!source.copyFileTo(golden)) {
    std::cerr << "copy failed: " << golden.getFullPathName() << std::endl;
    return 2;
  }
  std::cout << "golden re-approved: " << golden.getFullPathName() << std::endl;
  std::cout << "(deliberate act -- review the pixels before committing; --regen never runs in CI)"
            << std::endl;
  return 0;
}

// --strip <kind>: render the NODE VIEW's parameter strip for a one-block
// chain of <kind> (delay|chorus|tremolo|compressor|reverb|convolution|wave|tone)
// and snapshot it. The parity capture pairs this with the matching gallery
// tile (--tile) so a knob present in one and missing in the other is
// visible side by side.
int runStrip(const juce::StringArray& a) {
  const auto cwd = juce::File::getCurrentWorkingDirectory();
  juce::File out;
  float scale = 2.0f;
  int width = 920;
  int stripMode = -1;
  // --gr <dB>: the frozen Studio Compressor gain reduction the strip's GR
  // bar shows (the mock backend's default 14 dB mid-compression state;
  // --gr 0 = the rest state).
  double shotGrDb = 14.0;
  // --set param=value (repeatable): seed a block param AFTER the block is
  // added (e.g. rackDelayVint=0 for the Vint-off strip shot). The mock
  // backend does not run the engine latch re-seed, so shots that mirror a
  // post-latch state must seed the whole set (vint + rate48/bits/high).
  std::vector<std::pair<juce::String, double>> sets;
  for (int i = 2; i < a.size(); ++i) {
    if (a[i] == "--out" && i + 1 < a.size())
      out = cwd.getChildFile(a[++i]);
    else if (a[i] == "--scale" && i + 1 < a.size())
      scale = (float)a[++i].getDoubleValue();
    else if (a[i] == "--width" && i + 1 < a.size())
      width = a[++i].getIntValue();
    else if (a[i] == "--mode" && i + 1 < a.size())
      stripMode = a[++i].getIntValue();
    else if (a[i] == "--gr" && i + 1 < a.size())
      shotGrDb = a[++i].getDoubleValue();
    else if (a[i] == "--set" && i + 1 < a.size()) {
      const juce::String kv = a[++i];
      const juce::String p = kv.upToFirstOccurrenceOf("=", false, false);
      const double v =
          kv.fromFirstOccurrenceOf("=", false, false).getDoubleValue();
      if (p.isNotEmpty())
        sets.emplace_back(p, v);
    }
  }
  const juce::String kind = a[1];
  if (out == juce::File())
    out = cwd.getChildFile("strip-" + kind + ".png");

  // One-block chain scenario (like node-knob-change's shape).
  juce::var root, scenario;
  const auto fixturesFile =
      juce::File(juce::String(T3K_TESTBED_FIXTURES)).getChildFile("scenarios.json");
  if (fixturesFile.existsAsFile()) {
    if (const auto parsed = juce::JSON::parse(fixturesFile.loadFileAsString()); !parsed.isVoid())
      root = parsed;
  }
  juce::DynamicObject empty;
  scenario = VarOfRef(&empty);
  if (root.isVoid())
    root = scenario;

  ShotWorld world(scenario, root);
  world.backend.setShotGrDb(shotGrDb);
  // Seed a left lane with exactly one block of the requested kind, then
  // select it so the strip builds its knobs.
  auto putProp = [](juce::DynamicObject& o, const char* k, juce::var v) { o.setProperty(k, v); };
  const bool tone = (kind == "tone");
  if (tone) {
    const juce::var state = world.backend.getChainState(0);
    auto* blocks = state.getProperty("chain", juce::var()).getArray();
    if (blocks != nullptr) {
      juce::DynamicObject* o = new juce::DynamicObject();
      putProp(*o, "blockId", juce::String("shot-tone"));
      putProp(*o, "kind", juce::String("insert"));
      blocks->clear();
      blocks->add(VarOfRef(o));
    }
  } else {
    const std::string id = world.backend.addEffectBlock(kind, "left", 0);
    if (id.empty()) {
      std::cerr << "could not add a " << kind.toStdString() << " block" << std::endl;
      return 2;
    }
    if (stripMode >= 0)
      world.backend.setBlockParam(id, "studioCompressorMode", (double)stripMode);
    for (const auto& [p, v] : sets)
      world.backend.setBlockParam(id, p, v);
  }

  nodeview::NodeView view(world.get());
  view.setSize(width, 560);  // grid up top, strip docked along the bottom
  jassert(view.nodeViewActive());
  view.setNodeView(true);
  // Select the single block (tone: the insert; effect: the effect).
  const juce::var state = world.backend.getChainState(0);
  const auto* lane = state.getProperty("chain", juce::var()).getArray();
  juce::String sel;
  if (lane != nullptr && lane->size() > 0)
    sel = lane->getReference(0)["blockId"].toString();
  view.selectBlockForShot(sel.toStdString());

  juce::Component host;
  host.addAndMakeVisible(view);
  host.setSize(width, 560);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(600);  // async settle

  // Snapshot the strip's region: the NodeView is grid + strip, so capture
// the whole view (the parity artefact includes the mode/type head rows —
// task #8's menu-offset bug is visible there too).
  juce::Rectangle<int> snapB(0, 0, width, 560);
  const auto image = host.createComponentSnapshot(snapB, true, scale);
  out.deleteFile();
  juce::PNGImageFormat png;
  if (juce::FileOutputStream stream(out); !stream.openedOk()) {
    std::cerr << "cannot write " << out.getFullPathName() << std::endl;
    return 2;
  } else if (!png.writeImageToStream(image, stream)) {
    std::cerr << "PNG encode failed for " << out.getFullPathName() << std::endl;
    return 2;
  }
  const auto labels = view.stripKnobLabelsForShot();
  std::cout << kind << " strip -> " << out.getFullPathName() << " (" << image.getWidth()
            << "x" << image.getHeight() << ")"
            << " | knobs(" << labels.size() << "): ";
  for (int i = 0; i < labels.size(); ++i)
    std::cout << (i > 0 ? " " : "") << labels[i].toStdString();
  std::cout << std::endl;
  return 0;
}

// The ghost paints in the root's overlay layer — a minimal OverlayHost that
// owns a full-size overlay on top of its content (SelfTests.cpp:1714 pattern).
struct DragHost : juce::Component, t3k::ui::OverlayHost {
  juce::Component overlay;
  DragHost() {
    overlay.setBounds(getLocalBounds());
    addAndMakeVisible(overlay);
  }
  juce::Component& overlayLayer() override { return overlay; }
};

// --strip-drag: render the NODE VIEW with a REAL mid-drag gesture held
// (clone ghost + drop-target highlight + displacement cascade all live) and
// snapshot it — the m01463 visual verification of the drag previews.
// Usage: TileShot --strip-drag --from <cell> --to <cell> [--out f.png] [--scale N] [--width W]
// The grid is seeded with a 4-block lane: comp, chorus, delay, reverb.
int runStripDrag(const juce::StringArray& a) {
  const auto cwd = juce::File::getCurrentWorkingDirectory();
  juce::File out;
  float scale = 2.0f;
  int width = 920;
  int from = 0, to = 3;
  for (int i = 1; i < a.size(); ++i) {
    if (a[i] == "--out" && i + 1 < a.size())
      out = cwd.getChildFile(a[++i]);
    else if (a[i] == "--scale" && i + 1 < a.size())
      scale = (float)a[++i].getDoubleValue();
    else if (a[i] == "--width" && i + 1 < a.size())
      width = a[++i].getIntValue();
    else if (a[i] == "--from" && i + 1 < a.size())
      from = a[++i].getIntValue();
    else if (a[i] == "--to" && i + 1 < a.size())
      to = a[++i].getIntValue();
  }
  if (out == juce::File()) out = cwd.getChildFile("strip-drag.png");

  juce::DynamicObject empty;
  const juce::var scenario = VarOfRef(&empty);
  ShotWorld world(scenario, scenario);
  const auto kinds = juce::StringArray{"compressor", "chorus", "delay", "reverb"};
  int pos = 0;
  for (const auto& k : kinds)
    if (world.backend.addEffectBlock(k, "left", pos++).empty()) {
      std::cerr << "could not seed the " << k.toStdString() << " block" << std::endl;
      return 2;
    }

  DragHost host;
  nodeview::NodeView view(world.get());
  view.setSize(width, 560);  // grid up top, room for the overlay on top
  host.addChildComponent(view);
  host.addAndMakeVisible(view);
  host.setSize(width, 560);
  view.setNodeView(true);
  // The ghost paints in the overlay layer — it must be the TOPMOST child and
  // bound exactly to the view (the overlay was sized before the host had its
  // real bounds); a drag held over cell `to` needs 1:1 coordinates.
  host.overlay.setBounds(view.getLocalBounds());
  host.overlay.toFront(true);
  // Select the dragged block first: the docked strip (name/mode/power +
  // knobs) is only visible with a selection — the mid-drag state is anchored
  // by it (same as runStrip).
  {
    const juce::var state = world.backend.getChainState(0);
    const auto* lane = state.getProperty("chain", juce::var()).getArray();
    if (lane != nullptr && lane->size() > 0)
      view.selectBlockForShot(lane->getReference(0)["blockId"].toString().toStdString());
  }
  juce::MessageManager::getInstance()->runDispatchLoopUntil(600);  // async settle

  view.beginDragFromShot(from, to);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(200);  // paints land
  std::cout << "drag state: " << view.dragStateForShot().toStdString() << std::endl;

  const auto image = host.createComponentSnapshot(host.getLocalBounds(), true, scale);
  out.deleteFile();
  juce::PNGImageFormat png;
  if (juce::FileOutputStream stream(out); !stream.openedOk()) {
    std::cerr << "cannot write " << out.getFullPathName() << std::endl;
    return 2;
  } else if (!png.writeImageToStream(image, stream)) {
    std::cerr << "PNG encode failed for " << out.getFullPathName() << std::endl;
    return 2;
  }
  view.endDragFromShot();
  std::cout << "strip-drag (" << from << "->" << to << ") -> " << out.getFullPathName()
            << " (" << image.getWidth() << "x" << image.getHeight() << ")" << std::endl;
  return 0;
}

// --strip-menu: render the NODE VIEW with the strip's MODE menu open and
// snapshot it — the m00157 item-9 verification (menu anchored at the mode
// button, no bullets/checkmarks, per-entry hover description).
// Usage: TileShot --strip-menu [--kind reverb|delay|compressor] [--out f.png]
//        [--scale N] [--width W]
int runStripMenu(const juce::StringArray& a) {
  const auto cwd = juce::File::getCurrentWorkingDirectory();
  juce::File out;
  float scale = 2.0f;
  int width = 920;
  juce::String kind = "reverb";
  int mode = -1;  // --mode: seed this reverb mode (type-menu shots need 5)
  for (int i = 1; i < a.size(); ++i) {
    if (a[i] == "--out" && i + 1 < a.size())
      out = cwd.getChildFile(a[++i]);
    else if (a[i] == "--scale" && i + 1 < a.size())
      scale = (float)a[++i].getDoubleValue();
    else if (a[i] == "--width" && i + 1 < a.size())
      width = a[++i].getIntValue();
    else if (a[i] == "--kind" && i + 1 < a.size())
      kind = a[++i];
    else if (a[i] == "--mode" && i + 1 < a.size())
      mode = a[++i].getIntValue();
  }
  if (out == juce::File()) out = cwd.getChildFile("strip-menu.png");

  juce::DynamicObject empty;
  const juce::var scenario = VarOfRef(&empty);
  ShotWorld world(scenario, scenario);
  if (world.backend.addEffectBlock(kind, "left", 0).empty()) {
    std::cerr << "could not seed the " << kind.toStdString() << " block"
              << std::endl;
    return 2;
  }

  DragHost host;
  nodeview::NodeView view(world.get());
  view.setSize(width, 560);
  host.addChildComponent(view);
  host.addAndMakeVisible(view);
  host.setSize(width, 560);
  view.setNodeView(true);
  host.overlay.setBounds(view.getLocalBounds());
  host.overlay.toFront(true);
  {
    const juce::var state = world.backend.getChainState(0);
    const auto* lane = state.getProperty("chain", juce::var()).getArray();
    if (lane != nullptr && lane->size() > 0)
      view.selectBlockForShot(lane->getReference(0)["blockId"].toString().toStdString());
  }
  if (mode >= 0) {
    const juce::var st2 = world.backend.getChainState(0);
    const auto* lane2 = st2.getProperty("chain", juce::var()).getArray();
    const juce::String mid = lane2->getReference(0)["blockId"].toString().toStdString();
    world.backend.setBlockParam(mid.toStdString(), kind == "compressor" ? "compMode" : "reverbMode", mode);
  }
  juce::MessageManager::getInstance()->runDispatchLoopUntil(600);  // settle

  const bool typeMenu = [&] {
    for (int i = 1; i < a.size(); ++i)
      if (a[i] == "--type") return true;
    return false;
  }();
  if (typeMenu) view.openTypeMenuForShot(); else view.openModeMenuForShot();
  juce::MessageManager::getInstance()->runDispatchLoopUntil(200);  // menu paints

  const auto image = host.createComponentSnapshot(host.getLocalBounds(), true, scale);
  out.deleteFile();
  juce::PNGImageFormat png;
  if (juce::FileOutputStream stream(out); !stream.openedOk()) {
    std::cerr << "cannot write " << out.getFullPathName() << std::endl;
    return 2;
  } else if (!png.writeImageToStream(image, stream)) {
    std::cerr << "PNG encode failed for " << out.getFullPathName() << std::endl;
    return 2;
  }
  std::cout << "strip-menu (" << kind.toStdString() << ") -> "
            << out.getFullPathName() << " (" << image.getWidth() << "x"
            << image.getHeight() << ")" << std::endl;
  return 0;
}

// --strip-cycle: render the NODE VIEW across a SEQUENCE of kinds in one
// process -- the kind-switch header-toggle leak check. Seeds one block per
// kind (in order), selects each in turn, and snapshots after every selection
// (<prefix>-<i>-<kind>.png). refreshModeLine hides tapA..tapE + tapeSync by
// default and each kind's branch re-shows only its own set, so switching
// studioDelay -> rackDelay -> studioDelay must leave exactly the T1-T4 taps
// on the way back -- no foreign header buttons bleeding through.
// Usage: TileShot --strip-cycle <kind> [<kind>...] [--out-prefix P] [--scale N] [--width W]
int runStripCycle(const juce::StringArray& a) {
  const auto cwd = juce::File::getCurrentWorkingDirectory();
  float scale = 2.0f;
  int width = 920;
  juce::String prefix = "strip-cycle";
  juce::StringArray kinds;
  for (int i = 1; i < a.size(); ++i) {
    if (a[i] == "--out-prefix" && i + 1 < a.size())
      prefix = a[++i];
    else if (a[i] == "--scale" && i + 1 < a.size())
      scale = (float)a[++i].getDoubleValue();
    else if (a[i] == "--width" && i + 1 < a.size())
      width = a[++i].getIntValue();
    else if (!a[i].startsWith("--"))
      kinds.add(a[i]);
  }
  if (kinds.size() < 2) {
    std::cerr << "--strip-cycle needs at least 2 kinds" << std::endl;
    return 2;
  }

  juce::DynamicObject empty;
  const juce::var scenario = VarOfRef(&empty);
  ShotWorld world(scenario, scenario);
  juce::StringArray ids;
  for (int i = 0; i < kinds.size(); ++i) {
    const auto id = world.backend.addEffectBlock(kinds[i], "left", i);
    if (id.empty()) {
      std::cerr << "could not add a " << kinds[i].toStdString() << " block"
                << std::endl;
      return 2;
    }
    ids.add(id);
  }

  nodeview::NodeView view(world.get());
  view.setSize(width, 560);
  juce::Component host;
  host.addAndMakeVisible(view);
  host.setSize(width, 560);
  view.setNodeView(true);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(600);  // settle

  int code = 0;
  for (int i = 0; i < kinds.size(); ++i) {
    view.selectBlockForShot(ids[i].toStdString());
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);  // strip rebuild
    const auto image = host.createComponentSnapshot(juce::Rectangle<int>(0, 0, width, 560), true, scale);
    auto out = cwd.getChildFile(prefix + "-" + juce::String(i) + "-" + kinds[i] + ".png");
    out.deleteFile();
    juce::PNGImageFormat png;
    juce::FileOutputStream stream(out);
    if (!stream.openedOk() || !png.writeImageToStream(image, stream)) {
      std::cerr << "cannot write " << out.getFullPathName() << std::endl;
      code = 2;
      break;
    }
    std::cout << "strip-cycle[" << i << "] " << kinds[i].toStdString() << " -> "
              << out.getFullPathName() << " (" << image.getWidth() << "x"
              << image.getHeight() << ")" << std::endl;
  }
  return code;
}

// --add-menu: render the NODE VIEW with the empty-slot ADD menu open and a
// category's submenu expanded, at a non-1.0 root scale -- the pixel
// verification that a nested submenu stays centered on its trigger row at
// the real window scale (the m-menu-fix3 top-alignment bug). The overlay and
// the node view are both children of a root scaled by --root-scale, exactly
// like NativeEditor -> PluginRoot; a regression to anchoring the submenu on
// the menu's top-left offsets it by the row's within-menu offset, magnified
// by that scale.
// Usage: TileShot --add-menu [--cell N] [--cat C] [--scale N] [--root-scale S]
//        [--width W] [--out f.png]
int runAddMenu(const juce::StringArray& a) {
  const auto cwd = juce::File::getCurrentWorkingDirectory();
  juce::File out;
  float scale = 2.0f;    // capture resolution
  int width = 1024;      // design px (the node view's width)
  int cell = 1;          // the empty slot to open from (near the top)
  int cat = 4;           // Dynamics
  float rootScale = 2.0f;  // the fit scale (the real window's width / 1024)
  for (int i = 1; i < a.size(); ++i) {
    if (a[i] == "--out" && i + 1 < a.size())
      out = cwd.getChildFile(a[++i]);
    else if (a[i] == "--scale" && i + 1 < a.size())
      scale = (float)a[++i].getDoubleValue();
    else if (a[i] == "--width" && i + 1 < a.size())
      width = a[++i].getIntValue();
    else if (a[i] == "--cell" && i + 1 < a.size())
      cell = a[++i].getIntValue();
    else if (a[i] == "--cat" && i + 1 < a.size())
      cat = a[++i].getIntValue();
    else if (a[i] == "--root-scale" && i + 1 < a.size())
      rootScale = (float)a[++i].getDoubleValue();
  }
  if (out == juce::File()) out = cwd.getChildFile("add-menu.png");

  // The overlay + the node view are both children of a root scaled by
  // --root-scale, mirroring NativeEditor -> PluginRoot -> overlay_ + node view.
  struct ScaledDragHost : juce::Component, t3k::ui::OverlayHost {
    juce::Component root;
    juce::Component overlay;
    ScaledDragHost() {
      root.setBounds(getLocalBounds());
      overlay.setBounds(root.getLocalBounds());
      root.addAndMakeVisible(overlay);
      addAndMakeVisible(root);
    }
    juce::Component& overlayLayer() override { return overlay; }
  };

  juce::DynamicObject empty;
  const juce::var scenario = VarOfRef(&empty);
  ShotWorld world(scenario, scenario);
  if (world.backend.addEffectBlock("compressor", "left", 0).empty()) {
    std::cerr << "could not seed the compressor block" << std::endl;
    return 2;
  }

  ScaledDragHost host;
  nodeview::NodeView view(world.get());
  view.setSize(width, 560);
  view.setNodeView(true);
  host.root.addChildComponent(view);
  host.root.addAndMakeVisible(view);
  host.setSize(juce::roundToInt(width * rootScale), juce::roundToInt(560 * rootScale));
  host.root.setBounds(0, 0, width, 560);
  host.root.setTransform(juce::AffineTransform::scale(rootScale));
  host.overlay.setBounds(view.getLocalBounds());
  host.overlay.toFront(true);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(600);  // settle

  view.openAddMenuForShot(cell, cat);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(200);  // menu paints

  const auto image = host.createComponentSnapshot(host.getLocalBounds(), true, scale);
  out.deleteFile();
  juce::PNGImageFormat png;
  if (juce::FileOutputStream stream(out); !stream.openedOk()) {
    std::cerr << "cannot write " << out.getFullPathName() << std::endl;
    return 2;
  } else if (!png.writeImageToStream(image, stream)) {
    std::cerr << "PNG encode failed" << std::endl;
    return 2;
  }
  std::cout << "add-menu (cell " << cell << " cat " << cat << " rootScale "
            << rootScale << ") -> " << out.getFullPathName() << " ("
            << image.getWidth() << "x" << image.getHeight() << ")" << std::endl;
  return 0;
}

class TileShotApp : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "TileShot"; }
  const juce::String getApplicationVersion() override { return "1.0"; }
  bool moreThanOneInstanceAllowed() override { return true; }

  void initialise(const juce::String& commandLine) override {
    int code = 2;
    const auto args = juce::StringArray::fromTokens(commandLine, true);
    if (args.size() >= 2 && args[0] == "--tile")
      code = runTile(args);
    else if (args.size() >= 3 && args[0] == "--golden")
      code = runGolden(args);
    else if (args.size() >= 2 && args[0] == "--regen")
      code = runRegen(args);
    else if (args.size() >= 2 && args[0] == "--dump")
      code = runDump(args);
    else if (args.size() >= 2 && args[0] == "--strip")
      code = runStrip(args);
    else if (args.size() >= 2 && args[0] == "--strip-drag")
      code = runStripDrag(args);
    else if (args.size() >= 2 && args[0] == "--strip-menu")
      code = runStripMenu(args);
    else if (args.size() >= 2 && args[0] == "--strip-cycle")
      code = runStripCycle(args);
    else if (args.size() >= 2 && args[0] == "--add-menu")
      code = runAddMenu(args);
    else if (args.size() == 1 && args[0] == "--list")
      code = runList();
    else
      std::cerr << "TileShot --list | --tile <name> [--size 224] [--scale 2] [--out f.png] [--ocr]\n"
                   "          --dump <name>          (child-control bounds, for layout bugs)\n"
                   "          --strip <kind> [--out f.png] [--scale N] [--width W]   (node strip for <kind>)\n"
                   "          --strip-drag --from N --to M [--out f.png]            (mid-drag ghost + cascade)\n"
                   "          --strip-menu [--kind reverb|delay|compressor] [--out f.png]  (mode menu open)\n"
                   "          --golden <candidate> <reference> [--tol N] [--diff d.png]\n"
                   "          --regen <golden> --from <shot>\n"
              << std::endl;
    setApplicationReturnValue(code);
    quit();
  }
  void shutdown() override {}
};

}  // namespace t3k::ui::testbed

START_JUCE_APPLICATION(t3k::ui::testbed::TileShotApp)
