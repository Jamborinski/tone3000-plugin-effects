// Chain-wiring regression pins for the three drive blocks added with
// Imperator / Timotheos / EchoBoost (2026-12 wave). The engine-level suites
// (imperator_tests / timotheos_tests / echoboost_tests) construct the DSP
// objects directly and never cross the processor wiring, so two bug classes
// shipped past them and crashed/dead-ended the standalone UI:
//
//   1. KnobScale faces must return STABLE references. echoBoostVolume()
//      originally returned a reference to a local KnobScale (the only
//      non-static face in KnobScale.h): paramsFor() binds the pointer into
//      the tile's knobs, so every use-after-return read freed stack memory --
//      the "enabling Echo Boost crashes the app" standalone bug. The address
//      check below pins the whole face family against that bug class.
//   2. Every effect param must be on setBlockParam's isEffectParam whitelist
//      (ProcessorChain.cpp). The six echoBoost* params were missing, so
//      setBlockParam rejected EVERY EchoBoost knob write with "unknown
//      param" while the tile stayed optimistic -- dead knobs. The
//      EchoBoostChainWiring test drives the exact UI path (addEffectBlock ->
//      setBlockParam -> getChainState) for all six and asserts acceptance.
//   3. prepare() must prime the engine from the stored params: a freshly
//      added block lands prepared-and-enabled with NO setBlockParam write
//      ever touching it (ProcessorChain only re-arms Reverb/Wave/Volume
//      after the splice), so an effect whose prepare() skipped setParams ran
//      its first pass on the header member inits. EchoBoost did exactly that
//      (bypassed input LPF, 1 M load, wrong shelf) until the fix; the
//      DriveChainPriming test pins fresh-add == handler-primed for all three.
//
// The knob test-drive matrices below cross the real processor path for EVERY
// param of the three new blocks: setBlockParam accepts -> getChainState
// stores -> processBlock responds measurably between extremes, on a fixed
// probe signal (1 kHz + 6 kHz + decaying click) so knobs are comparable
// across renders. Continuous knobs pin monotonic sweeps; discrete selects pin
// per-position behavioral differences; level knobs must attenuate; nothing
// may go silent at noon and nothing may produce NaN. Operating points are
// per-knob and documented inline (e.g. the Imperator drive sweep runs quiet
// because stage 2's fixed x22 gain pins the rails at hot levels -- the same
// convention imperator_tests.cpp DriveRaisesHarmonics uses).
#include "Processor.h"
#include "KnobScale.h"

#include <cmath>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace scales = t3k::ui::scales;
using t3k::ui::knobToStored;
using t3k::ui::knobFromStored;

// The params object of the FIRST chain item in getChainState, or void.
juce::var paramsOf(const juce::var& state, int index) {
  juce::var chain = state;
  if (chain.getDynamicObject() != nullptr)
    chain = chain.getDynamicObject()->getProperty("chain");
  if (!chain.isArray() || index < 0 || index >= chain.size())
    return {};
  const auto item = chain[index].getDynamicObject();
  if (item == nullptr)
    return {};
  return item->getProperty("params");
}

double paramOf(const juce::var& state, int index, const char* param) {
  const auto p = paramsOf(state, index);
  return p.getDynamicObject() != nullptr
             ? p.getDynamicObject()->getProperty(param).toString().getDoubleValue()
             : -12345.0;
}

void renderBlocks(TONE3000Processor& proc, int nBlocks) {
  juce::AudioBuffer<float> buf(2, 512);
  juce::MidiBuffer midi;
  for (int b = 0; b < nBlocks; ++b) {
    buf.clear();
    for (int i = 0; i < 512; ++i)
      buf.setSample(0, i, 0.2f * std::sin(0.05f * (i + b) * (b + 1)));
    proc.processBlock(buf, midi);
    for (int ch = 0; ch < 2; ++ch)
      for (int i = 0; i < 512; ++i)
        ASSERT_TRUE(std::isfinite(buf.getSample(ch, i)))
            << "non-finite output ch=" << ch << " i=" << i << " blk=" << b;
  }
}

// --- Chain-level probe rig (the knob test-drive) ---------------------------
//
// Every measurement below crosses the REAL processor path the UI uses:
// setBlockParam (the exact write a knob / toggle / cycle strip performs) ->
// getChainState (what the tile resyncs from) -> processBlock (what the
// speaker hears). The probe signal is FIXED for every measurement so knobs
// are comparable across renders:
//
//   - 1 kHz fundamental (amp 0.25): level + THD (H2/H3) measurements,
//   - 6 kHz probe tone (amp 0.05): HF-shelf measurements (tone / presence /
//     EchoBoost mode),
//   - a deterministic decaying click every 4096 samples: transient response.
//
// 188 blocks (96256 samples ~ 2 s) are rendered; the analysis window is the
// last 9600 samples (0.2 s = integer cycles at 1/2/3/6 kHz), leaving ~1.8 s
// of settling for the wet fade (25 ms), the EchoBoost volume smoother
// (~100 ms) and the de-zipper ramps.

constexpr int kProbeBlocks = 188;
constexpr int kProbeWindow = 9600;

void fillProbe(juce::AudioBuffer<float>& buf, int sampleBase, double scale = 1.0) {
  const double pi2 = 2.0 * juce::MathConstants<double>::pi;
  for (int i = 0; i < buf.getNumSamples(); ++i) {
    const int n = sampleBase + i;
    const double t = n / 48000.0;
    double s = scale * (0.25 * std::sin(pi2 * 1000.0 * t) +
               0.05 * std::sin(pi2 * 6000.0 * t));
    const int k = n % 4096;
    if (k < 32)  // deterministic transient click (broadband, decaying)
      s += scale * 0.4 * std::exp(-k / 6.0) * ((k % 2) ? -1.0 : 1.0);
    buf.setSample(0, i, (float)s);
    buf.setSample(1, i, (float)s);
  }
}

struct ProbeMetrics {
  double h1 = 0.0, h2 = 0.0, h3 = 0.0, hf = 0.0;  // correlation amplitudes
  double rms = 0.0, peak = 0.0;
  bool finite = true;
  double thd() const { return h1 > 1e-12 ? std::hypot(h2, h3) / h1 : 0.0; }
};

ProbeMetrics measureProbe(const std::vector<float>& out) {
  ProbeMetrics m;
  const int from = (int)out.size() - kProbeWindow;
  const double pi2 = 2.0 * juce::MathConstants<double>::pi;
  double s1 = 0, c1 = 0, s2 = 0, c2 = 0, s3 = 0, c3 = 0, sh = 0, chh = 0,
         sum = 0;
  for (int i = from; i < (int)out.size(); ++i) {
    const double x = out[(size_t)i];
    const double t = i / 48000.0;
    if (!std::isfinite(x)) m.finite = false;
    sum += x * x;
    const double w1 = pi2 * 1000.0 * t;
    s1 += x * std::sin(w1);
    c1 += x * std::cos(w1);
    s2 += x * std::sin(2.0 * w1);
    c2 += x * std::cos(2.0 * w1);
    s3 += x * std::sin(3.0 * w1);
    c3 += x * std::cos(3.0 * w1);
    const double wh = pi2 * 6000.0 * t;
    sh += x * std::sin(wh);
    chh += x * std::cos(wh);
  }
  const double scale = 2.0 / kProbeWindow;
  m.h1 = std::hypot(s1 * scale, c1 * scale);
  m.h2 = std::hypot(s2 * scale, c2 * scale);
  m.h3 = std::hypot(s3 * scale, c3 * scale);
  m.hf = std::hypot(sh * scale, chh * scale);
  m.rms = std::sqrt(sum / kProbeWindow);
  for (float x : out) m.peak = std::max(m.peak, (double)std::fabs(x));
  return m;
}

// The stored value of `param` on the chain row whose effectKind is
// `kindName` (a fresh processor's chain may carry other rows, so select by
// kind -- same walk as DriveChainRig::stored).
double storedParamOf(const juce::var& state, const char* kindName, const char* param) {
  juce::var chain = state;
  if (chain.getDynamicObject() != nullptr)
    chain = chain.getDynamicObject()->getProperty("chain");
  if (!chain.isArray()) return -12345.0;
  for (int i = 0; i < chain.size(); ++i) {
    const auto item = chain[i].getDynamicObject();
    if (item == nullptr ||
        item->getProperty("effectKind").toString() != kindName)
      continue;
    const auto pVar = item->getProperty("params");  // NAMED: see stored()
    const auto* p = pVar.getDynamicObject();
    return p != nullptr
               ? p->getProperty(param).toString().getDoubleValue()
               : -12345.0;
  }
  return -12345.0;
}

// Render `blocks` probe blocks through `proc`, returning channel 0.
void renderProbeRaw(TONE3000Processor& proc, std::vector<float>& out,
                    int blocks, double scale = 1.0) {
  out.clear();
  out.reserve((size_t)blocks * 512);
  juce::AudioBuffer<float> buf(2, 512);
  juce::MidiBuffer midi;
  for (int b = 0; b < blocks; ++b) {
    buf.clear();
    fillProbe(buf, b * 512, scale);
    proc.processBlock(buf, midi);
    for (int i = 0; i < 512; ++i)
      out.push_back(buf.getSample(0, i));
  }
}

// No matrix row may produce NaN/Inf anywhere in its render.
void expectFinite(const ProbeMetrics& m, const char* label) {
  EXPECT_TRUE(m.finite) << label << " produced non-finite output";
}

class DriveChainRig {
 public:
  DriveChainRig(EffectKind kind, const char* kindName) : kindName_(kindName) {
    proc.setPlayConfigDetails(2, 2, 48000, 512);
    proc.prepareToPlay(48000, 512);
    if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
      *v = 0.0f;  // the input gate must not mask the probe
    id = proc.addEffectBlock(kind, "left", 0);
    ok_ = !id.empty() && proc.setBlockParam(id, "enabled", 1.0);
  }

  bool ok() const { return ok_; }
  bool write(const char* param, double v) {
    return proc.setBlockParam(id, param, v);
  }

  // The stored value of `param` on THIS block's row (looked up by
  // effectKind -- the chain may carry other rows). The state var MUST be
  // held in a named local for the whole walk: reassigning the only owner
  // (`chain = chain.getDynamicObject()->getProperty("chain")`) frees the
  // DynamicObject -- and with it the chain Array -- while a reference into
  // it is still live (use-after-free; same reason paramsOf takes state by
  // reference from a caller-held local).
  double stored(const char* param) const {
    const juce::var state = proc.getChainState(-1);
    juce::var chain = state;
    if (chain.getDynamicObject() != nullptr)
      chain = chain.getDynamicObject()->getProperty("chain");
    if (!chain.isArray()) return -12345.0;
    for (int i = 0; i < chain.size(); ++i) {
      const auto item = chain[i].getDynamicObject();
      if (item == nullptr ||
          item->getProperty("effectKind").toString() != kindName_)
        continue;
      const auto pVar = item->getProperty("params");  // NAMED: a temporary's
      const auto* p = pVar.getDynamicObject();        // DynamicObject* would dangle
      return p != nullptr
                 ? p->getProperty(param).toString().getDoubleValue()
                 : -12345.0;
    }
    return -12345.0;
  }

  // The raw channel-0 render (for waveform-difference assertions and for
  // callers that want the samples themselves).
  std::vector<float> renderRaw(double scale = 1.0) {
    std::vector<float> out;
    renderProbeRaw(proc, out, kProbeBlocks, scale);
    return out;
  }

  ProbeMetrics render(double scale = 1.0) { return measureProbe(renderRaw(scale)); }

 private:
  TONE3000Processor proc;
  std::string id;
  const char* kindName_;
  bool ok_ = false;
};

}  // namespace

// --- Pin 1: every new drive face returns a stable (static) reference. -----
TEST(DriveKnobScaleFaces, StableReferencesAcrossCalls) {
  // A face that returns a reference to a local dangles the moment the tile
  // stores the pointer -- compare addresses across calls (and after other
  // faces have run, which reuses the stale stack slot).
  scales::imperatorVolume();
  scales::timotheosClip();
  scales::timotheosSupply();
  EXPECT_EQ(&scales::imperatorVolume(), &scales::imperatorVolume());
  EXPECT_EQ(&scales::imperatorPot(), &scales::imperatorPot());
  EXPECT_EQ(&scales::imperatorClipMode(), &scales::imperatorClipMode());
  EXPECT_EQ(&scales::imperatorSupply(), &scales::imperatorSupply());
  EXPECT_EQ(&scales::timotheosPot(), &scales::timotheosPot());
  EXPECT_EQ(&scales::timotheosClip(), &scales::timotheosClip());
  EXPECT_EQ(&scales::timotheosSupply(), &scales::timotheosSupply());
  EXPECT_EQ(&scales::echoBoostVolume(), &scales::echoBoostVolume());
  EXPECT_EQ(&scales::echoBoostTrim(), &scales::echoBoostTrim());
  EXPECT_EQ(&scales::echoBoostMode(), &scales::echoBoostMode());
  EXPECT_EQ(&scales::echoBoostOutputLoad(), &scales::echoBoostOutputLoad());
  EXPECT_EQ(&scales::echoBoostTrimLink(), &scales::echoBoostTrimLink());
}

// The EchoBoost volume face stores the knob POSITION (identity): a sweep of
// knob positions writes back the same 0..1 the engine clamps to.
TEST(DriveKnobScaleFaces, EchoBoostVolumeStoresKnobPosition) {
  const auto& sc = scales::echoBoostVolume();
  for (double knob = 0.0; knob <= 1.0 + 1e-9; knob += 0.05) {
    const double stored = knobToStored(sc, knob);
    EXPECT_GE(stored, -1e-9) << "knob=" << knob;
    EXPECT_LE(stored, 1.0 + 1e-9) << "knob=" << knob;
    EXPECT_NEAR(knobFromStored(sc, stored), knob, 1e-9) << "knob=" << knob;
  }
  // The 3-pos tone strip reads Dark|Mid|Brt (cells at display positions
  // 0.0/0.5/1.0) while the engine stores Bright=0/Mid=1/Dark=2 -- the face
  // swaps UI-side, so the STORED values (and saved projects) are unchanged:
  // Dark cell -> stored 2, Mid cell -> 1, Brt cell -> 0.
  const auto& mode = scales::echoBoostMode();
  EXPECT_EQ(knobToStored(mode, 0.0), 2.0);  // Dark -> stored Dark
  EXPECT_EQ(knobToStored(mode, 0.5), 1.0);  // Mid  -> stored Mid
  EXPECT_EQ(knobToStored(mode, 1.0), 0.0);  // Brt  -> stored Bright
  EXPECT_NEAR(knobFromStored(mode, 2.0), 0.0, 1e-9);  // the swap inverts
  EXPECT_NEAR(knobFromStored(mode, 1.0), 0.5, 1e-9);
  EXPECT_NEAR(knobFromStored(mode, 0.0), 1.0, 1e-9);
  EXPECT_EQ(mode.format(0.0).toStdString(), "Dark");
  EXPECT_EQ(mode.format(1.0).toStdString(), "Brt");
  // The Style face maps Vint/Mod/Hifi onto the stored 68k/1M/none selects
  // DIRECTLY (no swap): the cell order == the stored order.
  const auto& load = scales::echoBoostOutputLoad();
  EXPECT_EQ(knobToStored(load, 0.0), 0.0);  // Vint -> 68k
  EXPECT_EQ(knobToStored(load, 0.5), 1.0);  // Mod -> 1M
  EXPECT_EQ(knobToStored(load, 1.0), 2.0);  // Hifi -> none
  EXPECT_EQ(load.format(0.0).toStdString(), "Vint");
  EXPECT_EQ(load.format(1.0).toStdString(), "Hifi");
  // The trim face: stored 0.5 is the 0 dB noon, and storage stays 0..1.
  const auto& trim = scales::echoBoostTrim();
  EXPECT_NEAR(trim.toDisplay(0.5), 0.0, 1e-9);
  EXPECT_NEAR(knobToStored(trim, 1.0), 1.0, 1e-9);
  EXPECT_NEAR(knobToStored(trim, 0.0), 0.0, 1e-9);
}

// --- Pin 2: the enable path through the real processor wiring. ------------

// The exact standalone path when a block lands and gets enabled:
// addEffectBlock -> setBlockParam("enabled") -> knob writes -> render.
// Every EchoBoost knob write must be ACCEPTED (the isEffectParam whitelist)
// and land in getChainState (the value the tile resyncs from).
TEST(EchoBoostChainWiring, AllKnobWritesAcceptedAndStored) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the input gate must not mask the probe

  const auto id = proc.addEffectBlock(EffectKind::EchoBoost, "left", 0);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "enabled", 1.0));
  renderBlocks(proc, 2);

  EXPECT_TRUE(proc.setBlockParam(id, "echoBoostVolume", 0.8));
  EXPECT_TRUE(proc.setBlockParam(id, "echoBoostMode", 1.0));
  EXPECT_TRUE(proc.setBlockParam(id, "echoBoostInputTrim", 0.6));
  EXPECT_TRUE(proc.setBlockParam(id, "echoBoostOutputTrim", 0.4));
  EXPECT_TRUE(proc.setBlockParam(id, "echoBoostTrimLink", 1.0));
  EXPECT_TRUE(proc.setBlockParam(id, "echoBoostOutputLoad", 2.0));

  const auto state = proc.getChainState(-1);
  EXPECT_NEAR(paramOf(state, 0, "echoBoostVolume"), 0.8, 1e-6);
  EXPECT_NEAR(paramOf(state, 0, "echoBoostMode"), 1.0, 1e-6);
  EXPECT_NEAR(paramOf(state, 0, "echoBoostInputTrim"), 0.6, 1e-6);
  EXPECT_NEAR(paramOf(state, 0, "echoBoostOutputTrim"), 0.4, 1e-6);
  EXPECT_NEAR(paramOf(state, 0, "echoBoostTrimLink"), 1.0, 1e-6);
  EXPECT_NEAR(paramOf(state, 0, "echoBoostOutputLoad"), 2.0, 1e-6);
  renderBlocks(proc, 4);

  // The engine-side clamps still bite on out-of-range writes.
  EXPECT_TRUE(proc.setBlockParam(id, "echoBoostMode", 9.0));
  EXPECT_NEAR(paramOf(proc.getChainState(-1), 0, "echoBoostMode"), 2.0, 1e-6);
  EXPECT_TRUE(proc.setBlockParam(id, "echoBoostOutputLoad", -3.0));
  EXPECT_NEAR(paramOf(proc.getChainState(-1), 0, "echoBoostOutputLoad"), 0.0, 1e-6);
}

// The same acceptance + storage pin for the two multi-select drives: every
// Imperator / Timotheos param crosses the real UI write path (the whitelist
// that once rejected every EchoBoost write) and lands in getChainState.
TEST(DriveChainWiring, ImperatorAndTimotheosWritesAcceptedAndStored) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;

  const auto imp = proc.addEffectBlock(EffectKind::Imperator, "left", 0);
  const auto tim = proc.addEffectBlock(EffectKind::Timotheos, "left", 1);
  ASSERT_FALSE(imp.empty());
  ASSERT_FALSE(tim.empty());
  EXPECT_TRUE(proc.setBlockParam(imp, "enabled", 1.0));
  EXPECT_TRUE(proc.setBlockParam(tim, "enabled", 1.0));

  EXPECT_TRUE(proc.setBlockParam(imp, "imperatorDrive", 0.7));
  EXPECT_TRUE(proc.setBlockParam(imp, "imperatorTone", 0.3));
  EXPECT_TRUE(proc.setBlockParam(imp, "imperatorPresence", 0.9));
  EXPECT_TRUE(proc.setBlockParam(imp, "imperatorVolume", 0.4));
  EXPECT_TRUE(proc.setBlockParam(imp, "imperatorClipMode", 2.0));
  EXPECT_TRUE(proc.setBlockParam(imp, "imperatorSupply", 1.0));
  EXPECT_TRUE(proc.setBlockParam(tim, "timotheosDrive", 0.6));
  EXPECT_TRUE(proc.setBlockParam(tim, "timotheosBass", 0.25));
  EXPECT_TRUE(proc.setBlockParam(tim, "timotheosTone", 0.8));
  EXPECT_TRUE(proc.setBlockParam(tim, "timotheosLevel", 0.55));
  EXPECT_TRUE(proc.setBlockParam(tim, "timotheosClip", 2.0));
  EXPECT_TRUE(proc.setBlockParam(tim, "timotheosSupply", 1.0));

  const auto state = proc.getChainState(-1);
  EXPECT_NEAR(storedParamOf(state, "imperator", "imperatorDrive"), 0.7, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "imperator", "imperatorTone"), 0.3, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "imperator", "imperatorPresence"), 0.9, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "imperator", "imperatorVolume"), 0.4, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "imperator", "imperatorClipMode"), 2.0, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "imperator", "imperatorSupply"), 1.0, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "timotheos", "timotheosDrive"), 0.6, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "timotheos", "timotheosBass"), 0.25, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "timotheos", "timotheosTone"), 0.8, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "timotheos", "timotheosLevel"), 0.55, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "timotheos", "timotheosClip"), 2.0, 1e-6);
  EXPECT_NEAR(storedParamOf(state, "timotheos", "timotheosSupply"), 1.0, 1e-6);
  renderBlocks(proc, 4);

  // The engine-side clamps bite on out-of-range writes.
  EXPECT_TRUE(proc.setBlockParam(imp, "imperatorDrive", 9.0));
  EXPECT_NEAR(storedParamOf(proc.getChainState(-1), "imperator", "imperatorDrive"),
              1.0, 1e-6);
  EXPECT_TRUE(proc.setBlockParam(imp, "imperatorClipMode", -3.0));
  EXPECT_NEAR(storedParamOf(proc.getChainState(-1), "imperator", "imperatorClipMode"),
              0.0, 1e-6);
  EXPECT_TRUE(proc.setBlockParam(tim, "timotheosClip", 9.0));
  EXPECT_NEAR(storedParamOf(proc.getChainState(-1), "timotheos", "timotheosClip"),
              2.0, 1e-6);
  EXPECT_TRUE(proc.setBlockParam(tim, "timotheosSupply", -3.0));
  EXPECT_NEAR(storedParamOf(proc.getChainState(-1), "timotheos", "timotheosSupply"),
              0.0, 1e-6);
  renderBlocks(proc, 2);
}

// Save/restore round-trip for all three new blocks: the params survive
// getStateInformation -> setStateInformation and re-enable + render clean.
TEST(DriveChainRoundTrip, AllThreeBlocksSurviveStateRoundTrip) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, 48000, 512);
  src.prepareToPlay(48000, 512);
  const auto imp = src.addEffectBlock(EffectKind::Imperator, "left", 0);
  const auto tim = src.addEffectBlock(EffectKind::Timotheos, "left", 1);
  const auto ech = src.addEffectBlock(EffectKind::EchoBoost, "left", 2);
  ASSERT_FALSE(imp.empty());
  ASSERT_FALSE(tim.empty());
  ASSERT_FALSE(ech.empty());
  EXPECT_TRUE(src.setBlockParam(imp, "imperatorDrive", 0.7));
  EXPECT_TRUE(src.setBlockParam(imp, "imperatorClipMode", 2.0));
  EXPECT_TRUE(src.setBlockParam(tim, "timotheosBass", 0.35));
  EXPECT_TRUE(src.setBlockParam(tim, "timotheosClip", 0.0));
  EXPECT_TRUE(src.setBlockParam(tim, "timotheosSupply", 2.0));
  EXPECT_TRUE(src.setBlockParam(ech, "echoBoostVolume", 0.62));
  EXPECT_TRUE(src.setBlockParam(ech, "echoBoostMode", 0.0));
  EXPECT_TRUE(src.setBlockParam(ech, "echoBoostTrimLink", 1.0));
  EXPECT_TRUE(src.setBlockParam(ech, "echoBoostOutputLoad", 1.0));
  for (const auto& id : {imp, tim, ech})
    EXPECT_TRUE(src.setBlockParam(id, "enabled", 1.0));
  renderBlocks(src, 4);

  juce::MemoryBlock blob;
  src.getStateInformation(blob);
  TONE3000Processor dst;
  dst.setPlayConfigDetails(2, 2, 48000, 512);
  dst.prepareToPlay(48000, 512);
  dst.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

  const auto state = dst.getChainState(-1);
  // Walk the restored lane: EVERY row carries EVERY param (ProcessorState
  // writes the full row set unconditionally), so select each block's row by
  // its effectKind rather than probing for property presence.
  juce::var chain = state;
  if (chain.getDynamicObject() != nullptr)
    chain = chain.getDynamicObject()->getProperty("chain");
  ASSERT_GE(chain.size(), 3);
  auto rowOf = [&](const char* kind) -> const juce::DynamicObject* {
    for (int i = 0; i < chain.size(); ++i) {
      const auto item = chain[i].getDynamicObject();
      if (item != nullptr && item->getProperty("effectKind").toString() == kind)
        return item->getProperty("params").getDynamicObject();
    }
    return nullptr;
  };
  auto val = [](const juce::DynamicObject* d, const char* p) {
    return d != nullptr ? d->getProperty(p).toString().getDoubleValue() : -12345.0;
  };
  const auto* impRow = rowOf("imperator");
  const auto* timRow = rowOf("timotheos");
  const auto* echRow = rowOf("echoBoost");
  ASSERT_NE(impRow, nullptr);
  ASSERT_NE(timRow, nullptr);
  ASSERT_NE(echRow, nullptr);
  EXPECT_NEAR(val(impRow, "imperatorDrive"), 0.7, 1e-6);
  EXPECT_NEAR(val(impRow, "imperatorClipMode"), 2.0, 1e-6);
  EXPECT_NEAR(val(timRow, "timotheosBass"), 0.35, 1e-6);
  EXPECT_NEAR(val(timRow, "timotheosClip"), 0.0, 1e-6);
  EXPECT_NEAR(val(timRow, "timotheosSupply"), 2.0, 1e-6);
  EXPECT_NEAR(val(echRow, "echoBoostVolume"), 0.62, 1e-6);
  EXPECT_NEAR(val(echRow, "echoBoostMode"), 0.0, 1e-6);
  EXPECT_NEAR(val(echRow, "echoBoostTrimLink"), 1.0, 1e-6);
  EXPECT_NEAR(val(echRow, "echoBoostOutputLoad"), 1.0, 1e-6);
  renderBlocks(dst, 4);
}
// --- Pin 3: the fresh-add path primes the engine (job-1 regression). -------
//
// A block added through the real UI path lands prepared-and-ENABLED and no
// setBlockParam write ever touches it (ProcessorChain only re-arms
// Reverb/Wave/Volume after the splice), so its FIRST pass runs on whatever
// prepare() derived from the stored params. An effect whose prepare() skips
// setParams processes un-primed (EchoBoost did: header member inits --
// bypassed input LPF, 1 M load instead of 68 k, wrong shelf state). The pin:
// a fresh block must render IDENTICALLY to one whose stored defaults were
// written through the handler -- and because the handler writes the
// ChainBlock defaults while prepare() primes from the ENGINE defaults, this
// also pins the two default sets against drifting apart.
TEST(DriveChainPriming, FreshAddMatchesHandlerPrimedDefaults) {
  constexpr int kPrimeBlocks = 48;  // ~0.5 s: wet fade 25 ms + volume
                                    // smoother ~100 ms + de-zipper ramps
  struct KindSpec {
    EffectKind kind;
    const char* name;
    std::vector<const char*> params;
  };
  const KindSpec specs[] = {
      {EffectKind::Imperator, "imperator",
       {"imperatorDrive", "imperatorTone", "imperatorPresence",
        "imperatorVolume", "imperatorClipMode", "imperatorSupply"}},
      {EffectKind::Timotheos, "timotheos",
       {"timotheosDrive", "timotheosBass", "timotheosTone", "timotheosLevel",
        "timotheosClip", "timotheosSupply"}},
      {EffectKind::EchoBoost, "echoBoost",
       {"echoBoostVolume", "echoBoostMode", "echoBoostInputTrim",
        "echoBoostOutputTrim", "echoBoostTrimLink", "echoBoostOutputLoad"}},
  };
  auto makeProc = []() {
    auto p = std::make_unique<TONE3000Processor>();
    p->setPlayConfigDetails(2, 2, 48000, 512);
    p->prepareToPlay(48000, 512);
    if (auto* v = p->getParameters().getRawParameterValue("gateEnabled"))
      *v = 0.0f;
    return p;
  };
  for (const auto& spec : specs) {
    auto fresh = makeProc();
    const auto idA = fresh->addEffectBlock(spec.kind, "left", 0);
    ASSERT_FALSE(idA.empty()) << spec.name;
    ASSERT_TRUE(fresh->setBlockParam(idA, "enabled", 1.0)) << spec.name;

    // The stored defaults of the fresh block, written back through the
    // handler onto a second instance (the priming reference).
    const auto state = fresh->getChainState(-1);
    auto primed = makeProc();
    const auto idB = primed->addEffectBlock(spec.kind, "left", 0);
    ASSERT_FALSE(idB.empty()) << spec.name;
    ASSERT_TRUE(primed->setBlockParam(idB, "enabled", 1.0)) << spec.name;
    for (const char* param : spec.params) {
      const double v = storedParamOf(state, spec.name, param);
      ASSERT_GT(v, -12340.0) << spec.name << ": param " << param
                             << " missing from the chain row";
      ASSERT_TRUE(primed->setBlockParam(idB, param, v)) << spec.name << ": " << param;
    }

    std::vector<float> a, b;
    renderProbeRaw(*fresh, a, kPrimeBlocks);
    renderProbeRaw(*primed, b, kPrimeBlocks);
    ASSERT_EQ(a.size(), b.size());
    double maxDiff = 0.0;
    size_t worst = 0;
    for (size_t i = 0; i < a.size(); ++i) {
      const double d = std::fabs((double)a[i] - (double)b[i]);
      if (d > maxDiff) {
        maxDiff = d;
        worst = i;
      }
    }
    EXPECT_LT(maxDiff, 1e-6)
        << spec.name << ": fresh-add render differs from handler-primed at "
        << "sample " << worst << " (max |diff|=" << maxDiff
        << ") -- prepare() must derive the engine state from the stored "
        << "params before the first pass";
  }
}

// --- Pin 4: the knob test-drive matrices (job 2). --------------------------
//
// Every param of the three new blocks, crossed with the real UI path:
// setBlockParam accepts -> getChainState stores -> processBlock responds.
// Margins are pinned from measured values (deterministic renders) with
// headroom for float jitter; every row also asserts finiteness.

TEST(ImperatorKnobMatrix, DriveRaisesLevelAndHarmonicsAtQuietLevel) {
  DriveChainRig rig(EffectKind::Imperator, "imperator");
  ASSERT_TRUE(rig.ok());
  // Operating point: QUIET probe (scale 0.05 -> 1 kHz amp 0.0125). Stage 2's
  // fixed x22 gain pins the rails at hot levels -- both drive extremes then
  // deliver the same rail-limited square wave and the knob reads dead
  // (imperator_tests.cpp DriveRaisesHarmonics documents the same convention).
  // Below the rails the drive law shows: excess gain 7.6*drive above the
  // 560 Hz feedback-ladder corner, plus the drive-keyed makeup above 0.48.
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    ASSERT_TRUE(rig.write("imperatorDrive", v));
    EXPECT_NEAR(rig.stored("imperatorDrive"), v, 1e-9);
    const auto m = rig.render(0.05);
    expectFinite(m, "imperatorDrive sweep");
    ms.push_back(m);
  }
  for (size_t i = 1; i < ms.size(); ++i) {
    EXPECT_GT(ms[i].h1, ms[i - 1].h1 * 1.002) << "drive step " << i;
    EXPECT_GT(ms[i].thd(), ms[i - 1].thd() * 1.02) << "drive thd step " << i;
  }
  EXPECT_GT(ms.back().h1, ms.front().h1 * 1.5);        // measured ~1.9x
  EXPECT_GT(ms.back().thd(), ms.front().thd() * 10.0);  // measured ~40x
}

TEST(ImperatorKnobMatrix, ToneAndPresenceReleaseHighFrequency) {
  {
    DriveChainRig rig(EffectKind::Imperator, "imperator");
    ASSERT_TRUE(rig.ok());
    // Tone walks the passive-stack LP corner with the knob (dark end ->
    // bright end): the 6 kHz probe correlation rises monotonically.
    std::vector<ProbeMetrics> ms;
    for (double v : {0.0, 0.5, 1.0}) {
      ASSERT_TRUE(rig.write("imperatorTone", v));
      EXPECT_NEAR(rig.stored("imperatorTone"), v, 1e-9);
      const auto m = rig.render();
      expectFinite(m, "imperatorTone sweep");
      ms.push_back(m);
    }
    for (size_t i = 1; i < ms.size(); ++i)
      EXPECT_GT(ms[i].hf, ms[i - 1].hf * 1.05) << "tone step " << i;
    EXPECT_GT(ms[1].hf, ms[0].hf * 1.5);  // measured ~1.8x
    EXPECT_GT(ms[2].hf, ms[1].hf * 1.15);  // measured ~1.3x
  }
  {
    DriveChainRig rig(EffectKind::Imperator, "imperator");
    ASSERT_TRUE(rig.ok());
    // Presence is a hi-cut RELEASE: CCW is the darkest stock voicing, the
    // knob removes cut (never boosts above the direct path).
    std::vector<ProbeMetrics> ms;
    for (double v : {0.0, 0.5, 1.0}) {
      ASSERT_TRUE(rig.write("imperatorPresence", v));
      EXPECT_NEAR(rig.stored("imperatorPresence"), v, 1e-9);
      const auto m = rig.render();
      expectFinite(m, "imperatorPresence sweep");
      ms.push_back(m);
    }
    for (size_t i = 1; i < ms.size(); ++i)
      EXPECT_GT(ms[i].hf, ms[i - 1].hf * 1.05) << "presence step " << i;
    EXPECT_GT(ms[2].hf, ms[0].hf * 1.2);  // measured ~1.4x total
  }
}

TEST(ImperatorKnobMatrix, VolumeIsMonotonicAndAttenuates) {
  DriveChainRig rig(EffectKind::Imperator, "imperator");
  ASSERT_TRUE(rig.ok());
  // volume stores the AUDIO-TAPER gain (g = 10^(1.8 (pos - 1)); the noon
  // default 0.126 ~ -18 dB), so equal knob steps are large level steps.
  std::vector<ProbeMetrics> ms;
  for (double v : {0.02, 0.126, 0.5, 1.0}) {
    ASSERT_TRUE(rig.write("imperatorVolume", v));
    EXPECT_NEAR(rig.stored("imperatorVolume"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "imperatorVolume sweep");
    ms.push_back(m);
  }
  for (size_t i = 1; i < ms.size(); ++i)
    EXPECT_GT(ms[i].h1, ms[i - 1].h1 * 1.5) << "volume step " << i;  // x6/x4/x2
  EXPECT_GT(ms[1].rms, 0.05);             // no silence at the noon default
  EXPECT_LT(ms[0].h1, ms[3].h1 * 0.05);   // CCW really attenuates (~-34 dB)
}

TEST(ImperatorKnobMatrix, ClipModeThdOrdering) {
  DriveChainRig rig(EffectKind::Imperator, "imperator");
  ASSERT_TRUE(rig.ok());
  // Operating point: 18 V rails (0.39 * (1 + 0.14*3*2) ~ 0.72), drive 0 so
  // stage 1 is unity, quiet probe (scale 0.11) so stage 2's ~0.6 swing lands
  // BETWEEN the soft-clipper clamp (0.54) and the rails. At hot levels / 9 V
  // every mode rail-pins to the same square wave and the selects collapse
  // together (measured) -- the clipper only differentiates with headroom.
  ASSERT_TRUE(rig.write("imperatorVolume", 1.0));
  ASSERT_TRUE(rig.write("imperatorSupply", 2.0));
  ASSERT_TRUE(rig.write("imperatorDrive", 0.0));
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 1.0, 2.0}) {
    ASSERT_TRUE(rig.write("imperatorClipMode", v));
    EXPECT_NEAR(rig.stored("imperatorClipMode"), v, 1e-9);
    const auto m = rig.render(0.11);
    expectFinite(m, "imperatorClipMode sweep");
    ms.push_back(m);
  }
  // THD rises with clipper aggression: off < soft < hard (measured
  // 0.011 / 0.019 / 0.263), and the hard shunt clamp costs level.
  EXPECT_GT(ms[1].thd(), ms[0].thd() * 1.3);
  EXPECT_GT(ms[2].thd(), ms[1].thd() * 3.0);
  EXPECT_LT(ms[2].h1, ms[0].h1 * 0.7);
  EXPECT_GT(ms[0].h1, ms[1].h1 * 1.05);
}

TEST(ImperatorKnobMatrix, SupplyRaisesHeadroomMonotonically) {
  DriveChainRig rig(EffectKind::Imperator, "imperator");
  ASSERT_TRUE(rig.ok());
  // Hot probe + volume max: the rails (0.39 / 0.55 / 0.72 at 9/12/18 V) set
  // the ceiling, so the delivered level rises monotonically with the supply
  // select (measured h1 1.43 / 2.01 / 2.62).
  ASSERT_TRUE(rig.write("imperatorVolume", 1.0));
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 1.0, 2.0}) {
    ASSERT_TRUE(rig.write("imperatorSupply", v));
    EXPECT_NEAR(rig.stored("imperatorSupply"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "imperatorSupply sweep");
    ms.push_back(m);
  }
  EXPECT_GT(ms[1].h1, ms[0].h1 * 1.15);
  EXPECT_GT(ms[2].h1, ms[1].h1 * 1.15);
}

TEST(TimotheosKnobMatrix, DriveRaisesLevelAndHarmonics) {
  DriveChainRig rig(EffectKind::Timotheos, "timotheos");
  ASSERT_TRUE(rig.ok());
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 0.5, 1.0}) {
    ASSERT_TRUE(rig.write("timotheosDrive", v));
    EXPECT_NEAR(rig.stored("timotheosDrive"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "timotheosDrive sweep");
    ms.push_back(m);
  }
  EXPECT_GT(ms[1].h1, ms[0].h1 * 1.05);  // measured ~3.0x then ~1.1x
  EXPECT_GT(ms[2].h1, ms[1].h1 * 1.05);
  EXPECT_GT(ms[1].thd(), ms[0].thd() * 10.0);  // measured ~175x
  EXPECT_GT(ms[2].thd(), ms[1].thd() * 1.2);   // measured ~1.7x
}

TEST(TimotheosKnobMatrix, BassCutsLevelMonotonically) {
  DriveChainRig rig(EffectKind::Timotheos, "timotheos");
  ASSERT_TRUE(rig.ok());
  // bass is a CUT (up = more cut, ChainBlock.h) wired into the coupled
  // Drive/Bass feedback network: more cut -> less delivered level (measured
  // h1 0.905 / 0.865 / 0.680 at the default drive).
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 0.5, 1.0}) {
    ASSERT_TRUE(rig.write("timotheosBass", v));
    EXPECT_NEAR(rig.stored("timotheosBass"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "timotheosBass sweep");
    ms.push_back(m);
  }
  EXPECT_GT(ms[0].h1, ms[1].h1 * 1.02);
  EXPECT_GT(ms[1].h1, ms[2].h1 * 1.15);
  EXPECT_GT(ms[0].rms, ms[2].rms * 1.15);
}

TEST(TimotheosKnobMatrix, ToneCutsTrebleMonotonically) {
  DriveChainRig rig(EffectKind::Timotheos, "timotheos");
  ASSERT_TRUE(rig.ok());
  // tone is a treble CUT (up = darker): the 6 kHz probe collapses as the knob
  // closes (measured hf 0.147 / 0.026 / 0.018).
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 0.5, 1.0}) {
    ASSERT_TRUE(rig.write("timotheosTone", v));
    EXPECT_NEAR(rig.stored("timotheosTone"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "timotheosTone sweep");
    ms.push_back(m);
  }
  EXPECT_GT(ms[0].hf, ms[1].hf * 2.0);
  EXPECT_GT(ms[1].hf, ms[2].hf * 1.2);
  EXPECT_GT(ms[0].h1, ms[2].h1 * 1.5);
}

TEST(TimotheosKnobMatrix, LevelIsMonotonicAndAttenuates) {
  DriveChainRig rig(EffectKind::Timotheos, "timotheos");
  ASSERT_TRUE(rig.ok());
  // level stores the knob POSITION; the engine owns the audio taper (measured
  // ~10x per half turn).
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 0.5, 1.0}) {
    ASSERT_TRUE(rig.write("timotheosLevel", v));
    EXPECT_NEAR(rig.stored("timotheosLevel"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "timotheosLevel sweep");
    ms.push_back(m);
  }
  EXPECT_GT(ms[1].h1, ms[0].h1 * 3.0);
  EXPECT_GT(ms[2].h1, ms[1].h1 * 3.0);
  EXPECT_GT(ms[1].rms, 0.05);             // no silence at mid
  EXPECT_LT(ms[0].h1, ms[2].h1 * 0.02);   // CCW really attenuates
}

TEST(TimotheosKnobMatrix, ClipDiscretePositions) {
  DriveChainRig rig(EffectKind::Timotheos, "timotheos");
  ASSERT_TRUE(rig.ok());
  // Hot operating point (level max) so the diode clipper shapes the wave:
  // Hard = mismatched diodes -> h2-rich, most THD (measured 0.056); Open =
  // no clipping -> cleanest (0.024) and loudest; Soft = h3-rich, in between
  // (0.036). The three positions differ in BOTH level and spectrum.
  ASSERT_TRUE(rig.write("timotheosLevel", 1.0));
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 1.0, 2.0}) {
    ASSERT_TRUE(rig.write("timotheosClip", v));
    EXPECT_NEAR(rig.stored("timotheosClip"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "timotheosClip sweep");
    ms.push_back(m);
  }
  EXPECT_GT(ms[0].thd(), ms[2].thd() * 1.2);
  EXPECT_GT(ms[2].thd(), ms[1].thd() * 1.2);
  EXPECT_GT(ms[1].h1, ms[0].h1 * 1.1);  // Open is loudest (measured ~1.19x)
  EXPECT_GT(ms[1].h1, ms[2].h1 * 1.1);  // measured ~1.16x
}

// Sweep an EchoBoost trim across its +-12 dB span and pin the ~2x-per-quarter
// ladder plus the full-span attenuation.
void sweepEchoBoostTrimMonotonic(DriveChainRig& rig, const char* param) {
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    ASSERT_TRUE(rig.write(param, v));
    EXPECT_NEAR(rig.stored(param), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, param);
    ms.push_back(m);
  }
  for (size_t i = 1; i < ms.size(); ++i)
    EXPECT_GT(ms[i].h1, ms[i - 1].h1 * 1.5) << param << " step " << i;  // x2 law
  EXPECT_GT(ms[4].h1, ms[0].h1 * 8.0) << param << " span";  // measured ~15x
}

TEST(EchoBoostKnobMatrix, VolumeFollowsBridgedLaw) {
  DriveChainRig rig(EffectKind::EchoBoost, "echoBoost");
  ASSERT_TRUE(rig.ok());
  // The bridged pot law is NON-monotonic BY DESIGN (EchoBoost.h): silence at
  // CCW (p = 0 -> volLaw = 0), the peak at volPeakPos = 0.6434, and a gentle
  // fallback toward CW. Pin the documented shape, not a straight ramp.
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 0.35, 0.5, 0.638, 1.0}) {
    ASSERT_TRUE(rig.write("echoBoostVolume", v));
    EXPECT_NEAR(rig.stored("echoBoostVolume"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "echoBoostVolume sweep");
    ms.push_back(m);
  }
  EXPECT_LT(ms[0].rms, 1e-3);            // silence at CCW (settled window)
  EXPECT_GT(ms[1].rms, 0.01);            // audible just off CCW
  EXPECT_GT(ms[2].rms, 0.01);            // no silence at noon
  EXPECT_GT(ms[2].h1, ms[1].h1 * 1.5);   // 0.35 -> 0.5 rising (measured 1.6x)
  EXPECT_GT(ms[3].h1, ms[2].h1 * 1.02);  // 0.5 -> 0.638 rising to the peak
  EXPECT_LT(ms[4].h1, ms[3].h1 * 0.9);   // past the peak: fallback (0.75x)
}

TEST(EchoBoostKnobMatrix, TrimsAreMonotonicAndLinkMirrors) {
  DriveChainRig rig(EffectKind::EchoBoost, "echoBoost");
  ASSERT_TRUE(rig.ok());
  sweepEchoBoostTrimMonotonic(rig, "echoBoostInputTrim");
  ASSERT_TRUE(rig.write("echoBoostInputTrim", 0.5));  // back to the 0 dB noon
  sweepEchoBoostTrimMonotonic(rig, "echoBoostOutputTrim");

  // Link: the output trim MIRRORS the input (outPos = 1 - inputTrim), so the
  // linked pair measures the same net level as the unlinked mirrored pair and
  // as the 0 dB default; while linked, outputTrim writes are ignored.
  ASSERT_TRUE(rig.write("echoBoostInputTrim", 0.75));
  ASSERT_TRUE(rig.write("echoBoostOutputTrim", 0.25));
  const auto unlinked = rig.render();
  expectFinite(unlinked, "unlinked mirror");
  ASSERT_TRUE(rig.write("echoBoostTrimLink", 1.0));
  const auto linked = rig.render();
  expectFinite(linked, "linked");
  EXPECT_NEAR(linked.h1, unlinked.h1, unlinked.h1 * 1e-3);  // mirror identity
  ASSERT_TRUE(rig.write("echoBoostOutputTrim", 0.0));       // ignored while linked
  const auto linkedOutIgnored = rig.render();
  expectFinite(linkedOutIgnored, "linked, out-write ignored");
  EXPECT_NEAR(linkedOutIgnored.h1, linked.h1, linked.h1 * 1e-4);
  ASSERT_TRUE(rig.write("echoBoostTrimLink", 0.0));
  ASSERT_TRUE(rig.write("echoBoostInputTrim", 0.5));
  ASSERT_TRUE(rig.write("echoBoostOutputTrim", 0.5));
  const auto atNoon = rig.render();
  expectFinite(atNoon, "noon default");
  // Net 0 dB at ANY linked pair: in +9.5 dB / out -9.5 dB == in 0 / out 0.
  EXPECT_NEAR(linked.h1, atNoon.h1, atNoon.h1 * 0.01);
}

TEST(EchoBoostKnobMatrix, ModeShelfAndLoadStyleDifferPerPosition) {
  DriveChainRig rig(EffectKind::EchoBoost, "echoBoost");
  ASSERT_TRUE(rig.ok());
  // Tone switch = two-pole source-degeneration shelf (EchoBoost.h): Bright
  // lifts the HF plateau earliest, Mid lifts it later, Dark leaves the source
  // unbypassed (flat 1/K0). The 6 kHz probe lands on the shelf (measured hf
  // 0.0326 / 0.0198 / 0.0187 at the default operating point).
  std::vector<ProbeMetrics> ms;
  for (double v : {0.0, 1.0, 2.0}) {
    ASSERT_TRUE(rig.write("echoBoostMode", v));
    EXPECT_NEAR(rig.stored("echoBoostMode"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "echoBoostMode sweep");
    ms.push_back(m);
  }
  EXPECT_GT(ms[0].hf, ms[1].hf * 1.3);  // Bright over Mid (measured ~1.65x)
  EXPECT_GT(ms[1].hf, ms[2].hf * 1.02);  // Mid over Dark (measured ~1.05x)
  ASSERT_TRUE(rig.write("echoBoostMode", 2.0));  // back to the Dark default

  // Style/output-load select: the heavier the load, the harder it pulls the
  // drain network (measured h1 0.118 / 0.252 / 0.272 -- Vint well below Mod,
  // Hifi the lightest tap).
  std::vector<ProbeMetrics> loads;
  for (double v : {0.0, 1.0, 2.0}) {
    ASSERT_TRUE(rig.write("echoBoostOutputLoad", v));
    EXPECT_NEAR(rig.stored("echoBoostOutputLoad"), v, 1e-9);
    const auto m = rig.render();
    expectFinite(m, "echoBoostOutputLoad sweep");
    loads.push_back(m);
  }
  EXPECT_LT(loads[0].h1, loads[1].h1 * 0.7);   // Vint well below Mod
  EXPECT_GT(loads[2].h1, loads[1].h1 * 1.02);  // Hifi above Mod
}
