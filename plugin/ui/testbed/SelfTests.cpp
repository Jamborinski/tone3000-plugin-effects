// Unit tests for the UI's pure logic (`UiTestbed --selftest`): the pieces
// pixel comparison can't pin down, such as parsers, wrapping and state
// machines. Each juce::UnitTest here mirrors one core/ or services/ file.
#include "SelfTests.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>
#include <map>
#include <optional>
#include <thread>

#include "Drive.h"
#include "Host.h"
#include "core/AddMenuCategories.h"
#include "core/AudioIcon.h"
#include "core/Design.h"
#include "core/Fonts.h"
#include "core/Help.h"
#include "core/KnobScale.h"
#include "core/Labels.h"
#include "core/MidiCatalog.h"
#include "core/Pitch.h"
#include "core/RichText.h"
#include "core/TextFlow.h"
#include "core/WindowFit.h"
#include "model/AudioSearch.h"
#include "model/ChainState.h"
#include "model/Tone.h"
#include "model/ToneQuery.h"
#include "effects/amphead/AmpHeadGraphicEq.h"
#include "effects/amphead/AmpHeadPowerTone.h"
#include "effects/amphead/AmpHeadToneStack.h"
#include "effects/fetcompressor/FetCompressor.h"
#include "services/AudioClip.h"
#include "services/BrowserState.h"
#include "services/ChainStore.h"
#include "services/ConnectionGate.h"
#include "services/LoopbackServer.h"
#include "services/OAuth.h"
#include "services/Pointer.h"
#include "services/Tone3000Client.h"
#include "services/Tone3000Session.h"
#include "services/Toast.h"
#include "services/ToneAudition.h"
#include "services/ToneLoadFlow.h"
#include "services/UiClock.h"
#include "services/UiPrefs.h"
#include "services/UpdateCheck.h"
#include "views/Faceplate.h"
#include "views/HintBar.h"
#include "views/PluginHeader.h"
#include "views/PresetBar.h"
#include "views/block/BlockCard.h"
#include "views/block/BlockDetail.h"
#include "views/gallery/EffectTile.h"
#include "views/browser/FilterChip.h"
#include "views/browser/Paginator.h"
#include "views/browser/ToneCard.h"
#include "views/block/BlockInfoPanel.h"
#include "views/gallery/ChainView.h"
#include "views/gallery/AddTile.h"
#include "views/gallery/EffectParams.h"
#include "views/gallery/GalleryGeometry.h"
#include "views/gallery/EffectTile.h"
#include "views/gallery/GalleryLane.h"
#include "views/gallery/GalleryTile.h"
#include "views/gallery/AddTile.h"
#include "views/gallery/ToneTile.h"
#include "views/gallery/GalleryLane.h"
#include "views/modals/UpdateNotice.h"
#include "views/modals/ConnectionModal.h"
#include "widgets/AccessibleGroup.h"
#include "widgets/RichTextView.h"
#include "widgets/ChromeIconButton.h"
#include "widgets/Avatar.h"
#include "widgets/BackLink.h"
#include "widgets/ToneImage.h"
#include "widgets/ChromeTextButton.h"
#include "widgets/Clickable.h"
#include "widgets/CycleToggle.h"
#include "widgets/DbMeter.h"
#include "widgets/DimGroup.h"
#include "widgets/DragScroller.h"
#include "widgets/EnergyGlow.h"
#include "widgets/FormatBadge.h"
#include "widgets/IconButton.h"
#include "widgets/Knob.h"
#include "widgets/form/FormControls.h"
#include "widgets/form/SelectField.h"
#include "widgets/form/FormRows.h"
#include "widgets/ModelSelect.h"
#include "views/block/BlockEqView.h"
#include "widgets/Popover.h"
#include "widgets/QrCode.h"
#include "widgets/SegmentedText.h"
#include "widgets/SecondaryPress.h"

namespace t3k::ui::testbed {

namespace {

// Peer-injected pointer events still use native hit testing. Keep the test
// window on screen and above unrelated desktop windows for the gesture.
void showTestWindow(juce::DocumentWindow& window) {
  window.centreWithSize(window.getWidth(), window.getHeight());
  window.setAlwaysOnTop(true);
  window.setVisible(true);
}

juce::String flat(const RichText& runs) {
  juce::String s;
  for (const auto& r : runs) s += (r.bold ? "*" : "") + (r.href.isNotEmpty() ? "[" + r.text + "]" : r.text) + (r.bold ? "*" : "") + "|";
  return s;
}

struct HtmlTests : juce::UnitTest {
  HtmlTests() : juce::UnitTest("Html::toRichText", "ui") {}
  void runTest() override {
    beginTest("formatting subset");
    expectEquals(flat(Html::toRichText("<p>New in <b>1.5</b>: faster.</p>")), juce::String("New in |*1.5*|: faster.|"));
    expectEquals(flat(Html::toRichText("a<br>b")), juce::String("a|\n|b|"));
    expectEquals(flat(Html::toRichText("<ul><li>one</li><li>two</li></ul>")),
                 juce::String::fromUTF8("\xe2\x80\xa2 one|\n|\xe2\x80\xa2 two|"));

    beginTest("links keep http(s) only");
    const auto link = Html::toRichText("<a href=\"https://x.y/z\">site</a> <a href='javascript:evil()'>no</a>");
    expectEquals(link.size(), static_cast<size_t>(2));
    expectEquals(link[0].href, juce::String("https://x.y/z"));
    expect(link[1].href.isEmpty());

    beginTest("unknown tags drop, entities decode");
    expectEquals(flat(Html::toRichText("<script>x</script><span>a &amp; b &lt;c&gt;</span>")),
                 juce::String("xa & b <c>|"));
  }
};

// The body typeface resolves on this machine (Arial, or the embedded Arimo
// where Arial is missing) and its metrics are numbers. A Font with no
// typeface has height 0 and NaN ascent/descent; text laid out from those
// lands at NaN positions and the software renderer writes out of bounds.
struct FontTests : juce::UnitTest {
  FontTests() : juce::UnitTest("Fonts", "ui") {}
  void runTest() override {
    beginTest("sans resolves to a typeface with finite metrics");
    for (const bool bold : {false, true}) {
      const auto font = Fonts::sans(14, bold);
      expect(font.getTypefacePtr() != nullptr, "no sans typeface");
      expect(font.getHeight() > 0);
      expect(std::isfinite(font.getAscent()) && font.getAscent() > 0);
      expect(std::isfinite(font.getDescent()) && font.getDescent() > 0);
      expect(std::isfinite(Fonts::cssBaseline(font, 18)));
    }

    beginTest("a text flow lays its glyphs out at finite positions");
    const TextFlow flow(Fonts::sans(14, true), 18.2f, "'02 Chime Combo Brilliant", 240);
    expect(flow.lineCount() >= 1);
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(Fonts::sans(14, true), "Brilliant", 140, Fonts::cssBaseline(Fonts::sans(14, true), 18.2f));
    expect(glyphs.getNumGlyphs() > 0);
    for (int i = 0; i < glyphs.getNumGlyphs(); ++i) {
      const auto& g = glyphs.getGlyph(i);
      expect(std::isfinite(g.getLeft()) && std::isfinite(g.getRight()) && std::isfinite(g.getBaselineY()));
    }
  }
};

struct RichFlowTests : juce::UnitTest {
  RichFlowTests() : juce::UnitTest("RichFlow", "ui") {}
  void runTest() override {
    beginTest("wraps across runs and keeps style per word");
    RichText runs{TextRun::strong("No audio input."), TextRun::plain(" No input device is selected.")};
    const RichFlow narrow(runs, 13, 18, 120);
    expect(narrow.lineCount() >= 3);
    expect(narrow.maxLineWidth() <= 120);
    const RichFlow wide(runs, 13, 18, 2000);
    expectEquals(wide.lineCount(), 1);

    beginTest("paragraph breaks force lines");
    RichText paras{TextRun::plain("a"), paragraphBreak(), TextRun::plain("b")};
    expectEquals(RichFlow(paras, 13, 18, 500).lineCount(), 2);

    beginTest("link hit-testing");
    RichText linky{TextRun::plain("see "), TextRun::link("here", "https://t.co")};
    const RichFlow flow(linky, 13, 18, 500);
    expectEquals(flow.linkAt({flow.maxLineWidth() - 2, 9}, {0, 0}), juce::String("https://t.co"));
    expect(flow.linkAt({1, 9}, {0, 0}).isEmpty());
    // The space in "see " belongs to the plain run, not the link after it
    // (so an underline never bleeds under the space before it).
    expect(flow.linkAt({Fonts::width(Fonts::sans(13), "see") + 1, 9}, {0, 0}).isEmpty());
  }
};

struct UpdateCheckTests : juce::UnitTest {
  UpdateCheckTests() : juce::UnitTest("UpdateCheck", "ui") {}
  void runTest() override {
    beginTest("compareVersions");
    expect(UpdateCheck::compareVersions("1.5.0", "1.4.9") > 0);
    expect(UpdateCheck::compareVersions("v1.5", "1.5.0") == 0);
    expect(UpdateCheck::compareVersions("1.10", "1.9") > 0);
    expect(UpdateCheck::compareVersions("0.9", "1.0") < 0);
    expect(UpdateCheck::compareVersions("1.5.0", "1.5.0") == 0);

    beginTest("compareVersions orders a pre-release before its final release");
    expect(UpdateCheck::compareVersions("1.5.0", "1.5.0-beta") > 0);
    expect(UpdateCheck::compareVersions("1.5.0-beta", "1.5.0") < 0);
    expect(UpdateCheck::compareVersions("v1.5.0-beta", "1.5.0-beta") == 0);
    expect(UpdateCheck::compareVersions("1.5.0-beta.2", "1.5.0-beta") > 0);
    expect(UpdateCheck::compareVersions("1.5.0-beta.10", "1.5.0-beta.2") > 0);
    expect(UpdateCheck::compareVersions("1.5.0-rc", "1.5.0-beta.2") > 0);
    expect(UpdateCheck::compareVersions("1.5.0-beta", "1.5.0-alpha.3") > 0);
    expect(UpdateCheck::compareVersions("1.5.0-beta.2", "1.5.0") < 0);
    // The numbers decide before the stage does.
    expect(UpdateCheck::compareVersions("1.5.1-beta", "1.5.0") > 0);
    expect(UpdateCheck::compareVersions("1.4.9", "1.5.0-beta") < 0);
    expect(UpdateCheck::compareVersions("0.0.12", "0.0.14-beta") < 0);

    beginTest("parsePayload rejects bad shapes and non-http urls");
    auto make = [](const char* url) {
      auto* o = new juce::DynamicObject();
      o->setProperty("version", "2.0.0");
      o->setProperty("message_html", "<p>hi</p>");
      o->setProperty("url", url);
      return juce::var(o);
    };
    expect(UpdateCheck::parsePayload(make("https://www.tone3000.com/plugin")).has_value());
    expect(!UpdateCheck::parsePayload(make("javascript:alert(1)")).has_value());
    expect(!UpdateCheck::parsePayload(juce::var("nope")).has_value());
  }
};

// A signed-out session whose reachability the test scripts.
struct ScriptedSession : ToneSession {
  bool isOnline = true;
  std::vector<Probe> probes;  // replies in order; empty = inconclusive
  int probeCalls = 0;

  bool online() const override { return isOnline; }
  void probeSecureConnection(std::function<void(Probe)> reply) override {
    ++probeCalls;
    const auto result = probes.empty() ? Probe::inconclusive : probes.front();
    if (!probes.empty()) probes.erase(probes.begin());
    reply(result);
  }

  bool authenticated() const override { return false; }
  std::optional<User> user() const override { return std::nullopt; }
  void getTone(int, Reply<Tone> reply) override { reply(Result<Tone>::fail("n/a")); }
  void listToneModels(int, const juce::String&, Reply<std::vector<Model>> reply) override {
    reply(Result<std::vector<Model>>::fail("n/a"));
  }
  void findToneByContent(const juce::String&, Reply<std::optional<Tone>> reply) override {
    reply(Result<std::optional<Tone>>::fail("n/a"));
  }
  void setToneFavorite(int, bool, Done done) override { done("n/a"); }
  void searchTones(const ToneQuery&, int, int, Reply<TonePage> reply) override {
    reply(Result<TonePage>::fail("n/a"));
  }
  void listTrending(const juce::String&, Reply<std::vector<Tone>> reply) override {
    reply(Result<std::vector<Tone>>::fail("n/a"));
  }
  void listTaxonomy(Taxonomy, const juce::String&, Reply<std::vector<TaxonomyEntry>> reply) override {
    reply(Result<std::vector<TaxonomyEntry>>::fail("n/a"));
  }
  void stageAudio(const juce::String&, const juce::MemoryBlock&, std::function<void(float)>,
                  Reply<juce::String> reply) override {
    reply(Result<juce::String>::fail("n/a"));
  }
  void embedAudio(const juce::String&, Reply<juce::var> reply) override { reply(Result<juce::var>::fail("n/a")); }
  void similarTones(const juce::var&, const ToneQuery&, Reply<std::vector<Tone>> reply) override {
    reply(Result<std::vector<Tone>>::fail("n/a"));
  }
  void resolveTone(int, Reply<Tone> reply) override { reply(Result<Tone>::fail("n/a")); }
  void ensureNativeAuth(Done done) override { done("n/a"); }
  void login(LoginIntent) override {}
  void logout() override {}
  const AuthFlow& authFlow() const override { return flow; }
  void retryFlow() override {}
  void cancelFlow() override {}
  void clearAuthError() override {}
  void startDeviceFlow() override {}
  void fetchPluginVersion(Reply<juce::var> reply) override { reply(Result<juce::var>::fail("n/a")); }
  AuthFlow flow;
};

// A session whose sign-in and content lookups the test scripts.
struct LookupSession : ScriptedSession {
  bool signedIn = false;
  bool failing = false;
  std::map<juce::String, Tone> catalog;  // by content hash
  std::vector<juce::String> asked;
  // The content hashes of each tone's models, by tone id, and how often
  // each list was asked for.
  std::map<int, std::vector<juce::String>> packs;
  std::vector<int> listed;
  bool listFailing = false;
  void listToneModels(int toneId, const juce::String&, Reply<std::vector<Model>> reply) override {
    listed.push_back(toneId);
    if (listFailing) return reply(Result<std::vector<Model>>::fail("offline"));
    std::vector<Model> models;
    for (const auto& hash : packs[toneId]) {
      auto* raw = new juce::DynamicObject();
      raw->setProperty("content_hash", hash);
      Model model;
      model.raw = juce::var(raw);
      models.push_back(model);
    }
    reply(Result<std::vector<Model>>::ok(std::move(models)));
  }

  bool authenticated() const override { return signedIn; }
  void findToneByContent(const juce::String& hash, Reply<std::optional<Tone>> reply) override {
    asked.push_back(hash);
    if (failing) return reply(Result<std::optional<Tone>>::fail("offline"));
    const auto found = catalog.find(hash);
    reply(Result<std::optional<Tone>>::ok(found != catalog.end() ? std::optional<Tone>(found->second) : std::nullopt));
  }
  void sign(bool in) {
    signedIn = in;
    notifySessionChanged();
  }
};

struct ToneIdentityTests : juce::UnitTest {
  ToneIdentityTests() : juce::UnitTest("ToneIdentity", "ui") {}

  // A chain of one catalog block and one local block of two files, playing
  // the file with `activeModelId`.
  static juce::var scenario(int revision, int activeModelId) {
    return juce::JSON::parse(juce::String(R"({"chain":{"revision":)") + juce::String(revision) + R"(,"chain":[
      {"blockId":"blk-1","kind":"tone","activeModelId":1101,"loaded":true,
       "tone":{"id":101,"title":"Catalog tone","format":"nam","models":[{"id":1101,"name":"A"}]}},
      {"blockId":"blk-2","kind":"tone","activeModelId":)" + juce::String(activeModelId) + R"(,"loaded":true,
       "tone":{"id":0,"local":true,"title":"My folder","format":"nam","gear":"amp","models":[
         {"id":7,"name":"known","model_url":"file:///known.nam","content_hash":"nam-content-v1:known"},
         {"id":8,"name":"unknown","model_url":"file:///unknown.nam","content_hash":"nam-content-v1:unknown"},
         {"id":9,"name":"unhashed","model_url":"file:///unhashed.nam"},
         {"id":10,"name":"sibling","model_url":"file:///sibling.nam","content_hash":"nam-content-v1:sibling"}]}}]}})");
  }

  void runTest() override {
    Tone vox;
    vox.id = 101;
    vox.title = "'02 Vox AC30/6 Top Boost";
    vox.gear = "amp";
    vox.images = {"https://img/vox", "https://img/vox-2"};
    vox.user = User{"user-x", "signaltheoryaudio", {}, false, "https://img/avatar"};
    vox.favoritesCount = 320;
    vox.downloadsCount = 5246;
    vox.a2ModelsCount = 6;
    vox.url = "https://www.tone3000.com/tones/vox-101";

    struct Ears : ToneIdentity::Listener {
      int heard = 0;
      void toneIdentityChanged() override { ++heard; }
    };

    MockBackend backend(scenario(1, 7));
    LookupSession session;
    session.catalog["nam-content-v1:known"] = vox;
    session.packs[101] = {"nam-content-v1:known", "nam-content-v1:sibling"};
    UiClock clock;
    ChainStore chain(backend, clock);
    chain.refresh(true);
    ToneIdentity identity(chain, session);
    juce::int64 nowMs = 1'000'000;
    identity.now = [&nowMs] { return nowMs; };
    Ears ears;
    identity.addListener(&ears);
    const auto local = [&] { return *chain.state().findBlock("blk-2"); };
    const auto load = [&](int revision, int activeModelId) {
      backend.setChain(scenario(revision, activeModelId)["chain"]);
      chain.refresh(true);
    };

    beginTest("signed out, a local file is only itself and nothing is asked");
    expect(session.asked.empty());
    expect(identity.find(local()) == nullptr);
    expect(!identity.shown(local()).tone.inCatalog());
    expectEquals(identity.shown(local()).tone.title, juce::String("My folder"));

    beginTest("signing in finds the playing file's tone, and only that file's");
    session.sign(true);
    expectEquals(static_cast<int>(session.asked.size()), 1);
    expectEquals(session.asked.front(), juce::String("nam-content-v1:known"));
    expectEquals(ears.heard, 1);
    expect(identity.find(local()) != nullptr);

    beginTest("the block wears the tone over its own files");
    const auto shown = identity.shown(local());
    expectEquals(shown.tone.id, 101);
    expect(shown.tone.inCatalog());
    expect(shown.tone.local);
    expectEquals(shown.tone.title, vox.title);
    expectEquals(shown.tone.image, juce::String("https://img/vox"));
    expect(shown.tone.user.has_value() && shown.tone.user->username == "signaltheoryaudio");
    expectEquals(shown.tone.favoritesCount, 320);
    expectEquals(shown.tone.downloadsCount, 5246);
    expectEquals(shown.tone.url, vox.url);
    expectEquals(shown.tone.format, juce::String("nam"));
    expectEquals(static_cast<int>(shown.tone.models.size()), 4);
    expectEquals(shown.tone.models.front().modelUrl, juce::String("file:///known.nam"));
    expectEquals(shown.activeModelId, 7);

    beginTest("a folder's own artwork is drawn only when the block has no TONE3000 artwork");
    auto folder = local();
    folder.tone.localImage = "file:///stash/cover.jpg";
    expectEquals(folder.tone.artwork(), folder.tone.localImage);
    expectEquals(identity.shown(folder).tone.artwork(), juce::String("https://img/vox"));

    beginTest("a catalog block is never asked about and is shown as itself");
    const auto catalog = *chain.state().findBlock("blk-1");
    expect(identity.find(catalog) == nullptr);
    expectEquals(identity.shown(catalog).tone.title, juce::String("Catalog tone"));

    beginTest("an answer is kept: later chain changes ask nothing");
    load(2, 7);
    expectEquals(static_cast<int>(session.asked.size()), 1);

    beginTest("the found tone brings its pack: its other files are known without asking");
    expectEquals(static_cast<int>(session.listed.size()), 1);
    expectEquals(session.listed.front(), 101);
    load(20, 10);
    expectEquals(static_cast<int>(session.asked.size()), 1);
    expectEquals(identity.shown(local()).tone.id, 101);
    expectEquals(identity.shown(local()).tone.title, vox.title);
    expectEquals(static_cast<int>(session.listed.size()), 1);
    expectEquals(ears.heard, 1);  // nothing on screen changed when the pack arrived

    beginTest("a file with no match is asked about once and stays a file");
    load(3, 8);
    expectEquals(static_cast<int>(session.asked.size()), 2);
    expectEquals(session.asked.back(), juce::String("nam-content-v1:unknown"));
    expect(identity.find(local()) == nullptr);
    expectEquals(identity.shown(local()).tone.title, juce::String("My folder"));
    load(4, 8);
    expectEquals(static_cast<int>(session.asked.size()), 2);
    expectEquals(ears.heard, 1);

    beginTest("a file with no hash is never asked about");
    load(5, 9);
    expectEquals(static_cast<int>(session.asked.size()), 2);
    expect(identity.find(local()) == nullptr);

    beginTest("signing out drops every identity; signing back in finds it again");
    load(6, 7);
    expect(identity.find(local()) != nullptr);
    session.sign(false);
    expectEquals(ears.heard, 2);
    expect(identity.find(local()) == nullptr);
    session.sign(true);
    expectEquals(static_cast<int>(session.asked.size()), 3);
    expectEquals(ears.heard, 3);
    expect(identity.find(local()) != nullptr);

    beginTest("a failed lookup is retried, but not before it is old enough");
    session.sign(false);
    session.failing = true;
    session.sign(true);
    const int afterFailure = static_cast<int>(session.asked.size());
    expect(identity.find(local()) == nullptr);
    load(7, 7);
    expectEquals(static_cast<int>(session.asked.size()), afterFailure);
    session.failing = false;
    nowMs += ToneIdentity::kRetryMs;
    load(8, 7);
    expectEquals(static_cast<int>(session.asked.size()), afterFailure + 1);
    expect(identity.find(local()) != nullptr);

    beginTest("a pack that cannot be listed leaves its files to be asked about one by one");
    session.sign(false);
    session.listFailing = true;
    session.catalog["nam-content-v1:sibling"] = vox;
    session.sign(true);
    const int askedBefore = static_cast<int>(session.asked.size());
    load(30, 10);
    expectEquals(static_cast<int>(session.asked.size()), askedBefore + 1);
    expectEquals(session.asked.back(), juce::String("nam-content-v1:sibling"));
    expectEquals(identity.shown(local()).tone.id, 101);
    session.listFailing = false;
    load(31, 7);

    beginTest("a fresher copy of the tone replaces the one its files are shown with");
    const int heard = ears.heard;
    auto favorited = vox;
    favorited.isFavorite = true;
    favorited.favoritesCount = 321;
    auto* raw = new juce::DynamicObject();
    raw->setProperty("favorites_count", 321);
    favorited.raw = juce::var(raw);
    identity.refresh(favorited);
    expectEquals(ears.heard, heard + 1);
    expectEquals(identity.shown(local()).tone.favoritesCount, 321);
    expect(identity.shown(local()).tone.isFavorite.value_or(false));
    identity.refresh(favorited);  // nothing new: nobody is told
    expectEquals(ears.heard, heard + 1);
    auto stranger = favorited;
    stranger.id = 999;
    stranger.title = "Another tone";
    identity.refresh(stranger);
    expectEquals(ears.heard, heard + 1);
    expectEquals(identity.shown(local()).tone.title, vox.title);

    identity.removeListener(&ears);
  }
};
static ToneIdentityTests toneIdentityTests;

// The art widget across an image URL change.
struct ToneImageTests : juce::UnitTest {
  ToneImageTests() : juce::UnitTest("ToneImage", "ui") {}

  void runTest() override {
    ImageLoader loader;
    loader.localOverride = [](const juce::String&) {
      juce::Image red(juce::Image::RGB, 64, 64, true);
      red.clear(red.getBounds(), juce::Colours::red);
      return std::optional<juce::Image>(red);
    };
    ToneImage image(loader);
    image.setSize(64, 64);
    const auto settle = [&](const juce::String& url) {
      for (int i = 0; i < 200 && !loader.cached(url); ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
      juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    };
    const auto showsArt = [&] {
      const auto pixel = image.createComponentSnapshot(image.getLocalBounds(), true, 1.0f).getPixelAt(32, 32);
      return pixel.getRed() > 200 && pixel.getGreen() < 60 && pixel.getBlue() < 60;
    };

    beginTest("the picture stays up while the same file loads from another host");
    const juce::String stored = "https://api.test/storage/v1/object/public/images/amp.jpg";
    const juce::String moved = "https://assets.test/amp.jpg";
    image.setTone(stored, "amp", false);
    settle(stored);
    expect(showsArt());
    loader.offline = true;  // the other host never answers
    image.setTone(moved, "amp", false);
    expect(showsArt());
    settle(moved);
    expect(showsArt());

    beginTest("a different picture clears it at once");
    const juce::String other = "https://assets.test/cab.jpg";
    image.setTone(other, "amp", false);
    expect(!showsArt());
    settle(other);
    expect(!showsArt());

    beginTest("a folder's cover image loads from the file URL of its stash copy");
    loader.localOverride = nullptr;
    loader.offline = false;
    juce::TemporaryFile cover(".jpg");
    {
      juce::Image red(juce::Image::RGB, 64, 64, true);
      red.clear(red.getBounds(), juce::Colours::red);
      juce::FileOutputStream out(cover.getFile());
      expect(out.openedOk() && juce::JPEGImageFormat().writeImageToStream(red, out));
    }
    const juce::String local = juce::URL(cover.getFile()).toString(false);
    image.setTone(local, "amp", true);
    settle(local);
    expect(showsArt());
  }
};
static ToneImageTests toneImageTests;

struct ConnectionGateTests : juce::UnitTest {
  ConnectionGateTests() : juce::UnitTest("ConnectionGate", "ui") {}
  void runTest() override {
    beginTest("offline queues the action; retry releases it once online");
    ScriptedSession session;
    session.isOnline = false;
    ConnectionGate gate(session);
    int ran = 0;
    gate.requireConnection([&] { ++ran; });
    expect(gate.problem() == ConnectionGate::Problem::offline);
    expectEquals(ran, 0);
    gate.retry();  // still offline: nothing moves
    expect(gate.problem() == ConnectionGate::Problem::offline);
    session.isOnline = true;
    gate.retry();
    expect(!gate.problem());
    expectEquals(ran, 1);

    beginTest("online runs at once and probes in the background, throttled");
    ScriptedSession live;
    ConnectionGate g2(live);
    g2.requireConnection([&] { ++ran; });
    expectEquals(ran, 2);
    expectEquals(live.probeCalls, 1);
    g2.requireConnection([&] { ++ran; });
    expectEquals(live.probeCalls, 1);  // within the TTL

    beginTest("a single insecure result never alarms; retry forces a probe");
    ScriptedSession flaky;
    flaky.probes = {ToneSession::Probe::insecure, ToneSession::Probe::ok};
    ConnectionGate g3(flaky);
    g3.requireConnection({});
    expect(!g3.problem());  // confirmation pending (2s), no alarm yet
    expectEquals(flaky.probeCalls, 1);

    beginTest("dismiss drops the queued action");
    ScriptedSession off;
    off.isOnline = false;
    ConnectionGate g4(off);
    int never = 0;
    g4.requireConnection([&] { ++never; });
    g4.dismiss();
    off.isOnline = true;
    g4.retry();
    expectEquals(never, 0);
    expect(!g4.problem());
  }
};

struct PitchTests : juce::UnitTest {
  PitchTests() : juce::UnitTest("pitch", "ui") {}
  void runTest() override {
    beginTest("frequency to note");
    const auto a4 = pitch::fromFrequency(440);
    expectEquals(a4.name, juce::String("A"));
    expectEquals(a4.octave, 4);
    expectWithinAbsoluteError(a4.cents, 0.0f, 0.01f);
    const auto sharp = pitch::fromFrequency(277.18f);
    expectEquals(sharp.name, juce::String::fromUTF8("C\xe2\x99\xaf"));
    expectEquals(sharp.octave, 4);
    beginTest("lit bars");
    expectEquals(pitch::litCount(0), 1);
    expectEquals(pitch::litCount(50), pitch::kBarsPerSide);
  }
};

struct OAuthTests : juce::UnitTest {
  OAuthTests() : juce::UnitTest("OAuth", "ui") {}
  void runTest() override {
    beginTest("PKCE: base64url, S256 challenge, fresh randomness");
    // RFC 7636 appendix B.
    expectEquals(oauth::Pkce::challengeFor("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"),
                 juce::String("E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"));
    const auto a = oauth::Pkce::generate(), b = oauth::Pkce::generate();
    expect(a.verifier != b.verifier && a.state != b.state);
    expectEquals(a.challenge, oauth::Pkce::challengeFor(a.verifier));
    expect(!a.verifier.containsAnyOf("+/=") && !a.state.containsAnyOf("+/="));
    expectEquals(a.verifier.length(), 43);  // 32 bytes → 43 unpadded chars
    expectEquals(a.state.length(), 22);     // 16 bytes → 22

    beginTest("authorize URL carries PKCE and the extras");
    oauth::Pkce pkce;
    pkce.challenge = "CH";
    pkce.state = "ST";
    juce::StringPairArray extra;
    extra.set("menubar", "true");
    const juce::URL url(oauth::authorizeUrl("https://www.tone3000.com", "pk_x", "http://127.0.0.1:1234/cb", pkce, extra));
    expectEquals(url.toString(false), juce::String("https://www.tone3000.com/api/v1/oauth/authorize"));
    const auto q = url.getParameterNames(), v = url.getParameterValues();
    auto param = [&](const char* name) { return v[q.indexOf(name)]; };
    expectEquals(param("client_id"), juce::String("pk_x"));
    expectEquals(param("redirect_uri"), juce::String("http://127.0.0.1:1234/cb"));
    expectEquals(param("code_challenge"), juce::String("CH"));
    expectEquals(param("code_challenge_method"), juce::String("S256"));
    expectEquals(param("state"), juce::String("ST"));
    expectEquals(param("menubar"), juce::String("true"));

    beginTest("callback parsing");
    using K = oauth::Callback::Kind;
    auto parse = [](const char* query) { return oauth::Callback::parse(query, "ST"); };
    expect(parse("?code=abc&state=ST").kind == K::code);
    expect(parse("?code=abc&state=OTHER").kind == K::error);
    expectEquals(parse("?code=abc&state=OTHER").error, juce::String("state_mismatch"));
    expect(parse("?canceled=true&state=ST").kind == K::canceled);
    expect(parse("?canceled=true&code=abc&state=ST").kind == K::code);  // a code wins over the flag
    expectEquals(parse("?error=access_denied&state=ST").error, juce::String("access_denied"));
    expectEquals(parse("?state=ST").error, juce::String("missing_code"));
  }
};

struct LoopbackServerTests : juce::UnitTest {
  LoopbackServerTests() : juce::UnitTest("LoopbackServer", "ui") {}
  void runTest() override {
    beginTest("serves one redirect on an ephemeral port and hands over the query");
    LoopbackServer server;
    juce::String query;
    server.onCallback = [&](const juce::String& q) { query = q; };
    expect(server.start());
    expect(server.port() > 0);
    expectEquals(server.redirectUri(), "http://localhost:" + juce::String(server.port()) + "/");

    // The browser's GET, from a worker so the message thread stays free for
    // the callback.
    const juce::URL url("http://127.0.0.1:" + juce::String(server.port()) + "/?code=abc&state=xyz");
    std::atomic<int> status{-1};
    juce::String page;
    std::thread fetcher([&] {
      int code = 0;
      auto stream = url.createInputStream(
          juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress).withConnectionTimeoutMs(3000).withStatusCode(&code));
      if (stream) page = stream->readEntireStreamAsString();
      status = code;
    });
    const auto deadline = juce::Time::getMillisecondCounter() + 5000;
    while ((query.isEmpty() || status < 0) && juce::Time::getMillisecondCounter() < deadline)
      juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    fetcher.join();
    expectEquals(status.load(), 200);
    expect(page.contains("signed in.") && page.contains("return to the TONE3000 Plugin"));
    expectEquals(query, juce::String("code=abc&state=xyz"));

    beginTest("one redirect per flow: the listener is gone afterwards");
    const auto deadline2 = juce::Time::getMillisecondCounter() + 2000;
    while (server.running() && juce::Time::getMillisecondCounter() < deadline2)
      juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    expect(!server.running());
    server.stop();
    expectEquals(server.port(), 0);
  }
};

struct PaginatorTests : juce::UnitTest {
  PaginatorTests() : juce::UnitTest("Paginator", "ui") {}
  void runTest() override {
    using V = std::vector<int>;
    beginTest("seven or fewer pages list them all");
    expect(Paginator::pagesFor(1, 1) == V{1});
    expect(Paginator::pagesFor(4, 7) == V{1, 2, 3, 4, 5, 6, 7});
    beginTest("past seven: head, tail and a window (0 = ellipsis)");
    expect(Paginator::pagesFor(1, 20) == V{1, 2, 3, 4, 0, 20});
    expect(Paginator::pagesFor(3, 20) == V{1, 2, 3, 4, 0, 20});
    expect(Paginator::pagesFor(4, 20) == V{1, 0, 3, 4, 5, 0, 20});
    expect(Paginator::pagesFor(17, 20) == V{1, 0, 16, 17, 18, 0, 20});
    expect(Paginator::pagesFor(18, 20) == V{1, 0, 17, 18, 19, 20});
    expect(Paginator::pagesFor(20, 20) == V{1, 0, 17, 18, 19, 20});
  }
};

// A transport that answers from a script, synchronously, recording requests.
struct ScriptedHttp : HttpTransport {
  struct Sent {
    juce::String url, method, authorization, body;
  };
  std::vector<Sent> sent;
  std::function<HttpResponse(const HttpRequest&)> answer;
  void send(HttpRequest request, std::function<void(HttpResponse)> onDone) override {
    sent.push_back({request.url.toString(true), request.method, request.headers["Authorization"], request.body});
    onDone(answer(request));
  }
};

HttpResponse jsonResponse(int status, const juce::String& body) {
  HttpResponse r;
  r.status = status;
  r.body = body;
  return r;
}

// Two PropertiesFile objects on one file stand in for two host processes.
struct UiPrefsTests : juce::UnitTest {
  UiPrefsTests() : juce::UnitTest("UiPrefs", "ui") {}

  struct Host : UiPrefs::Listener {
    Host(const juce::File& file, juce::InterProcessLock& lock)
        : props(file,
                [&] {
                  juce::PropertiesFile::Options o;
                  o.millisecondsBeforeSaving = -1;
                  o.processLock = &lock;
                  return o;
                }()),
          prefs(&props, &lock) {
      prefs.addListener(this);
    }
    ~Host() override { prefs.removeListener(this); }
    void prefChanged(const juce::String& key) override { heard.add(key); }
    juce::PropertiesFile props;
    UiPrefs prefs;
    juce::StringArray heard;
  };

  void runTest() override {
    const auto file = juce::File::createTempFile("t3k-prefs.xml");
    juce::InterProcessLock lock("TONE3000.ui-preferences.test");
    Host a(file, lock), b(file, lock);

    beginTest("a write merges in the other host's writes instead of overwriting them");
    a.prefs.set(UiPrefs::kTokens, "A");
    b.prefs.setBool(UiPrefs::kShowHints, false);  // b's copy never saw kTokens
    expectEquals(b.prefs.get(UiPrefs::kTokens), juce::String("A"));
    expect(b.heard.contains(UiPrefs::kTokens) && b.heard.contains(UiPrefs::kShowHints));
    Host c(file, lock);  // what is on disk
    expectEquals(c.prefs.get(UiPrefs::kTokens), juce::String("A"));
    expect(!c.prefs.getBool(UiPrefs::kShowHints, true));

    beginTest("sync pulls in changes and removals, telling listeners of each");
    a.heard.clear();
    a.prefs.sync();  // b's hints toggle
    expect(!a.prefs.getBool(UiPrefs::kShowHints, true) && a.heard.contains(UiPrefs::kShowHints));
    a.heard.clear();
    b.prefs.set(UiPrefs::kTokens, "B");
    b.prefs.remove(UiPrefs::kShowHints);
    expectEquals(a.prefs.get(UiPrefs::kTokens), juce::String("A"));
    a.prefs.sync();
    expectEquals(a.prefs.get(UiPrefs::kTokens), juce::String("B"));
    expect(a.prefs.getBool(UiPrefs::kShowHints, true));
    expect(a.heard.contains(UiPrefs::kTokens) && a.heard.contains(UiPrefs::kShowHints));
    a.heard.clear();
    a.prefs.sync();
    expect(a.heard.isEmpty());

    beginTest("a write of the value already held is no write");
    a.prefs.set(UiPrefs::kTokens, "B");
    expect(a.heard.isEmpty());

    file.deleteFile();
  }
};

struct Tone3000ClientTests : juce::UnitTest {
  Tone3000ClientTests() : juce::UnitTest("Tone3000Client", "ui") {}
  void runTest() override {
    beginTest("token payloads round-trip; expiry is absolute");
    const auto fromResponse = Tokens::fromTokenResponse(
        juce::JSON::parse(R"({"access_token":"A","refresh_token":"R","expires_in":3600})"), 1'000);
    expect(fromResponse.has_value());
    expectEquals(fromResponse->expiresAtMs, static_cast<juce::int64>(3'601'000));
    expect(!Tokens::fromTokenResponse(juce::JSON::parse(R"({"refresh_token":"R"})"), 0).has_value());
    const auto back = Tokens::fromVar(fromResponse->toVar());
    expect(back && back->access == "A" && back->refresh == "R" && back->expiresAtMs == fromResponse->expiresAtMs);

    beginTest("tokens persist in prefs and clear on demand");
    UiPrefs prefs;
    ScriptedHttp http;
    Tone3000Client client(http, prefs, "https://api.test", "pk_test");
    client.now = [] { return juce::int64{1'000'000}; };
    expect(!client.authenticated());
    client.setTokens({"A1", "R1", 1'000'000 + 3'600'000});
    expect(client.authenticated());
    {
      Tone3000Client again(http, prefs, "https://api.test", "pk_test");
      expect(again.authenticated() && again.tokens()->access == "A1");
    }

    beginTest("a fresh token is used as is; a near-expired one refreshes first");
    http.answer = [](const HttpRequest& r) {
      if (r.url.toString(false).endsWith("/oauth/token"))
        return jsonResponse(200, R"({"access_token":"A2","refresh_token":"R2","expires_in":3600})");
      return jsonResponse(200, R"({"id":7})");
    };
    juce::String token;
    client.getAccessToken([&](Result<juce::String> r) { token = r ? *r : juce::String(); });
    expectEquals(token, juce::String("A1"));
    expectEquals(static_cast<int>(http.sent.size()), 0);
    client.setTokens({"A1", "R1", 1'000'000 + Tone3000Client::kRefreshLeadMs / 2});
    int updates = 0;
    client.onTokensUpdated = [&](const Tokens&) { ++updates; };
    client.getAccessToken([&](Result<juce::String> r) { token = r ? *r : juce::String(); });
    expectEquals(token, juce::String("A2"));
    expectEquals(updates, 1);
    expectEquals(static_cast<int>(http.sent.size()), 1);
    expect(http.sent[0].body.contains("grant_type=refresh_token") && http.sent[0].body.contains("refresh_token=R1"));
    expectEquals(client.tokens()->access, juce::String("A2"));

    beginTest("401 refreshes once and retries with the new token");
    http.sent.clear();
    int calls = 0;
    http.answer = [&](const HttpRequest& r) {
      if (r.url.toString(false).endsWith("/oauth/token"))
        return jsonResponse(200, R"({"access_token":"A3","refresh_token":"R3","expires_in":3600})");
      return ++calls == 1 ? jsonResponse(401, "{}") : jsonResponse(200, R"({"id":7})");
    };
    juce::var user;
    client.getUser([&](Result<juce::var> r) { user = r ? *r : juce::var(); });
    expectEquals(static_cast<int>(user["id"]), 7);
    expectEquals(static_cast<int>(http.sent.size()), 3);
    expectEquals(http.sent[0].authorization, juce::String("Bearer A2"));
    expectEquals(http.sent[2].authorization, juce::String("Bearer A3"));

    beginTest("a refresh with no verdict from the server keeps the session");
    {
      bool signedOut = false;
      client.onAuthRequired = [&] { signedOut = true; };
      const std::vector<HttpResponse> noVerdict = {
          jsonResponse(0, ""),                                        // offline
          jsonResponse(500, R"({"error":"server_error"})"),           // our proxy's 5xx
          jsonResponse(503, "<html>maintenance</html>"),
          jsonResponse(429, R"({"error":"too_many_requests"})"),
          jsonResponse(403, "<html>captive portal</html>"),           // a proxy, not us
          jsonResponse(200, "<html>captive portal</html>"),
      };
      for (const auto& answer : noVerdict) {
        client.setTokens({"A3", "R3", 0});  // expired
        http.answer = [answer](const HttpRequest&) { return answer; };
        juce::String err;
        client.getAccessToken([&](Result<juce::String> r) { err = r.error; });
        expectEquals(err, juce::String("token_refresh_failed"));
        expect(!signedOut && client.authenticated() && client.tokens()->refresh == "R3",
               "status " + juce::String(answer.status));
      }
      beginTest("the next call after reconnecting refreshes normally");
      http.answer = [](const HttpRequest&) {
        return jsonResponse(200, R"({"access_token":"A9","refresh_token":"R9","expires_in":3600})");
      };
      juce::String token;
      client.getAccessToken([&](Result<juce::String> r) { token = r ? *r : juce::String(); });
      expectEquals(token, juce::String("A9"));
      expect(!signedOut);
    }

    beginTest("a rejected refresh signs out and reports auth_required");
    bool authRequired = false;
    client.onAuthRequired = [&] { authRequired = true; };
    client.setTokens({"A3", "R3", 0});  // expired
    http.answer = [](const HttpRequest&) { return jsonResponse(400, R"({"error":"invalid_grant"})"); };
    juce::String error;
    client.getAccessToken([&](Result<juce::String> r) { error = r.error; });
    expect(authRequired);
    expect(!client.authenticated());
    expectEquals(error, juce::String("token_refresh_failed"));
    expect(!Tokens::fromVar(prefs.getJson(UiPrefs::kTokens)).has_value());
    authRequired = false;
    client.setTokens({"A3", "R3", 0});
    http.answer = [](const HttpRequest&) {
      return jsonResponse(400, R"({"code":400,"error_code":"refresh_token_not_found","msg":"Invalid Refresh Token"})");
    };
    client.getAccessToken([&](Result<juce::String> r) { error = r.error; });
    expect(authRequired && !client.authenticated(), "Supabase-style rejection signs out");

    beginTest("a rejected refresh adopts the pair another host rotated meanwhile");
    authRequired = false;
    client.setTokens({"A4", "R4", 0});
    http.answer = [&](const HttpRequest&) {
      prefs.setJson(UiPrefs::kTokens, Tokens{"A5", "R5", 1'000'000 + 3'600'000}.toVar());  // the other host
      return jsonResponse(400, R"({"error":"invalid_grant"})");
    };
    client.getAccessToken([&](Result<juce::String> r) { token = r ? *r : juce::String(); });
    expectEquals(token, juce::String("A5"));
    expect(!authRequired && client.authenticated());

    beginTest("optional-auth calls fall back to anonymous when the session is gone");
    client.clearTokens();
    http.sent.clear();
    http.answer = [](const HttpRequest&) { return jsonResponse(200, "[]"); };
    HttpResponse anon;
    client.fetchOptionalAuth("/api/v1/plugin/version", {}, [&](Result<HttpResponse> r) { anon = r ? *r : HttpResponse(); });
    expect(anon.ok());
    expectEquals(static_cast<int>(http.sent.size()), 1);
    expect(http.sent[0].authorization.isEmpty());

    beginTest("a content lookup asks for the hash, one page of it");
    {
      UiPrefs lookupPrefs;
      ScriptedHttp lookupHttp;
      Tone3000Client lookup(lookupHttp, lookupPrefs, "https://api.test", "pk_test");
      lookup.now = [] { return juce::int64{1'000'000}; };
      lookup.setTokens({"A1", "R1", 1'000'000 + 3'600'000});
      lookupHttp.answer = [](const HttpRequest&) { return jsonResponse(200, R"({"data":[{"id":5,"tone_id":101}]})"); };
      int toneId = 0;
      lookup.lookupModels("nam-content-v1:ab12", 1, [&](Result<juce::var> r) {
        if (r) toneId = static_cast<int>((*r)["data"][0]["tone_id"]);
      });
      expectEquals(toneId, 101);
      expectEquals(static_cast<int>(lookupHttp.sent.size()), 1);
      expectEquals(lookupHttp.sent[0].url,
                   juce::String("https://api.test/api/v1/models/lookup?content_hash=nam-content-v1%3Aab12&page=1&page_size=1"));
    }

    beginTest("device authorization: the code pair, with the defaults the response leaves out");
    http.sent.clear();
    http.answer = [](const HttpRequest&) {
      return jsonResponse(200, R"({"device_code":"D1","user_code":"BCDF-GHJK",
        "verification_uri":"https://www.tone3000.com/activate",
        "verification_uri_complete":"https://www.tone3000.com/activate?user_code=BCDF-GHJK",
        "expires_in":600,"interval":5})");
    };
    std::optional<DeviceAuthorization> device;
    client.requestDeviceAuthorization([&](Result<DeviceAuthorization> r) {
      if (r) device = *r;
    });
    expect(device.has_value());
    expectEquals(device->deviceCode, juce::String("D1"));
    expectEquals(device->userCode, juce::String("BCDF-GHJK"));
    expectEquals(device->verificationUriComplete, juce::String("https://www.tone3000.com/activate?user_code=BCDF-GHJK"));
    expectEquals(device->intervalS, 5);
    expect(http.sent[0].url.endsWith("/api/v1/oauth/device_authorization"));
    expect(http.sent[0].body == "client_id=pk_test");
    const auto bare = DeviceAuthorization::fromVar(
        juce::JSON::parse(R"({"device_code":"D","user_code":"U","verification_uri":"https://t/activate"})"));
    expect(bare && bare->verificationUriComplete == "https://t/activate" && bare->intervalS == 5 &&
           bare->expiresInS == 600);
    expect(!DeviceAuthorization::fromVar(juce::JSON::parse(R"({"user_code":"U"})")).has_value());

    beginTest("device poll: the grant, the server's pending codes as errors, tokens on approval");
    http.sent.clear();
    http.answer = [](const HttpRequest&) { return jsonResponse(400, R"({"error":"authorization_pending"})"); };
    juce::String pollError;
    client.pollDeviceToken("D1", [&](Result<Tokens> r) { pollError = r ? juce::String() : r.error; });
    expectEquals(pollError, juce::String("authorization_pending"));
    expect(http.sent[0].url.endsWith("/api/v1/oauth/token"));
    expect(http.sent[0].body.contains("grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code"));
    expect(http.sent[0].body.contains("device_code=D1") && http.sent[0].body.contains("client_id=pk_test"));
    http.answer = [](const HttpRequest&) { return jsonResponse(400, R"({"error":"slow_down"})"); };
    client.pollDeviceToken("D1", [&](Result<Tokens> r) { pollError = r ? juce::String() : r.error; });
    expectEquals(pollError, juce::String("slow_down"));
    http.answer = [](const HttpRequest&) {
      return jsonResponse(200, R"({"access_token":"A6","refresh_token":"R6","expires_in":3600})");
    };
    std::optional<Tokens> granted;
    client.pollDeviceToken("D1", [&](Result<Tokens> r) {
      if (r) granted = *r;
    });
    expect(granted && granted->access == "A6" && granted->refresh == "R6");
  }
};

// Sign-in in a process with no browser (Config::signInViaApp, the iOS
// AUv3): the device flow is the sign-in, and a sign-in made in the TONE3000
// app is adopted from the shared preferences. Two UiPrefs on one file stand
// in for the app's and the plugin's processes.
struct Tone3000SessionTests : juce::UnitTest {
  Tone3000SessionTests() : juce::UnitTest("Tone3000Session", "ui") {}

  struct Process {
    Process(const juce::File& file, juce::InterProcessLock& lock)
        : props(file,
                [&] {
                  juce::PropertiesFile::Options o;
                  o.millisecondsBeforeSaving = -1;
                  o.processLock = &lock;
                  return o;
                }()),
          prefs(&props, &lock) {}
    juce::PropertiesFile props;
    UiPrefs prefs;
  };

  struct Ears : ToneSession::Listener {
    explicit Ears(const ToneSession& s) : session(s) {}
    const ToneSession& session;
    int sessionChanges = 0;
    bool sawScreen = false;  // the flow was seen leaving (the sign-in screen came up)
    void reset() { sessionChanges = 0, sawScreen = false; }
    void sessionChanged() override { ++sessionChanges; }
    void authFlowChanged() override {
      sawScreen |= session.authFlow().phase == ToneSession::AuthFlow::Phase::leaving;
    }
  };

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  void runTest() override {
    using Phase = ToneSession::AuthFlow::Phase;
    using DeviceState = ToneSession::AuthFlow::Device::State;
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-stereo");
    if (scenario == nullptr) {
      expect(false, "main-stereo scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    ScriptedHttp http;
    // The device endpoints as the server answers them: a code at once, then
    // "not yet" to every poll until `approved` is set.
    bool approved = false;
    http.answer = [&](const HttpRequest& r) {
      const auto path = r.url.toString(false);
      if (path.endsWith("/oauth/device_authorization"))
        return jsonResponse(200, R"({"device_code":"D1","user_code":"BCDF-GHJK",
          "verification_uri":"https://www.tone3000.com/activate",
          "verification_uri_complete":"https://www.tone3000.com/activate?user_code=BCDF-GHJK",
          "expires_in":600,"interval":1})");
      if (path.endsWith("/oauth/token"))
        return approved ? jsonResponse(200, R"({"access_token":"A2","refresh_token":"R2","expires_in":3600})")
                        : jsonResponse(400, R"({"error":"authorization_pending"})");
      return jsonResponse(200, R"({"id":7,"username":"ada"})");
    };
    const auto file = juce::File::createTempFile("t3k-session.xml");
    juce::InterProcessLock lock("TONE3000.ui-preferences.session-test");
    Process app(file, lock), plugin(file, lock);
    Tone3000Session::Config config;
    config.apiOrigin = "https://api.test";
    config.publishableKey = "pk_test";
    config.signInViaApp = true;
    Tone3000Session session(backend, plugin.prefs, http, config);
    Ears ears(session);
    session.addListener(&ears);
    int browserOpens = 0;
    session.onAuthenticated = [&] { ++browserOpens; };
    const Tokens tokens{"A1", "R1", juce::Time::currentTimeMillis() + 3'600'000};
    const auto access = [&] {
      const auto t = Tokens::fromVar(plugin.prefs.getJson(UiPrefs::kTokens));
      return t ? t->access : juce::String();
    };
    const auto deviceRequests = [&] {
      return static_cast<int>(std::count_if(http.sent.begin(), http.sent.end(), [](const ScriptedHttp::Sent& s) {
        return s.url.endsWith("/oauth/device_authorization");
      }));
    };

    beginTest("signed out, login goes straight to the device code, no browser");
    session.login(ToneSession::LoginIntent::plain);
    const auto& flow = session.authFlow();
    expect(flow.phase == Phase::leaving && flow.deviceOnly);
    expect(flow.device && flow.device->state == DeviceState::waiting && flow.device->userCode == "BCDF-GHJK");
    expect(flow.authorizeUrl.isEmpty());  // nothing to copy: there is no browser path
    expectEquals(deviceRequests(), 1);
    expect(!session.authenticated());

    beginTest("the back arrow abandons it: the code poll and the app watch both stop");
    session.cancelFlow();
    expect(flow.phase == Phase::idle && !flow.device);
    const auto polls = static_cast<int>(http.sent.size());
    app.prefs.setJson(UiPrefs::kTokens, tokens.toVar());  // the app signs in after the dismissal
    pump(Tone3000Session::kAppSignInPollMs + 300);
    expect(flow.phase == Phase::idle);
    expectEquals(ears.sessionChanges, 0);
    expectEquals(static_cast<int>(http.sent.size()), polls);  // no device poll either
    app.prefs.remove(UiPrefs::kTokens);

    beginTest("the app signing in while the page is up finishes the flow by itself");
    ears.reset();
    session.login(ToneSession::LoginIntent::browse);
    expect(flow.phase == Phase::leaving && flow.device.has_value());
    app.prefs.setJson(UiPrefs::kTokens, tokens.toVar());
    expect(!session.authenticated());  // not until the poll re-reads the file
    pump(Tone3000Session::kAppSignInPollMs + 300);
    expect(session.authenticated() && access() == "A1");
    expect(flow.phase == Phase::idle && !flow.device);
    expect(ears.sessionChanges >= 1);
    expectEquals(browserOpens, 1);  // a browse-intent login still lands in the browser
    expect(session.user().has_value() && session.user()->username == "ada");
    session.logout();
    app.prefs.sync();  // the app re-reads the file on its own schedule
    expect(!session.authenticated() && !app.prefs.getJson(UiPrefs::kTokens).isObject());  // one sign-out for both

    beginTest("the code being approved finishes it, and the app watch stops");
    ears.reset();
    http.sent.clear();
    session.login(ToneSession::LoginIntent::plain);
    expect(flow.phase == Phase::leaving && flow.deviceOnly);
    approved = true;
    pump(1500);  // the server's interval is 1 s
    expect(session.authenticated() && access() == "A2");
    expect(flow.phase == Phase::idle);
    expectEquals(browserOpens, 1);  // plain intent: no browser
    app.prefs.sync();
    expect(Tokens::fromVar(app.prefs.getJson(UiPrefs::kTokens)).has_value());  // the app has them too
    approved = false;

    beginTest("already signed in by the app, a gated action simply goes ahead");
    ears.reset();
    http.sent.clear();
    session.login(ToneSession::LoginIntent::plain);
    expect(flow.phase == Phase::idle);
    expect(!ears.sawScreen);  // never showed the page
    expectEquals(deviceRequests(), 0);

    beginTest("a loopback that will not bind falls back to the device code");
    session.logout();
    http.sent.clear();
    auto unbound = config;
    unbound.signInViaApp = false;
    unbound.loopbackAddress = "192.0.2.1";  // TEST-NET-1: on no interface
    Tone3000Session desktop(backend, plugin.prefs, http, unbound);
    desktop.login(ToneSession::LoginIntent::plain);
    const auto& fallback = desktop.authFlow();
    expect(fallback.phase == Phase::leaving && !fallback.deviceOnly);
    expect(fallback.device && fallback.device->state == DeviceState::waiting);
    expect(fallback.authorizeUrl.isEmpty());  // no listener, so no link to copy
    expectEquals(deviceRequests(), 1);
    approved = true;
    pump(1500);
    expect(desktop.authenticated() && fallback.phase == Phase::idle);

    session.removeListener(&ears);
    file.deleteFile();
  }
};


struct DragScrollerTests : juce::UnitTest {
  DragScrollerTests() : juce::UnitTest("DragScroller", "ui") {}

  // A wheel event as JUCE delivers it to the viewport itself (bubbled up
  // from the child it landed on).
  static void wheel(DragScroller& s, float deltaX, float deltaY) {
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), {10.0f, 10.0f}, {}, 0, 0, 0, 0, 0, &s,
                             &s, now, {10.0f, 10.0f}, now, 0, false);
    juce::MouseWheelDetails w{};
    w.deltaX = deltaX;
    w.deltaY = deltaY;
    s.mouseWheelMove(e, w);
  }

  struct Rig {
    DragScroller s{DragScroller::Axis::horizontal};
    juce::Component content;
    Rig() {
      content.setSize(4000, 100);
      s.setSize(400, 100);
      s.setViewedComponent(&content, false);
      s.setViewPosition(1000, 0);
    }
  };

  void runTest() override {
    beginTest("a mostly vertical gesture pans by its vertical delta, sideways jitter ignored");
    {
      Rig r;
      wheel(r.s, 0.001f, -0.05f);  // 11.2px (JUCE: up is negative; the view moves the other way)
      expectEquals(r.s.getViewPositionX(), 1011);
      wheel(r.s, -0.002f, -0.05f);  // jitter flips sign: same direction, and the .2 carried
      expectEquals(r.s.getViewPositionX(), 1022);
    }

    beginTest("a native sideways gesture pans by its own delta");
    {
      Rig r;
      wheel(r.s, 0.05f, 0.001f);
      expectEquals(r.s.getViewPositionX(), 989);
    }

    beginTest("slow gestures accumulate sub-pixel motion instead of rounding up per event");
    {
      Rig r;
      for (int i = 0; i < 10; ++i) wheel(r.s, 0.0f, -0.001f);  // 0.224px each: 2.24px in all
      expectEquals(r.s.getViewPositionX(), 1002);
    }

    // A vertical page, as Settings has: 300px of view over 2000px of content.
    struct Page {
      DragScroller s{DragScroller::Axis::vertical};
      juce::Component content;
      Page() {
        content.setSize(400, 2000);
        s.setSize(400, 300);
        s.setViewedComponent(&content, false);
      }
    };
    using KP = juce::KeyPress;
    const auto key = [](int code, juce::ModifierKeys mods = {}) { return KP(code, mods, 0); };

    beginTest("keys scroll a page: arrows by a line, Page by a page less a line, Home / End to the ends");
    {
      Page p;
      expect(p.s.scrollByKey(key(KP::downKey)));
      expectEquals(p.s.getViewPositionY(), DragScroller::kKeyLineStep);
      expect(p.s.scrollByKey(key(KP::pageDownKey)));
      expectEquals(p.s.getViewPositionY(), 300);  // a line, then a page less a line
      expect(p.s.scrollByKey(key(KP::upKey)));
      expectEquals(p.s.getViewPositionY(), 300 - DragScroller::kKeyLineStep);
      expect(p.s.scrollByKey(key(KP::endKey)));
      expectEquals(p.s.getViewPositionY(), 1700);
      expect(p.s.scrollByKey(key(KP::pageUpKey)));
      expectEquals(p.s.getViewPositionY(), 1700 - (300 - DragScroller::kKeyLineStep));
      expect(p.s.scrollByKey(key(KP::homeKey)));
      expectEquals(p.s.getViewPositionY(), 0);
    }

    beginTest("a key at an end is still spent, and never hands the page's keys on");
    {
      Page p;
      expect(p.s.scrollByKey(key(KP::upKey)));  // already at the top
      expectEquals(p.s.getViewPositionY(), 0);
      p.s.scrollByKey(key(KP::endKey));
      expect(p.s.scrollByKey(key(KP::downKey)));
      expectEquals(p.s.getViewPositionY(), 1700);
    }

    beginTest("cross-axis arrows, modified arrows and other keys are not the page's");
    {
      Page p;
      expect(!p.s.scrollByKey(key(KP::leftKey)));
      expect(!p.s.scrollByKey(key(KP::rightKey)));
      expect(!p.s.scrollByKey(key(KP::downKey, juce::ModifierKeys::shiftModifier)));
      expect(!p.s.scrollByKey(key(KP::spaceKey)));
      expect(!p.s.scrollByKey(key(KP::returnKey)));
      expectEquals(p.s.getViewPositionY(), 0);
    }

    beginTest("a page that fits takes no keys (they stay with the host)");
    {
      Page p;
      p.content.setSize(400, 200);
      expect(!p.s.scrollByKey(key(KP::downKey)));
      expect(!p.s.scrollByKey(key(KP::endKey)));
    }

    beginTest("reveal scrolls the least that shows a control with its margin, and not at all when it shows");
    {
      Page p;
      juce::Component control;
      p.content.addAndMakeVisible(control);
      control.setBounds(20, 1000, 200, 40);
      p.s.reveal(control, 48);  // below the view: its bottom edge lands 48px above the view's
      expectEquals(p.s.getViewPositionY(), 1040 + 48 - 300);
      const int settled = p.s.getViewPositionY();
      p.s.reveal(control, 48);  // in view: stays put
      expectEquals(p.s.getViewPositionY(), settled);
      p.s.scrollByKey(key(KP::endKey));
      p.s.reveal(control, 48);  // above the view: its top lands 48px below the view's
      expectEquals(p.s.getViewPositionY(), 1000 - 48);
      control.setBounds(20, 1000, 200, 400);  // taller than the view: its top wins
      p.s.scrollByKey(key(KP::endKey));
      p.s.reveal(control, 48);
      expectEquals(p.s.getViewPositionY(), 1000 - 48);
      juce::Component elsewhere;  // not on the page: ignored
      elsewhere.setBounds(0, 0, 10, 10);
      p.s.reveal(elsewhere, 48);
      expectEquals(p.s.getViewPositionY(), 1000 - 48);
    }

    beginTest("reveal of a control inside a nested scroller aims at the part of it that scroller shows");
    {
      Page p;
      // A 100px-tall lane at y=1000 on the page, showing one 100px slice of a 1000px strip.
      juce::Viewport lane;
      juce::Component strip, control;
      p.content.addAndMakeVisible(lane);
      lane.setBounds(0, 1000, 400, 100);
      strip.setSize(400, 1000);
      lane.setViewedComponent(&strip, false);
      strip.addAndMakeVisible(control);
      control.setBounds(0, 900, 400, 40);  // the lane has scrolled it out of its view
      p.s.reveal(control, 0);
      expectEquals(p.s.getViewPositionY(), 1100 - 300);  // the lane's frame, not the control's far-off spot
      lane.setViewPosition(0, 900);  // now the lane shows it, at the lane's top
      p.s.scrollByKey(key(KP::homeKey));
      p.s.reveal(control, 0);
      expectEquals(p.s.getViewPositionY(), 1040 - 300);
    }

    beginTest("a menu's list takes no keys itself: its owner walks the rows");
    {
      DragScroller list{DragScroller::Axis::vertical, DragScroller::Keys::none};
      juce::Component rows;
      rows.setSize(200, 2000);
      list.setSize(200, 300);
      list.setViewedComponent(&rows, false);
      expect(!list.keyPressed(key(KP::downKey)));
      expectEquals(list.getViewPositionY(), 0);
      expect(list.scrollByKey(key(KP::downKey)));  // the primitive is still there for an owner that wants it
      expectEquals(list.getViewPositionY(), DragScroller::kKeyLineStep);
      Page page;
      expect(page.s.keyPressed(key(KP::downKey)));  // a page's keys are its own
      expectEquals(page.s.getViewPositionY(), DragScroller::kKeyLineStep);
    }

    beginTest("add-tile menu: the approved 7-category tree, all 31 kinds present");
    {
      // Menu MODEL capture (headless): the gallery's empty-slot AddTile is not
      // rendered in a capturable scenario, so the categorized add menu is
      // asserted on its model — the exact Item tree the "+" opens — and
      // printed. A regression to the flat 25-row list (or a missing kind)
      // fails here. Growth history: 30 kinds until vibrato landed in
      // Modulation (right after Uni-Mod) on 2026-12-15 -- OLD count was 30;
      // 31 until phaser; 32 until autowah landed as the 10th Modulation leaf
      // (after phaser) -- OLD count was 32.
      // The tile needs a live Services& (stored, never dereferenced by
      // menuItems()); the ScaledHost mock stack provides one.
      const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
      const auto* scenario = fixtures.find("main-mono");
      if (scenario == nullptr) {
        expect(false, "main-mono scenario missing");
        return;
      }
      MockBackend backend(scenario->data);
      juce::DocumentWindow window("add menu", juce::Colours::black, 0);
      ScaledHost host(backend, *scenario, fixtures.root);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      juce::MessageManager::getInstance()->runDispatchLoopUntil(400);
      struct Probe : t3k::ui::AddTile {
        using AddTile::AddTile;
        auto items() { return menuItems(); }  // protected in the base
      };
      Probe tile(host.sharedServices(), "insert-test", 96);
      std::vector<juce::String> kinds;
      tile.onAddEffect = [&](const std::string&, const juce::String& k) { kinds.push_back(k); };
      const auto items = tile.items();
      // Paste + the 7 categories + the two base-class local-file-load rows.
      expect(items.size() == 10u);
      expect(items[0].label == "Paste");
      const juce::String expectedCats[7] = {"Utility", "Delays", "Reverb", "Modulation",
                                            "Dynamics", "Drive", "Amp"};
      const juce::String expectedLeaves[7][11] = {
          {"Wave", "Volume"},
          {"Delay", "Studio Delay", "BBD Delay", "Cabinet", "Cabinet", "EP Tape"},
          {"Reverb", "Spring Reverb", "Vintage Spring", "Ocean Reverb", "Convolver",
           "Retro Reverb", "Rack Reverb", "Studio Reverb"},
          // The "Cabinet" entries in Delays/Modulation are the SHIPPED
          // addLeafLabel fall-through (AddTile.cpp: tapeEcho/rackDelay/
          // juneChorus/bbdChorus have no case and hit the final
          // `return "Cabinet";`) -- pinned as-is, not a typo here.
          {"Chorus", "Tremolo", "Amp Tremolo", "Cabinet", "Cabinet", "C-1 Chorus",
           "Studio Chorus", "Uni-Mod", "Vibrato", "Phaser", "Auto Wah"},
          {"Compressor", "FET Compressor", "Studio Compressor", "Stress-8"},
          {"Overdrive", "Imperator", "Timotheos", "Echo Boost"}, {"NAM Amp", "Cabinet"}};
      const int expectedCount[7] = {2, 6, 8, 11, 4, 4, 2};  // Delays 5->6 (eptape); Reverb 7->8 (ampspring); Dynamics 3->4 (stress8); Modulation 10->11 (c1Chorus)
      int total = 0;
      for (int c = 0; c < 7; ++c) {
        const auto& cat = items[1 + c];
        std::cout << "  [menu] " << cat.label;
        expect(cat.label == expectedCats[c]);
        expect(cat.submenu.size() == static_cast<size_t>(expectedCount[c]));
        for (const auto& leaf : cat.submenu) {
          std::cout << " " << leaf.label;
          expect(leaf.submenu.empty());  // leaves have no further nesting
        }
        std::cout << " (count=" << cat.submenu.size() << " expected=" << expectedCount[c]
                  << " kinds:";
        for (const auto& leaf : cat.submenu)
          std::cout << " " << (leaf.onSelect ? "ok" : "NOSEL");
        std::cout << std::endl;
        for (int i = 0; i < expectedCount[c]; ++i) {
          if (cat.submenu[i].label != expectedLeaves[c][i])
            std::cout << "  MISMATCH[" << c << "][" << i << "]: '" << cat.submenu[i].label
                      << "' != '" << expectedLeaves[c][i] << "'\n";
          expect(cat.submenu[i].label == expectedLeaves[c][i]);
        }
        total += expectedCount[c];
      }
      expect(total == 37);  // OLD pin was 36 (pre-eptape), 35 (pre-ampspring), 34 (pre-stress8)
      for (int c = 0; c < 7; ++c)
        for (const auto& leaf : items[1 + c].submenu)
          if (leaf.onSelect) {
            kinds.clear();
            leaf.onSelect();
            expect(kinds.size() == 1);
          }
    }

    beginTest("node-view add menu: the same 7 categories / 37 iconed leaves");
    {
      // The node view's empty-slot menu builds from the SAME shared table as
      // the gallery's AddTile menu: seven categories, 37 leaves (36 until
      // eptape landed -- OLD count was 36, 35 until ampspring), each leaf a
      // bare kind label with the NODE artwork for its kind (nodeKindIcon),
      // no "+" icon. A regression to the flat 18-row list (or a missing kind
      // or icon) fails here.
      const auto cats = t3k::ui::effectMenuCategories();
      std::vector<std::string> added;
      const auto items = t3k::ui::nodeview::NodeView::addMenuItems(
          [&](const std::string& k) { added.push_back(k); });
      expect(items.size() == cats.size());
      int total = 0;
      for (size_t c = 0; c < items.size() && c < cats.size(); ++c) {
        expect(items[c].label == cats[c].label);
        expect(items[c].help == cats[c].help);
        expect(items[c].submenu.size() == cats[c].kinds.size());
        for (size_t i = 0; i < items[c].submenu.size() && i < cats[c].kinds.size();
             ++i) {
          const auto& leaf = items[c].submenu[i];
          const auto& spec = cats[c].kinds[i];
          expect(leaf.submenu.empty());  // leaves have no further nesting
          expect(leaf.svg == t3k::ui::nodeKindIcon(spec.kind));
          expect(leaf.svg != nullptr);  // every leaf carries its kind icon
          expect(leaf.icon == std::nullopt);  // no "+" (or other) glyph rows
          expect(leaf.help == spec.help);
          expect(leaf.label == juce::String(nodeview::Model::paletteLabel(spec.kind)));
          total++;
        }
      }
      expect(total == 37);  // OLD pin was 36 (pre-eptape), 35 (pre-ampspring), 34 (pre-stress8)
      // Every leaf's kind reaches the add callback exactly once (nothing
      // lost, nothing doubled across categories).
      for (const auto& cat : items)
        for (const auto& leaf : cat.submenu)
          if (leaf.onSelect) {
            added.clear();
            leaf.onSelect();
            expect(added.size() == 1);
          }
    }

    beginTest("context menu: a category row auto-opens its submenu on hover");
    {
      // Hover a category row -> after the intent delay its submenu opens,
      // VERTICALLY CENTERED on the trigger row (its midpoint on the row's
      // centre) at the submenu's REAL laid-out height (the constructor sizes
      // the panel: 2 borders + 2 pads + rows x 34). The submenu PERSISTS no
      // matter where the mouse goes: leaving both the row and the submenu
      // does not close it. It closes ONLY on a leaf pick, an outside press,
      // Escape, or a switch to a different category (which replaces it).
      // Headless: the row's onHover hook stands in for real pointer
      // enter/exit; openAt needs the context inside an OverlayHost, so a
      // minimal stub supplies the overlay layer.
      struct OverlayHostStub : public t3k::ui::OverlayHost, public juce::Component {
        juce::Component layer;
        juce::Component& overlayLayer() override { return layer; }
      };
      juce::DocumentWindow window("menu hover", juce::Colours::black, 0);
      OverlayHostStub host;
      juce::Component ctx;
      host.layer.setSize(640, 480);
      ctx.setBounds(200, 100, 240, 120);
      host.layer.addAndMakeVisible(ctx);
      host.addAndMakeVisible(host.layer);  // the stub IS the parent-chain host
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      juce::MessageManager::getInstance()->runDispatchLoopUntil(200);

      auto makeLeaf = [](const juce::String& label) {
        t3k::ui::ContextMenu::Item it;
        it.label = label;
        it.help = t3k::ui::help::Key::addEffectDelay;
        return it;
      };
      // Category A: SIX submenu items (the Reverb shape) -> the real 218-px
      // height, so the centering formula is pinned against a tall panel,
      // not a 1-item stub. Category B: two items (the replace check).
      t3k::ui::ContextMenu::Item a;
      a.label = "Delays";
      a.help = t3k::ui::help::Key::addEffectsCatDelays;
      for (const auto& n : {"Delay", "Studio Delay", "BBD Delay", "Reverb", "Spring", "Ocean"})
        a.submenu.push_back(makeLeaf(n));
      t3k::ui::ContextMenu::Item b;
      b.label = "Drive";
      b.help = t3k::ui::help::Key::addEffectsCatDrive;
      b.submenu.push_back(makeLeaf("Overdrive"));
      b.submenu.push_back(makeLeaf("Cabinet"));
      t3k::ui::ContextMenu menu({std::move(a), std::move(b)});
      menu.openAt(ctx, {10, 10});
      expect(menu.isOpen());
      auto* rowA = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(0));
      auto* rowB = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(1));
      expect(rowA != nullptr && rowB != nullptr);
      if (rowA != nullptr && rowB != nullptr) {
        expect(rowA->onHover != nullptr);
        // Not open before the intent (the layer holds ctx + the menu).
        expect(host.layer.getNumChildComponents() == 2);
        rowA->onHover(true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(
            t3k::ui::ContextMenu::kHoverIntentMs + 150);
        // The submenu opened: a SECOND ContextMenu in the overlay layer.
        t3k::ui::ContextMenu* sub = nullptr;
        for (auto* c : host.layer.getChildren())
          if (auto* m = dynamic_cast<t3k::ui::ContextMenu*>(c))
            if (m != &menu) sub = m;
        expect(sub != nullptr);
        if (sub != nullptr) {
          // The REAL laid-out height of the 6-item panel: borders + padding
          // + 6 x 34-px rows. If the panel were unsized at open time (the
          // suspected top-alignment cause) this would be 0 and the formula
          // below would degenerate to top-alignment.
          const int realH = t3k::ui::Popover::kBorder * 2 + t3k::ui::ContextMenu::kPad * 2 +
                            MenuRow::kContext.height * 6;
          expect(sub->getHeight() == realH);
          // Centered on the trigger row: the submenu's top-left Y == the
          // row's centre Y (in the overlay layer) minus half the REAL
          // height. The row's box is measured from the ROW (its offset within
          // the menu included), matching the placement. This layout (row near
          // y 134, 218-px submenu in a 480-px-tall overlay) leaves the
          // placement unclamped.
          const auto rowBox = host.layer.getLocalArea(rowA, rowA->getLocalBounds());
          const int expectedY = rowBox.getCentreY() - sub->getHeight() / 2;
          expect(std::abs(sub->getY() - expectedY) <= 1);
          // Persistent open: the mouse leaves the TRIGGER ROW and the
          // SUBMENU alike (no pointer is anywhere near either) and the
          // submenu STAYS open -- there is no close-on-exit path any more.
          rowA->onHover(false);
          juce::MessageManager::getInstance()->runDispatchLoopUntil(700);
          expect(sub->isOpen());
          // Hovering a DIFFERENT category replaces it (after its own
          // intent): the old 218-px panel goes, the 2-item one (82 px) up.
          rowB->onHover(true);
          juce::MessageManager::getInstance()->runDispatchLoopUntil(
              t3k::ui::ContextMenu::kHoverIntentMs + 150);
          sub = nullptr;
          for (auto* c : host.layer.getChildren())
            if (auto* m = dynamic_cast<t3k::ui::ContextMenu*>(c))
              if (m != &menu) sub = m;
          expect(sub != nullptr && sub->getHeight() ==
                 t3k::ui::Popover::kBorder * 2 + t3k::ui::ContextMenu::kPad * 2 +
                 MenuRow::kContext.height * 2);
          // An outside press closes it too -- but the headless harness
          // cannot inject one (this JUCE fork's MouseInputSource has no
          // public event-injection API, and a direct component mouseDown
          // bypasses the global outside-press watcher; the testbed's
          // scenarios close menus via close() for the same reason). The
          // watcher itself is exercised by the e2e drag suite on a live
          // X display. What IS reachable headless: Escape.
          rowA->onHover(true);
          juce::MessageManager::getInstance()->runDispatchLoopUntil(
              t3k::ui::ContextMenu::kHoverIntentMs + 150);
          sub = nullptr;
          for (auto* c : host.layer.getChildren())
            if (auto* m = dynamic_cast<t3k::ui::ContextMenu*>(c))
              if (m != &menu) sub = m;
          if (sub != nullptr)
            sub->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
          juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
          int menus = 0;
          for (auto* c : host.layer.getChildren())
            if (dynamic_cast<t3k::ui::ContextMenu*>(c) != nullptr) ++menus;
          expect(menus == 1);
        }
      }
      menu.close();
      window.setVisible(false);
    }

    beginTest("context menu: a second click on an open category closes its submenu");
    {
      // Click-to-toggle: the first click on a category row opens its submenu,
      // a second click on the SAME row closes it and drops the armed open
      // intent (so a lingering pointer does not re-open it after the 400 ms
      // intent). Headless: the row's onClick hook stands in for a real click
      // and onHover for a real pointer enter; the dropped intent is observed
      // by the submenu NOT re-opening once the (armed) intent delay elapses
      // after the closing click.
      struct OverlayHostStub : public t3k::ui::OverlayHost, public juce::Component {
        juce::Component layer;
        juce::Component& overlayLayer() override { return layer; }
      };
      juce::DocumentWindow window("menu toggle", juce::Colours::black, 0);
      OverlayHostStub host;
      juce::Component ctx;
      host.layer.setSize(640, 480);
      ctx.setBounds(200, 100, 240, 120);
      host.layer.addAndMakeVisible(ctx);
      host.addAndMakeVisible(host.layer);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      juce::MessageManager::getInstance()->runDispatchLoopUntil(200);

      auto makeLeaf = [](const juce::String& label) {
        t3k::ui::ContextMenu::Item it;
        it.label = label;
        it.help = t3k::ui::help::Key::addEffectDelay;
        return it;
      };
      t3k::ui::ContextMenu::Item cat;
      cat.label = "Dynamics";
      cat.help = t3k::ui::help::Key::addEffectsCatDynamics;
      cat.submenu.push_back(makeLeaf("Comp"));
      cat.submenu.push_back(makeLeaf("FET Comp"));
      cat.submenu.push_back(makeLeaf("Studio Comp"));
      t3k::ui::ContextMenu menu({std::move(cat)});
      menu.openAt(ctx, {10, 10});
      expect(menu.isOpen());
      auto* row = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(0));
      expect(row != nullptr && row->onClick != nullptr);
      if (row != nullptr && row->onClick != nullptr) {
        auto countSubmenus = [&] {
          int n = 0;
          for (auto* c : host.layer.getChildren())
            if (auto* m = dynamic_cast<t3k::ui::ContextMenu*>(c))
              if (m != &menu) ++n;
          return n;
        };
        expect(countSubmenus() == 0);
        // A real pointer is over the row: the 400 ms open intent is armed.
        row->onHover(true);
        // The first click opens the submenu immediately (the armed intent is
        // redundant; the guard keeps the later intent-fire from double-opening).
        row->onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        expect(countSubmenus() == 1);
        // A second click on the SAME row closes it and drops the armed intent.
        row->onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        expect(countSubmenus() == 0);
        // The armed intent was dropped: waiting out the 400 ms intent (armed
        // above) does NOT re-open the submenu -- a lingering pointer stays
        // closed. (Without the intent drop the pending timer would re-open it.)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(
            t3k::ui::ContextMenu::kHoverIntentMs + 200);
        expect(countSubmenus() == 0);
      }
      menu.close();
      window.setVisible(false);
    }

    beginTest("context menu: a click pins the category (hover can't move it)");
    {
      // The click-to-PIN selection model: a click on a category row pins it —
      // its submenu stays open and the row keeps a persistent SELECTED
      // highlight no matter where the pointer goes; hovering a DIFFERENT row
      // does nothing (no open, no replace, no close); only a click moves the
      // pin; a second click on the pinned row unpins; a leaf pick, an outside
      // press, or Escape on the submenu closes it AND unpins. With nothing
      // pinned, plain hover-intent behaviour applies (a hover-open does NOT
      // pin). Headless: the row's onClick/onHover hooks stand in for real
      // clicks/pointer moves; the pin state is observed through the row's
      // isSelected() (the persistent-highlight flag) and the submenu panel.
      struct OverlayHostStub : public t3k::ui::OverlayHost, public juce::Component {
        juce::Component layer;
        juce::Component& overlayLayer() override { return layer; }
      };
      juce::DocumentWindow window("menu pin", juce::Colours::black, 0);
      OverlayHostStub host;
      juce::Component ctx;
      host.layer.setSize(640, 480);
      ctx.setBounds(200, 100, 240, 120);
      host.layer.addAndMakeVisible(ctx);
      host.addAndMakeVisible(host.layer);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      juce::MessageManager::getInstance()->runDispatchLoopUntil(200);

      auto makeLeaf = [](const juce::String& label) {
        t3k::ui::ContextMenu::Item it;
        it.label = label;
        it.help = t3k::ui::help::Key::addEffectDelay;
        return it;
      };
      t3k::ui::ContextMenu::Item a;
      a.label = "Delays";
      a.help = t3k::ui::help::Key::addEffectsCatDelays;
      for (const auto& n : {"Delay", "Studio Delay", "BBD Delay", "Reverb", "Spring", "Ocean"})
        a.submenu.push_back(makeLeaf(n));
      t3k::ui::ContextMenu::Item b;
      b.label = "Drive";
      b.help = t3k::ui::help::Key::addEffectsCatDrive;
      b.submenu.push_back(makeLeaf("Overdrive"));
      b.submenu.push_back(makeLeaf("Cabinet"));
      t3k::ui::ContextMenu menu({std::move(a), std::move(b)});
      menu.openAt(ctx, {10, 10});
      auto* rowA = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(0));
      auto* rowB = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(1));
      expect(rowA != nullptr && rowB != nullptr);
      if (rowA != nullptr && rowB != nullptr) {
        auto submenu = [&] {  // the open SUBMENU panel (not the category menu)
          t3k::ui::ContextMenu* sub = nullptr;
          for (auto* c : host.layer.getChildren())
            if (auto* m = dynamic_cast<t3k::ui::ContextMenu*>(c))
              if (m != &menu) sub = m;
          return sub;
        };
        const int h6 = t3k::ui::Popover::kBorder * 2 + t3k::ui::ContextMenu::kPad * 2 +
                       MenuRow::kContext.height * 6;  // A's 6-item panel
        const int h2 = t3k::ui::Popover::kBorder * 2 + t3k::ui::ContextMenu::kPad * 2 +
                       MenuRow::kContext.height * 2;  // B's 2-item panel
        // (a) click A -> pinned: A's submenu open, A selected, B not.
        expect(submenu() == nullptr);
        rowA->onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        t3k::ui::ContextMenu* sub = submenu();
        expect(sub != nullptr && sub->getHeight() == h6);
        expect(rowA->isSelected() == true);
        expect(rowB->isSelected() == false);
        // (b) hover B for > intent while A is pinned: NOTHING happens — A's
        // submenu is still the one open (not replaced by B's), and B is not
        // selected.
        rowB->onHover(true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(
            t3k::ui::ContextMenu::kHoverIntentMs + 150);
        sub = submenu();
        expect(sub != nullptr && sub->getHeight() == h6);
        expect(rowA->isSelected() == true);
        expect(rowB->isSelected() == false);
        // (c) click B -> the pin MOVES: B's 2-item submenu open, B selected,
        // A unselected (its highlight cleared) and its panel gone.
        rowB->onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        sub = submenu();
        expect(sub != nullptr && sub->getHeight() == h2);
        expect(rowB->isSelected() == true);
        expect(rowA->isSelected() == false);
        // (d) click B again -> unpinned: the submenu closes and B's
        // selected state clears.
        rowB->onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        expect(submenu() == nullptr);
        expect(rowB->isSelected() == false);
        // (e) regression: with nothing pinned, hover-intent STILL opens a
        // submenu — and a hover-open does NOT pin (no selected state).
        rowA->onHover(true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(
            t3k::ui::ContextMenu::kHoverIntentMs + 150);
        sub = submenu();
        expect(sub != nullptr && sub->getHeight() == h6);
        expect(rowA->isSelected() == false);
        // (f) Escape on the submenu closes it AND unpins (asserted on a
        // CLICK-pinned row: the selected state must go with the panel).
        rowA->onHover(false);
        rowA->onClick();  // pin A again
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        sub = submenu();
        expect(sub != nullptr && rowA->isSelected() == true);
        if (sub != nullptr)
          sub->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        expect(submenu() == nullptr);
        expect(rowA->isSelected() == false);
        // (g) a LEAF pick on a pinned submenu closes the submenu and unpins
        // the parent's row (the category menu itself stays open).
        rowA->onClick();  // pin A again
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        sub = submenu();
        expect(sub != nullptr && rowA->isSelected() == true);
        if (sub != nullptr) {
          auto* leaf = dynamic_cast<t3k::ui::MenuRow*>(sub->getChildComponent(0));
          expect(leaf != nullptr && leaf->onClick != nullptr);
          if (leaf != nullptr && leaf->onClick != nullptr) leaf->onClick();
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        expect(menu.isOpen());  // the category menu survives the leaf pick
        expect(submenu() == nullptr);
        expect(rowA->isSelected() == false);
      }
      menu.close();
      window.setVisible(false);
    }

    beginTest("context menu: a pin move leaves NO residual fill on the old row");
    {
      // The 2026-11-28 user-visible bug: pin a category, click a DIFFERENT
      // one (the pin moves), park the pointer away — the OLD row kept a fill.
      // selected_ WAS cleared correctly (the pin test above proves it), so the
      // fill came from juce::Button's INTERNAL over state: a real pointer's
      // mouseUp leaves it at buttonOver and this class's mouseExit override
      // swallows the base reset, so isOver() stays true and the old paint's
      // `highlighted` fill survived. The paint must now depend only on
      // selected_/hovered_. Headless reproduction: a synthetic enter/exit pair
      // drives the explicit flag, and setState(buttonOver) models the exact
      // internal residue a real pointer leaves (this fork's MouseInputSource
      // has no public injection API to make the real path stick).
      struct OverlayHostStub : public t3k::ui::OverlayHost, public juce::Component {
        juce::Component layer;
        juce::Component& overlayLayer() override { return layer; }
      };
      juce::DocumentWindow window("menu pin residual", juce::Colours::black, 0);
      OverlayHostStub host;
      juce::Component ctx;
      host.layer.setSize(640, 480);
      ctx.setBounds(200, 100, 240, 120);
      host.layer.addAndMakeVisible(ctx);
      host.addAndMakeVisible(host.layer);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      juce::MessageManager::getInstance()->runDispatchLoopUntil(200);

      auto makeLeaf = [](const juce::String& label) {
        t3k::ui::ContextMenu::Item it;
        it.label = label;
        it.help = t3k::ui::help::Key::addEffectDelay;
        return it;
      };
      t3k::ui::ContextMenu::Item a;
      a.label = "Delays";
      a.help = t3k::ui::help::Key::addEffectsCatDelays;
      for (const auto& n : {"Delay", "Studio Delay", "BBD Delay", "Reverb", "Spring", "Ocean"})
        a.submenu.push_back(makeLeaf(n));
      t3k::ui::ContextMenu::Item b;
      b.label = "Drive";
      b.help = t3k::ui::help::Key::addEffectsCatDrive;
      b.submenu.push_back(makeLeaf("Overdrive"));
      b.submenu.push_back(makeLeaf("Cabinet"));
      t3k::ui::ContextMenu::Item c;  // never touched: the fill baseline
      c.label = "Amp";
      c.help = t3k::ui::help::Key::addEffectsCatAmp;
      c.submenu.push_back(makeLeaf("NAM Amp"));
      t3k::ui::ContextMenu menu({std::move(a), std::move(b), std::move(c)});
      menu.openAt(ctx, {10, 10});
      auto* rowA = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(0));
      auto* rowB = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(1));
      auto* rowC = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(2));
      jassert(rowA != nullptr && rowB != nullptr && rowC != nullptr);
      if (rowA != nullptr && rowB != nullptr && rowC != nullptr) {
        // Mean luminance of a flat-fill patch (right of the label, left of
        // the chevron) — the region the residual fill lives in.
        auto rowLuma = [](t3k::ui::MenuRow* row) {
          juce::Image img(juce::Image::ARGB, row->getWidth(), row->getHeight(), true);
          juce::Graphics g(img);
          g.fillAll(juce::Colour(0xFF141416));  // the menu panel background behind the row
          row->paintEntireComponent(g, false);
          long long sum = 0;
          int n = 0;
          for (int y = row->getHeight() / 2 - 2; y <= row->getHeight() / 2 + 2; ++y)
            for (int x = row->getWidth() - 34; x <= row->getWidth() - 24; ++x) {
              auto px = img.getPixelAt(x, y);
              sum += (long long)juce::roundToInt(px.getBrightness() * 255.0);
              ++n;
            }
          return static_cast<double>(sum) / n;
        };
        // Pin A, then move the pin to B: the user's Drive -> Reverb sequence.
        rowA->onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        jassert(rowA->isSelected());
        rowB->onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        jassert(rowB->isSelected() && !rowA->isSelected());
        // Park the pointer: it leaves BOTH rows (the synthetic exit runs
        // MenuRow's override — reached through the PUBLIC base virtual, the
        // override itself is protected — which now clears the explicit flag).
        const auto src = juce::Desktop::getInstance().getMainMouseSource();
        auto enterExit = [&](t3k::ui::MenuRow* r, bool enter) {
          auto e = juce::MouseEvent(src, juce::Point<float>(), juce::ModifierKeys(), 0.0f, 0.0f, 0.0f,
                                    0.0f, 0.0f, r, r, juce::Time::getCurrentTime(),
                                    juce::Point<float>(), juce::Time::getCurrentTime(), 0, false);
          if (enter) static_cast<juce::Component&>(*r).mouseEnter(e);
          else static_cast<juce::Component&>(*r).mouseExit(e);
        };
        enterExit(rowA, false);
        enterExit(rowB, false);
        expect(rowA->isSelected() == false);
        expect(rowA->isHovered() == false);
        expect(rowB->isSelected() == true);
        expect(rowB->isHovered() == false);
        // The real pointer's residue: juce::Button's internal state is stuck
        // at buttonOver (mouseUp left it; the swallowed base exit never
        // resets it). The paint must not care.
        rowA->setState(juce::Button::buttonOver);
        // (1) the old row paints EXACTLY like a never-touched row: no fill.
        expect(std::abs(rowLuma(rowA) - rowLuma(rowC)) < 2.0);
        // (2) the pinned row's selected fill is still there (~0.12 white
        // over #141416 adds ~28 luminance).
        expect(rowLuma(rowB) - rowLuma(rowC) > 10.0);
        // (3) the hover fill itself now comes from the EXPLICIT flag: a
        // pointer over the old row shows the 0.08 fill (~19 luminance) and
        // leaving clears it again.
        enterExit(rowA, true);
        expect(rowA->isHovered() == true);
        expect(rowLuma(rowA) - rowLuma(rowC) > 8.0);
        enterExit(rowA, false);
        expect(rowA->isHovered() == false);
        expect(std::abs(rowLuma(rowA) - rowLuma(rowC)) < 2.0);
      }
      menu.close();
      window.setVisible(false);
    }

    beginTest("context menu: a centered submenu clamps only at the overlay edge");
    {
      // The same centered formula with the trigger row near the TOP of the
      // overlay: the centered top would be negative, so placeAt's jlimit is
      // the ONLY thing that moves it -- and only as far as the true
      // off-screen clamp (y == 0), not to top-alignment on the row.
      struct OverlayHostStub : public t3k::ui::OverlayHost, public juce::Component {
        juce::Component layer;
        juce::Component& overlayLayer() override { return layer; }
      };
      juce::DocumentWindow window("menu clamp", juce::Colours::black, 0);
      OverlayHostStub host;
      juce::Component ctx;
      host.layer.setSize(640, 480);
      ctx.setBounds(200, 40, 240, 120);  // the row lands within half a 218-px panel of the top
      host.layer.addAndMakeVisible(ctx);
      host.addAndMakeVisible(host.layer);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      juce::MessageManager::getInstance()->runDispatchLoopUntil(200);

      t3k::ui::ContextMenu::Item cat;
      cat.label = "Reverb";
      cat.help = t3k::ui::help::Key::addEffectsCatReverb;
      for (int i = 0; i < 6; ++i) {
        t3k::ui::ContextMenu::Item it;
        it.label = juce::String("leaf") + juce::String(i);
        it.help = t3k::ui::help::Key::addEffectDelay;
        cat.submenu.push_back(it);
      }
      t3k::ui::ContextMenu menu({std::move(cat)});
      menu.openAt(ctx, {10, 10});
      auto* row = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(0));
      if (row != nullptr) {
        row->onHover(true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(
            t3k::ui::ContextMenu::kHoverIntentMs + 150);
        t3k::ui::ContextMenu* sub = nullptr;
        for (auto* c : host.layer.getChildren())
          if (auto* m = dynamic_cast<t3k::ui::ContextMenu*>(c))
            if (m != &menu) sub = m;
        expect(sub != nullptr);
        if (sub != nullptr) {
          const auto rowBox = host.layer.getLocalArea(row, row->getLocalBounds());
          const int centeredY = rowBox.getCentreY() - sub->getHeight() / 2;
          expect(centeredY < 0);  // the precondition: centering overruns the top
          expect(sub->getY() == 0);  // the true clamp, not the row's top
          expect(sub->getY() + sub->getHeight() <= host.layer.getHeight());
        }
      }
      menu.close();
      window.setVisible(false);
    }

    beginTest("context menu: a submenu stays centered on its row at every content scale");
    {
      // The real-app geometry: a top-level window with a DPI content scale,
      // a root scaled by the fit factor (NativeEditor -> PluginRoot), and the
      // overlay + the node cell as children of the scaled root. The 7-category
      // add menu opens from the node cell and the DYNAMICS row (5th of 7) is
      // hovered: its 3-item submenu must keep its midpoint on the row's
      // centre, measured in GLOBAL (screen) px -- the space the user sees.
      // A regression to anchoring the submenu on the menu's top-left (the old
      // getLocalArea(menu, ...) bug) offsets it by the row's within-menu
      // offset, magnified by the content scale factor.
      struct OverlayHostStub : public t3k::ui::OverlayHost, public juce::Component {
        juce::Component root;
        juce::Component layer;
        juce::Component& overlayLayer() override { return layer; }
      };
      auto makeLeaf = [](const juce::String& label) {
        t3k::ui::ContextMenu::Item it;
        it.label = label;
        it.help = t3k::ui::help::Key::addEffectDelay;
        return it;
      };
      const juce::String cats[7] = {"Utility", "Delays", "Reverb", "Modulation",
                                    "Dynamics", "Drive", "Amp"};
      const t3k::ui::help::Key catHelp[7] = {
          t3k::ui::help::Key::addEffectsCatUtility, t3k::ui::help::Key::addEffectsCatDelays,
          t3k::ui::help::Key::addEffectsCatReverb, t3k::ui::help::Key::addEffectsCatModulation,
          t3k::ui::help::Key::addEffectsCatDynamics, t3k::ui::help::Key::addEffectsCatDrive,
          t3k::ui::help::Key::addEffectsCatAmp};
      for (const auto [dpi, S] : {std::pair<float, float>{1.0f, 1.0f}, {2.0f, 1.7f},
                                  {1.0f, 2.0f}, {2.0f, 2.0f}}) {
        juce::Desktop::getInstance().setGlobalScaleFactor(dpi);
        juce::DocumentWindow window("menu scale", juce::Colours::black, 0);
        OverlayHostStub host;
        host.root.setSize(1024, 578);
        host.root.setTransform(juce::AffineTransform::scale(S));
        host.layer.setBounds(host.root.getLocalBounds());
        host.root.addAndMakeVisible(host.layer);
        juce::Component ctx;  // the node cell the add menu opens from
        ctx.setBounds(120, 20, 200, 120);
        host.root.addAndMakeVisible(ctx);
        host.addAndMakeVisible(host.root);
        window.setContentNonOwned(&host, true);
        window.setVisible(true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
        std::vector<t3k::ui::ContextMenu::Item> items;
        for (int c = 0; c < 7; ++c) {
          t3k::ui::ContextMenu::Item it;
          it.label = cats[c];
          it.help = catHelp[c];
          it.submenu.push_back(makeLeaf(cats[c] + " a"));
          it.submenu.push_back(makeLeaf(cats[c] + " b"));
          it.submenu.push_back(makeLeaf(cats[c] + " c"));
          items.push_back(std::move(it));
        }
        t3k::ui::ContextMenu menu(std::move(items));
        menu.openAt(ctx, {10, 10});
        expect(menu.isOpen());
        // The Dynamics row (index 4): three rows above it, so a top-left
        // anchor would offset the submenu by 4 x 34 + 7 design px from the
        // row's true centre (magnified by the content scale).
        auto* dynRow = dynamic_cast<t3k::ui::MenuRow*>(menu.getChildComponent(4));
        expect(dynRow != nullptr);
        if (dynRow != nullptr) {
          dynRow->onHover(true);
          juce::MessageManager::getInstance()->runDispatchLoopUntil(
              t3k::ui::ContextMenu::kHoverIntentMs + 150);
          t3k::ui::ContextMenu* sub = nullptr;
          for (auto* c : host.layer.getChildren())
            if (auto* m = dynamic_cast<t3k::ui::ContextMenu*>(c))
              if (m != &menu) sub = m;
          expect(sub != nullptr);
          if (sub != nullptr) {
            const auto rowG = dynRow->localAreaToGlobal(dynRow->getLocalBounds());
            const auto subG = sub->localAreaToGlobal(sub->getLocalBounds());
            const float delta = subG.getCentreY() - rowG.getCentreY();
            // The user's requirement: the submenu's midpoint (the middle of
            // the 3, FET Comp) sits level with the Dynamics row (±2 px).
            expect(std::abs(delta) <= 2.0f);
          }
        }
        menu.close();
        window.setVisible(false);
      }
      juce::Desktop::getInstance().setGlobalScaleFactor(1.0f);  // leave it clean
    }

    beginTest("panning() is false for a control at rest, inside a scroller or not");
    {
      Page p;
      juce::Component control;
      p.content.addAndMakeVisible(control);
      expect(!DragScroller::panning(control));
      juce::Component loose;
      expect(!DragScroller::panning(loose));
    }
  }
};

struct ToneModelTests : juce::UnitTest {
  ToneModelTests() : juce::UnitTest("Tone", "ui") {}
  void runTest() override {
    beginTest("Info reads the original description to a screen reader; layout is upstream's");
    const auto described = Tone::parse(juce::JSON::parse(
        R"({"id":999,"gear":"amp","description":"Subscribe to my newsletter!\nUse: crunchy rhythm guitar\nAMP SETTINGS:\nBass: 2.5\nTreble: 7\n\nIncludes: preamp only; no cabinet"})"));
    BlockInfoPanel panel;
    BlockInfoPanel::State info;
    info.authenticated = true;
    info.tone = described;
    info.pageUrl = "https://www.tone3000.com/tones/999";
    panel.setState(info);
    panel.setSize(500, panel.heightFor(500));
    int readouts = 0;
    for (auto* child : panel.getChildren()) {
      expect(dynamic_cast<Paragraph*>(child) == nullptr, "no overview paragraph (upstream layout)");
      if (auto* button = dynamic_cast<juce::Button*>(child))
        expect(button->getButtonText() != "More info", "no More info button (upstream layout)");
      auto handler = child->createAccessibilityHandler();
      if (child->isVisible() && handler && handler->getRole() == juce::AccessibilityRole::staticText &&
          handler->getTitle() == "Description") {
        ++readouts;
        // The whole creator text, as content (description), not a value.
        expect(handler->getDescription().contains("newsletter"));
        expect(handler->getValueInterface() == nullptr);
        expect(child->getWantsKeyboardFocus());
        expect(!child->getMouseClickGrabsKeyboardFocus());
        bool self = true, children = true;
        child->getInterceptsMouseClicks(self, children);
        expect(!self && !children, "the readout lets the mouse through");
      }
    }
    expectEquals(readouts, 1);

    beginTest("withModels patches the parsed list and the raw JSON alike");
    const auto tone = Tone::parse(juce::JSON::parse(
        R"({"id":1,"title":"T","gear":"amp","models_count":2,"a2_models_count":2,"models":[]})"));
    const auto m1 = Model::parse(juce::JSON::parse(R"({"id":10,"name":"Clean","architecture":2})"));
    const auto m2 = Model::parse(juce::JSON::parse(R"({"id":11,"name":"Lead","architecture":2})"));
    const auto patched = tone.withModels({m1, m2});
    expectEquals(static_cast<int>(patched.models.size()), 2);
    expectEquals(patched.models[1].name, juce::String("Lead"));
    const auto round = juce::JSON::parse(patched.toJson());
    expectEquals(round["models"].size(), 2);
    expectEquals(static_cast<int>(round["models"][0]["id"]), 10);
    expectEquals(static_cast<int>(tone.models.size()), 0);  // the source is untouched

    beginTest("the creator's display name is only ever a verified creator's");
    const auto verified = User::parse(juce::JSON::parse(
        R"({"id":7,"username":"amalgamaudio","display_name":"Amalgam Audio","is_verified":true})"));
    expect(verified.isVerified);
    expectEquals(verified.name(), juce::String("Amalgam Audio"));
    const auto plain = User::parse(juce::JSON::parse(R"({"id":8,"username":"staas","display_name":null})"));
    expect(!plain.isVerified);
    expectEquals(plain.name(), juce::String("staas"));
  }
};

struct KnobWheelTests : juce::UnitTest {
  KnobWheelTests() : juce::UnitTest("Knob wheel", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  // A wheel event delivered to `c`, positioned in its own coordinates: the
  // component under the pointer is the event's component, as JUCE does.
  static void wheelTo(juce::Component& c, juce::Point<float> pos, float deltaY,
                      juce::ModifierKeys mods = {}, bool inertial = false, bool reversed = false) {
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), pos, mods, 0, 0, 0, 0, 0, &c, &c,
                             now, pos, now, 0, false);
    juce::MouseWheelDetails w{};  // no defaults of its own: a stray deltaX reads as a sideways gesture
    w.deltaY = deltaY;
    w.isInertial = inertial;
    w.isReversed = reversed;
    c.mouseWheelMove(e, w);
  }

  // One physical click, as JUCE reports it on Windows: WHEEL_DELTA (120)
  // through the 0.5/256 page scaling, so 0.234375 pages. Positive deltaY is
  // what JUCE sends for a forward turn (away from the user), which is what
  // raises a value, so kNotch is a forward click and -kNotch a backward one.
  static constexpr float kNotch = 0.5f * 120.0f / 256.0f;

  static Knob::Options options(int steps = 0) {
    Knob::Options o;
    o.label = "Test";
    o.size = 48;
    o.min = 0.0f;
    o.max = 1.0f;
    if (steps > 0) o.steps = steps;
    return o;
  }

  static juce::Point<float> faceCentre(Knob& k) { return k.faceBounds().getCentre().toFloat(); }

  // A knob inside a horizontal scrolling lane.
  struct Rig {
    DragScroller scroller{DragScroller::Axis::horizontal};
    juce::Component content;
    Knob knob;
    Rig() : knob(options()) {
      content.setSize(4000, 200);
      scroller.setSize(400, 200);
      scroller.setViewedComponent(&content, false);
      content.addAndMakeVisible(knob);
      knob.setBounds(1000, 40, 60, Knob::heightFor(48));
      scroller.setViewPosition(1000, 0);
    }
    juce::Point<float> knobPos() const { return knob.faceBounds().getCentre().toFloat(); }
  };

  void runTest() override {
    beginTest("one click moves one arrow-key step, forward raises, Shift divides by 8");
    {
      // One click is one arrow press (kKeyStep = 1 % of the range), and a
      // forward turn raises the value, the same direction as the knob's own
      // drag and arrow keys, and as the EQ curve and faders one screen away.
      Knob k(options());
      k.setValue(0.5f);
      wheelTo(k, faceCentre(k), kNotch);
      expectWithinAbsoluteError(k.value(), 0.51f, 1.0e-4f);

      // The opposite turn lowers it, by the same amount.
      wheelTo(k, faceCentre(k), -kNotch);
      expectWithinAbsoluteError(k.value(), 0.5f, 1.0e-4f);

      // Natural scrolling flips the delta's sign; the knob follows the hand.
      wheelTo(k, faceCentre(k), -kNotch, {}, /*inertial=*/false, /*reversed=*/true);
      expectWithinAbsoluteError(k.value(), 0.51f, 1.0e-4f);

      Knob fine(options());
      fine.setValue(0.5f);
      wheelTo(fine, faceCentre(fine), kNotch, juce::ModifierKeys::shiftModifier);
      expectWithinAbsoluteError(fine.value(), 0.5f + 0.01f / 8.0f, 1.0e-4f);
    }

    beginTest("the wheel acts over the face only: the label slot is a tap target");
    {
      Knob k(options());
      k.setValue(0.5f);
      const auto below = static_cast<float>(k.faceBounds().getBottom() + 4);
      wheelTo(k, {static_cast<float>(k.getWidth()) / 2.0f, below}, kNotch);
      expectEquals(k.value(), 0.5f);
    }

    beginTest("inertial momentum after the finger lifts changes nothing");
    {
      Knob k(options());
      k.setValue(0.5f);
      wheelTo(k, faceCentre(k), kNotch, {}, /*inertial=*/true);
      expectEquals(k.value(), 0.5f);
    }

    beginTest("the value clamps at both ends");
    {
      Knob k(options());
      k.setValue(0.99f);
      for (int i = 0; i < 40; ++i) wheelTo(k, faceCentre(k), kNotch);
      expectEquals(k.value(), 1.0f);
      for (int i = 0; i < 400; ++i) wheelTo(k, faceCentre(k), -kNotch);
      expectEquals(k.value(), 0.0f);
    }

    beginTest("a detented knob steps one detent per notch and carries fractions");
    {
      Knob k(options(/*steps=*/5));  // unit = 0.25
      k.setValue(0.0f);
      wheelTo(k, faceCentre(k), kNotch);
      expectWithinAbsoluteError(k.value(), 0.25f, 1.0e-5f);
      wheelTo(k, faceCentre(k), kNotch);
      expectWithinAbsoluteError(k.value(), 0.5f, 1.0e-5f);
      wheelTo(k, faceCentre(k), -kNotch);
      expectWithinAbsoluteError(k.value(), 0.25f, 1.0e-5f);

      // A tenth of a notch does nothing; ten of them make exactly one detent.
      Knob slow(options(/*steps=*/5));
      slow.setValue(0.0f);
      for (int i = 0; i < 9; ++i) wheelTo(slow, faceCentre(slow), kNotch / 10.0f);
      expectEquals(slow.value(), 0.0f);
      wheelTo(slow, faceCentre(slow), kNotch / 10.0f);
      expectWithinAbsoluteError(slow.value(), 0.25f, 1.0e-5f);
    }

    beginTest("a burst brackets one host gesture and swallows echoes until it ends");
    {
      Knob k(options());
      k.setValue(0.5f);
      int begins = 0, ends = 0;
      k.onDragStateChange = [&](bool dragging) { (dragging ? begins : ends)++; };

      for (int i = 0; i < 3; ++i) wheelTo(k, faceCentre(k), kNotch);
      expectEquals(begins, 1);
      expectEquals(ends, 0);

      const float during = k.value();
      k.setValue(0.9f);  // an automation echo mid-burst
      expectEquals(k.value(), during);

      pump(400);  // longer than the burst gap
      expectEquals(ends, 1);
      k.setValue(0.1f);  // after the burst an echo lands
      expectEquals(k.value(), 0.1f);
    }

    beginTest("a press takes the value over from a burst still in flight");
    {
      Knob k(options());
      k.setValue(0.5f);
      int begins = 0, ends = 0;
      k.onDragStateChange = [&](bool dragging) { (dragging ? begins : ends)++; };
      wheelTo(k, faceCentre(k), kNotch);
      expectEquals(begins, 1);

      const auto now = juce::Time::getCurrentTime();
      const auto at = faceCentre(k);
      const juce::MouseEvent down(juce::Desktop::getInstance().getMainMouseSource(), at,
                                  juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &k, &k, now, at, now, 1,
                                  true);
      k.mouseDown(down);
      expectEquals(ends, 1);  // the wheel gesture closed before the drag's opened
      // While the drag holds the value the wheel stays out of it.
      const float held = k.value();
      wheelTo(k, at, kNotch);
      expectEquals(k.value(), held);
      const juce::MouseEvent up(juce::Desktop::getInstance().getMainMouseSource(), at, {}, 0, 0, 0, 0, 0, &k, &k,
                                now, at, now, 1, false);
      k.mouseUp(up);
    }

    beginTest("a detented knob steps once per notch even from an unsnapped value");
    {
      // 0.51 is not on a detent of five. Stepping from the raw accumulator
      // would emit twice: once to settle onto 0.5, once to step to 0.75.
      Knob k(options());
      k.setValue(0.51f);
      k.setSteps(5);
      int emits = 0;
      k.onChange = [&](float) { ++emits; };
      wheelTo(k, faceCentre(k), kNotch);
      expectEquals(emits, 1);
      expectWithinAbsoluteError(k.value(), 0.75f, 1.0e-5f);
    }

    beginTest("a wheel against a hard stop opens no gesture");
    {
      Knob k(options());
      k.setValue(1.0f);
      int begins = 0, ends = 0;
      k.onDragStateChange = [&](bool dragging) { (dragging ? begins : ends)++; };
      for (int i = 0; i < 3; ++i) wheelTo(k, faceCentre(k), kNotch);
      expectEquals(k.value(), 1.0f);
      expectEquals(begins, 0);
      expectEquals(ends, 0);

      // The same for a detented knob resting on its last detent.
      Knob d(options(/*steps=*/5));
      d.setValue(1.0f);
      int dBegins = 0;
      d.onDragStateChange = [&](bool dragging) { if (dragging) ++dBegins; };
      wheelTo(d, faceCentre(d), kNotch);
      expectEquals(d.value(), 1.0f);
      expectEquals(dBegins, 0);
    }

    // The component under the pointer gets the wheel, as JUCE delivers it;
    // the lane hears only what the knob passes up.
    beginTest("a pan that slides a knob under the pointer does not edit it");
    {
      Rig r;
      r.knob.setValue(0.5f);
      wheelTo(r.scroller, {10.0f, 10.0f}, kNotch);  // the lane starts the burst
      const int afterPan = r.scroller.getViewPositionX();
      expect(afterPan != 1000, "the lane panned");

      wheelTo(r.knob, r.knobPos(), kNotch);  // now under the stationary pointer
      expectEquals(r.knob.value(), 0.5f);
      expect(r.scroller.getViewPositionX() != afterPan, "the pan continued");
    }

    beginTest("the wheel over a knob's label pans the lane");
    {
      Rig r;
      r.knob.setValue(0.5f);
      const auto below = static_cast<float>(r.knob.faceBounds().getBottom() + 4);
      wheelTo(r.knob, {static_cast<float>(r.knob.getWidth()) / 2.0f, below}, kNotch);
      expectEquals(r.knob.value(), 0.5f);
      expect(r.scroller.getViewPositionX() != 1000, "the lane panned");
    }

    beginTest("a burst a knob starts edits it and leaves the lane still");
    {
      Rig r;
      r.knob.setValue(0.5f);
      wheelTo(r.knob, r.knobPos(), kNotch);
      expect(r.knob.value() > 0.5f, "the knob moved");
      expectEquals(r.scroller.getViewPositionX(), 1000);  // the lane did not
    }
  }
};

struct ReadoutTests : juce::UnitTest {
  ReadoutTests() : juce::UnitTest("Readouts", "ui") {}
  void runTest() override {
    beginTest("toFixed is JavaScript's: fixed places, none at 0");
    expectEquals(labels::toFixed(38.4, 0), juce::String("38"));
    expectEquals(labels::toFixed(38.5, 0), juce::String("39"));
    expectEquals(labels::toFixed(-3.26, 1), juce::String("-3.3"));
    expectEquals(labels::toFixed(5.0, 1), juce::String("5.0"));
    expectEquals(labels::toFixed(48.0, 0), juce::String("48"));

    beginTest("counts are exact under 10,000, then one decimal under 100 of a unit, none above");
    expectEquals(labels::count(0), juce::String("0"));
    expectEquals(labels::count(1234), juce::String("1,234"));
    expectEquals(labels::count(9999), juce::String("9,999"));
    expectEquals(labels::count(10000), juce::String("10K"));
    expectEquals(labels::count(12345), juce::String("12.3K"));
    expectEquals(labels::count(12350), juce::String("12.4K"));
    expectEquals(labels::count(20500), juce::String("20.5K"));
    expectEquals(labels::count(99949), juce::String("99.9K"));
    expectEquals(labels::count(99950), juce::String("100K"));
    expectEquals(labels::count(100200), juce::String("100K"));
    expectEquals(labels::count(123456), juce::String("123K"));
    expectEquals(labels::count(999499), juce::String("999K"));
    expectEquals(labels::count(999500), juce::String("1M"));
    expectEquals(labels::count(150200000), juce::String("150M"));
    expectEquals(labels::count(2150000), juce::String("2.2M"));
    expectEquals(labels::count(1234567890), juce::String("1.2B"));

    beginTest("knob readouts match the web's scales");
    expectEquals(scales::percent().format(0.384), juce::String("38 %"));
    expectEquals(scales::percent().editText(0.384), juce::String("38"));
    expectEquals(scales::gainDb().format(0.5), juce::String("0.0 dB"));
    expectEquals(scales::gainDb().format(0.0), juce::String("-24.0 dB"));
    expectEquals(scales::gateDb().format(0.333), juce::String("-67 dB"));
    expectEquals(scales::tone().format(0.5), juce::String("5.0"));

    beginTest("gate deck readouts mirror the processor's real-unit ranges");
    expectEquals(scales::gateReleaseMs().format(0.0), juce::String("5 ms"));
    expectEquals(scales::gateReleaseMs().format(1.0), juce::String("500 ms"));
    // The defaults (50 ms, 20 ms) land on round normalised values: the
    // MockBackend's seeds and the deck's reset must agree with these.
    expectEquals(scales::gateReleaseMs().format(0.5), juce::String("50 ms"));
    expectWithinAbsoluteError(scales::gateReleaseMs().fromDisplay(50), 0.5, 1e-6);
    expectEquals(scales::gateReleaseMs().format(scales::gateReleaseMs().fromDisplay(100)),
                 juce::String("100 ms"));
    expectEquals(scales::gateHoldMs().format(0.1), juce::String("20 ms"));
    expectEquals(scales::gateHoldMs().format(0.0), juce::String("0 ms"));
    expectEquals(scales::gateRangeDb().format(1.0), juce::String("80 dB"));
    expectEquals(scales::gateRangeDb().format(0.0), juce::String("20 dB"));

    beginTest("pitch readouts mirror the processor's ranges");
    // Semitones, signed, ±24; the centre is 0 (the MockBackend seed). Whole
    // values (STEP on) read whole, anything else to a tenth.
    expectEquals(scales::semitones().format(0.5), juce::String("0 st"));
    expectEquals(scales::semitones().format(0.0), juce::String("-24 st"));
    expectEquals(scales::semitones().format(1.0), juce::String("+24 st"));
    expectEquals(scales::semitones().format(scales::semitones().fromDisplay(-2)), juce::String("-2 st"));
    expectEquals(scales::semitones().format(scales::semitones().fromDisplay(2.5)), juce::String("+2.5 st"));
    expectEquals(scales::semitones().format(scales::semitones().fromDisplay(-0.3)), juce::String("-0.3 st"));
    expectEquals(scales::semitones().editText(0.5), juce::String("0"));
    expectEquals(scales::semitones().editText(scales::semitones().fromDisplay(2.5)), juce::String("2.5"));
    // Tonality: log 1-20 kHz, the top end reads Off (the default seed).
    expectEquals(scales::tonalityHz().format(1.0), juce::String("Off"));
    expectEquals(scales::tonalityHz().format(0.0), juce::String("1.0 kHz"));
    expectWithinAbsoluteError(scales::tonalityHz().toDisplay(scales::tonalityHz().fromDisplay(8000)), 8000.0,
                              1e-6);
    // Buffer: four detents read as the buffer size; typed values snap to
    // the nearest.
    expectEquals(scales::bufferMs().format(0.0), juce::String("20 ms"));
    expectEquals(scales::bufferMs().format(1.0 / 3), juce::String("30 ms"));
    expectEquals(scales::bufferMs().format(2.0 / 3), juce::String("40 ms"));
    expectEquals(scales::bufferMs().format(1.0), juce::String("60 ms"));
    expectWithinAbsoluteError(scales::bufferMs().fromDisplay(28), 1.0 / 3, 1e-6);
    expectWithinAbsoluteError(scales::bufferMs().fromDisplay(55), 1.0, 1e-6);
    expectEquals(scales::offsetMs().format(0.5), juce::String("0 ms"));
    expectEquals(scales::offsetMs().format(0.25), juce::String("12.0 ms L"));
    expectEquals(scales::crossoverHz().format(0.5), juce::String("130 Hz"));
    expectEquals(scales::pan(true).format(0.5), juce::String("C"));
    expectEquals(scales::pan(true).format(0.0), juce::String("100L"));
    expectEquals(scales::pan(false).format(0.75), juce::String("50R"));

    beginTest("NAM Amp knob scales: detent indices round-trip to the stored values");
    // Voice: 3 detents -> stored 0..2 mode index.
    expectEquals(scales::ampFilterMode().format(0.0), juce::String("Neutral"));
    expectEquals(scales::ampFilterMode().format(0.5), juce::String("Warm"));
    expectEquals(scales::ampFilterMode().format(1.0), juce::String("Bright"));
    expectWithinAbsoluteError(knobToStored(scales::ampFilterMode(), 0.5), 1.0, 1e-9);
    expectWithinAbsoluteError(knobFromStored(scales::ampFilterMode(), 2.0), 1.0, 1e-9);
    expectEquals(scales::ampFilterMode().steps.value_or(0), 3);
    // Amp circuit: 36 detents -> stored 0..35 circuit index (Generic first).
    expectEquals(scales::ampToneStackStyle().format(0.0), juce::String("Generic"));
    expectEquals(scales::ampToneStackStyle().format(1.0), juce::String("Console 73"));
    expectWithinAbsoluteError(knobToStored(scales::ampToneStackStyle(), 5.0 / 35), 5.0, 1e-9);
    expectEquals(scales::ampToneStackStyle().format(knobFromStored(scales::ampToneStackStyle(), 5.0)),
                 juce::String("Blond"));
    expectEquals(scales::ampToneStackStyle().steps.value_or(0), 36);
    // Pre/Post: 2 detents, stored is exactly 0/1.
    expectEquals(scales::ampToneStackPre().format(0.0), juce::String("Pre"));
    expectEquals(scales::ampToneStackPre().format(1.0), juce::String("Post"));
    expectWithinAbsoluteError(knobToStored(scales::ampToneStackPre(), 0.6), 1.0, 1e-9);
    expectWithinAbsoluteError(knobToStored(scales::ampToneStackPre(), 0.4), 0.0, 1e-9);
    // Tone stack bands: 0..10, 5 = flat.
    expectEquals(scales::ampToneStackBand().format(0.5), juce::String("5.0"));
    expectEquals(scales::ampToneStackBand().format(1.0), juce::String("10.0"));
    // Graphic EQ: ±10 dB.
    expectEquals(scales::ampEqDb().format(0.5), juce::String("0.0 dB"));
    expectEquals(scales::ampEqDb().format(0.0), juce::String("-10.0 dB"));

    beginTest("paramsFor: the namamp face is the nine control-chain knobs in order");
    ChainItem na;
    na.isNamAmp = true;
    na.effectKind = "namamp";
    na.ampFilterMode = 2;
    na.ampToneStackStyle = 5;
    na.ampToneStackPre = true;
    na.ampToneStackBass = 7.0;
    na.ampGraphicEqB1 = -3.0;
    auto ps = paramsFor(na, false);
    expectEquals(ps.size(), (size_t)9);
    expectEquals(ps[0].param, juce::String("ampFilterMode"));
    expectEquals(ps[1].param, juce::String("ampToneStackStyle"));
    expectEquals(ps[2].param, juce::String("ampToneStackPre"));
    expectEquals(ps[3].param, juce::String("ampToneStackBass"));
    expectEquals(ps[4].param, juce::String("ampToneStackMid"));
    expectEquals(ps[5].param, juce::String("ampToneStackTreb"));
    expectEquals(ps[6].param, juce::String("ampGraphicEqB0"));
    expectEquals(ps[7].param, juce::String("ampGraphicEqB1"));
    expectEquals(ps[8].param, juce::String("ampGraphicEqB2"));
    expectEquals(ps[0].raw, 2.0);
    expectEquals(ps[2].raw, 1.0);
    expectEquals(ps[3].raw, 7.0);
    expectEquals(ps[7].raw, -3.0);

    beginTest("paramsFor: the bbdChorus face is the 11 control knobs in order (no face Mix)");
    ChainItem bbd;
    bbd.effectKind = "bbdChorus";
    auto bbdPs = paramsFor(bbd, false);
    expectEquals(bbdPs.size(), (size_t)11);
    expectEquals(bbdPs[0].param, juce::String("bbdChorusDelay"));
    expectEquals(bbdPs[10].param, juce::String("bbdChorusWave"));

    beginTest("paramsFor: the c1Chorus face is the 5 control knobs in order (no face Mix)");
    ChainItem c1;
    c1.effectKind = "c1Chorus";
    auto c1Ps = paramsFor(c1, false);
    expectEquals(c1Ps.size(), (size_t)5);
    expectEquals(c1Ps[0].param, juce::String("c1ChorusLevel"));
    expectEquals(c1Ps[3].param, juce::String("c1ChorusVibRate"));
    expectEquals(c1Ps[4].param, juce::String("c1ChorusStereoSpread"));

    beginTest("paramsFor: the imperator/timotheos faces carry the 4 pot knobs -- the selects ride the strips");
    // The Clip (Open|Soft|Hard) + Supply (9V|12V|18V) selects ride the tile
    // header as CycleToggle strips (the echoBoost exclusion contract): they
    // must NOT be face knobs -- no dual control.
    ChainItem imp;
    imp.effectKind = "imperator";
    auto impPs = paramsFor(imp, false);
    expectEquals(impPs.size(), (size_t)4);
    expectEquals(impPs[0].param, juce::String("imperatorDrive"));
    expectEquals(impPs[1].param, juce::String("imperatorTone"));
    expectEquals(impPs[2].param, juce::String("imperatorPresence"));
    expectEquals(impPs[3].param, juce::String("imperatorVolume"));
    for (const auto& p : impPs) {
      expect(p.param != juce::String("imperatorClipMode"), "the Clip select must stay off the imperator face");
      expect(p.param != juce::String("imperatorSupply"), "the Supply select must stay off the imperator face");
    }
    ChainItem tim;
    tim.effectKind = "timotheos";
    auto timPs = paramsFor(tim, false);
    expectEquals(timPs.size(), (size_t)4);
    expectEquals(timPs[0].param, juce::String("timotheosDrive"));
    expectEquals(timPs[1].param, juce::String("timotheosBass"));
    expectEquals(timPs[2].param, juce::String("timotheosTone"));
    expectEquals(timPs[3].param, juce::String("timotheosLevel"));
    for (const auto& p : timPs) {
      expect(p.param != juce::String("timotheosClip"), "the Clip select must stay off the timotheos face");
      expect(p.param != juce::String("timotheosSupply"), "the Supply select must stay off the timotheos face");
    }

    beginTest("tile titles: every registered kind names itself; Chorus is chorus's alone");
    // The gallery header title falls back to "Chorus" (the original face) for
    // any kind the title map lacks -- the imperator/timotheos gap that made
    // both tiles read "Chorus" in previews. Loop the add-menu palette (the
    // registered kind list) and hold that line. namamp is the palette's one
    // non-effect entry (NAM Amp blocks carry no gallery tile title).
    for (const auto& kind : t3k::ui::allEffectKinds()) {
      if (kind == "namamp") continue;
      const juce::String t = t3k::ui::tileTitleForKind(kind);
      expect(!t.isEmpty(), kind + " has no tile title");
      if (kind == "chorus")
        expectEquals(t, juce::String("Chorus"));
      else
        expect(t != "Chorus", kind + " falls through to the Chorus fallback");
    }
    expectEquals(t3k::ui::tileTitleForKind("imperator"), juce::String("Imperator"));
    expectEquals(t3k::ui::tileTitleForKind("timotheos"), juce::String("Timotheos"));

    beginTest("ChainState::parse: params.namAmp flags the block and carries the control chain");
    juce::DynamicObject::Ptr namParams = new juce::DynamicObject();
    namParams->setProperty("namAmp", true);
    namParams->setProperty("ampFilterMode", 1);
    namParams->setProperty("ampToneStackStyle", 3);
    namParams->setProperty("ampToneStackPre", true);
    namParams->setProperty("ampToneStackBass", 6.5);
    namParams->setProperty("ampGraphicEqB2", 2.0);
    juce::DynamicObject::Ptr namItem = new juce::DynamicObject();
    namItem->setProperty("blockId", "namamp-1");
    namItem->setProperty("kind", "tone");
    namItem->setProperty("params", juce::var(namParams.get()));
    juce::Array<juce::var> namChain;
    namChain.add(juce::var(namItem.get()));
    juce::DynamicObject::Ptr namRoot = new juce::DynamicObject();
    namRoot->setProperty("chain", juce::var(namChain));
    auto ns = ChainState::parse(juce::var(namRoot.get()));
    expectEquals(ns.chain.size(), (size_t)1);
    const auto& nit = ns.chain[0];
    expect(nit.isNamAmp);
    expectEquals(nit.effectKind, juce::String("namamp"));
    expectEquals(nit.ampFilterMode, 1);
    expectEquals(nit.ampToneStackStyle, 3);
    expect(nit.ampToneStackPre);
    expectWithinAbsoluteError(nit.ampToneStackBass, 6.5, 1e-9);
    expectWithinAbsoluteError(nit.ampGraphicEqB2, 2.0, 1e-9);
  }
};

struct AudioClipTests : juce::UnitTest {
  AudioClipTests() : juce::UnitTest("AudioClip", "ui") {}

  // A sine as a WAV file in memory.
  static juce::MemoryBlock wavFile(double seconds, double rate, int channels, int bits) {
    juce::MemoryBlock file;
    {
      juce::WavAudioFormat format;
      std::unique_ptr<juce::OutputStream> out = std::make_unique<juce::MemoryOutputStream>(file, false);
      const auto options = juce::AudioFormatWriterOptions()
                               .withSampleRate(rate)
                               .withNumChannels(channels)
                               .withBitsPerSample(bits);
      auto writer = format.createWriterFor(out, options);
      const auto count = static_cast<int>(seconds * rate);
      juce::AudioBuffer<float> buffer(channels, count);
      for (int c = 0; c < channels; ++c)
        for (int i = 0; i < count; ++i)
          buffer.setSample(c, i, 0.5f * std::sin(juce::MathConstants<float>::twoPi * 440.0f * static_cast<float>(i) /
                                                 static_cast<float>(rate)));
      writer->writeFromAudioSampleBuffer(buffer, 0, count);
    }
    return file;
  }
  static Result<AudioClip> read(const juce::MemoryBlock& file, const juce::String& name) {
    return AudioClip::read(std::make_unique<juce::MemoryInputStream>(file, false), name);
  }
  static int le(const juce::MemoryBlock& wav, size_t at, int bytes) {
    int value = 0;
    for (int i = 0; i < bytes; ++i) value |= static_cast<int>(static_cast<juce::uint8>(wav[at + static_cast<size_t>(i)])) << (8 * i);
    return value;
  }

  void runTest() override {
    beginTest("a 44.1 kHz stereo 16-bit file becomes mono 48 kHz 24-bit PCM");
    const auto clip = read(wavFile(3.0, 44100, 2, 16), "riff.wav");
    expect(static_cast<bool>(clip), clip.error);
    if (clip) {
      const auto& wav = clip->wav;
      expect(juce::String::fromUTF8(static_cast<const char*>(wav.getData()), 4) == "RIFF");
      expectEquals(le(wav, 20, 2), 1);       // PCM
      expectEquals(le(wav, 22, 2), 1);       // mono
      expectEquals(le(wav, 24, 4), 48000);   // sample rate
      expectEquals(le(wav, 34, 2), 24);      // bits
      expectEquals(le(wav, 40, 4), static_cast<int>(wav.getSize()) - 44);
      expectWithinAbsoluteError(clip->seconds, 3.0, 0.01);
      expectWithinAbsoluteError(static_cast<double>(wav.getSize() - 44) / 3.0 / 48000.0, 3.0, 0.01);
      expectEquals(static_cast<int>(clip->peaks.size()), AudioClip::kWaveformBars);
      expectEquals(clip->wavName(), juce::String("riff.wav"));
      // The tone survives the rate change at its level and pitch.
      juce::WavAudioFormat format;
      std::unique_ptr<juce::AudioFormatReader> reader(
          format.createReaderFor(new juce::MemoryInputStream(wav, false), true));
      expect(reader != nullptr);
      if (reader != nullptr) {
        juce::AudioBuffer<float> out(1, static_cast<int>(reader->lengthInSamples));
        reader->read(&out, 0, out.getNumSamples(), 0, true, false);
        expectWithinAbsoluteError(out.getMagnitude(24000, 48000), 0.5f, 0.02f);
        int crossings = 0;
        for (int i = 24001; i < 72000; ++i)
          if (out.getSample(0, i - 1) < 0 && out.getSample(0, i) >= 0) ++crossings;
        expectWithinAbsoluteError(crossings, 440, 2);
      }
    }

    beginTest("a 96 kHz file comes down to 48 kHz; a 48 kHz one keeps its length");
    const auto high = read(wavFile(2.5, 96000, 1, 24), "high.wav");
    expect(static_cast<bool>(high), high.error);
    if (high) expectWithinAbsoluteError(high->seconds, 2.5, 0.01);
    const auto same = read(wavFile(2.5, 48000, 1, 24), "same.aiff");
    expect(static_cast<bool>(same), same.error);
    if (same) {
      expectEquals(static_cast<int>(same->wav.getSize()), 44 + 120000 * 3);
      expectEquals(same->wavName(), juce::String("same.wav"));
    }

    beginTest("clips outside 2 to 30 seconds and files that are not audio are refused");
    expect(!read(wavFile(1.5, 44100, 1, 16), "short.wav"));
    expect(!read(wavFile(31.0, 22050, 1, 16), "long.wav"));
    expect(static_cast<bool>(read(wavFile(30.3, 22050, 1, 16), "edge.wav")));
    juce::MemoryBlock junk("not audio at all", 16);
    expect(!read(junk, "junk.wav"));
    expect(!AudioClip::read(nullptr, "none.wav"));

    beginTest("labels");
    expectEquals(AudioClip::timeLabel(12.4), juce::String("0:12"));
    expectEquals(AudioClip::timeLabel(75), juce::String("1:15"));

    beginTest("the similar request carries the kept filters and never a cabinet");
    juce::Array<juce::var> vector;
    vector.add(1.0);
    ToneQuery query;
    query.gear = "pedal";
    query.format = "ir";
    query.text = "ignored";
    auto body = juce::JSON::parse(AudioSearch::requestBody(juce::var(vector), query));
    expectEquals(static_cast<int>(body["limit"]), 24);
    expectEquals(static_cast<int>(body["min_trending_score"]), 1);
    expectEquals(body["gear"][0].toString(), juce::String("pedal"));
    expect(!body.hasProperty("query") && !body.hasProperty("format") && !body.hasProperty("sort"));
    expect(!body.hasProperty("verified"));
    query.verified = true;
    expect(static_cast<bool>(juce::JSON::parse(AudioSearch::requestBody(juce::var(vector), query))["verified"]));
    expectEquals(body["embedding"].size(), 1);
    query.gear = "cab";
    body = juce::JSON::parse(AudioSearch::requestBody(juce::var(vector), query));
    expect(!body.hasProperty("gear"));
    expect(!AudioSearch::offersGear("cab") && AudioSearch::offersGear("amp"));
  }
};

struct ToneQueryTests : juce::UnitTest {
  ToneQueryTests() : juce::UnitTest("ToneQuery", "ui") {}
  void runTest() override {
    beginTest("an empty query is the trending catalog page, scoped to the plugin's architecture");
    ToneQuery q;
    expectEquals(q.requestPath(1, 12, 2), juce::String("/api/v1/tones/search?page=1&page_size=12&architecture=2"));
    expect(q.effectiveSort() == ToneSort::trending);
    expect(!q.hasAdvancedFilters());

    beginTest("text defaults the sort to best match; an explicit sort wins and counts as a filter");
    q.text = " dark ambience ";
    expect(q.effectiveSort() == ToneSort::bestMatch);
    expect(q.requestPath(2, 12, 2).contains("query=dark%20ambience&"));
    expect(!q.requestPath(2, 12, 2).contains("sort="));
    q.sort = ToneSort::popular;
    expect(q.effectiveSort() == ToneSort::popular);
    expect(q.requestPath(2, 12, 2).contains("&sort=downloads-all-time&"));
    expect(q.hasAdvancedFilters());

    beginTest("picking the default sort is no pick; an explicit one stops being explicit when the text makes it the default");
    q = {};
    q.setSort(ToneSort::trending);
    expect(!q.sort.has_value());
    expect(!q.sortIsExplicit() && !q.hasAdvancedFilters());
    q.text = "chime";
    q.setSort(ToneSort::trending);  // now explicit: best match is the default
    expect(q.sort.has_value() && q.sortIsExplicit());
    q.text.clear();
    expect(q.effectiveSort() == ToneSort::trending);
    expect(!q.sortIsExplicit() && !q.hasAdvancedFilters());

    beginTest("list filters use the API's separators with each name escaped on its own");
    q = {};
    q.gear = "amp-cab";
    q.tags = {"metal", "high gain"};
    q.makes = {"Silver Chime", "1965 Slate"};
    q.creators = {"tone3000", "amalgam_audio"};
    q.calibrated = true;
    q.verified = true;
    const auto path = q.requestPath(1, 12, 2);
    expect(path.contains("&gears=amp-cab&"));
    expect(path.contains("&tags=metal_high%20gain&"));
    expect(path.contains("&makes=Silver%20Chime_1965%20Slate&"));
    expect(path.contains("&creators=tone3000,amalgam_audio&"));
    expect(path.contains("&calibrated=true&verified=true&architecture=2"));

    beginTest("calibrated is parked, not sent, under IR gear or the IR format; it comes back with amps");
    q = {};
    q.calibrated = true;
    expect(q.calibratedInForce() && q.hasAdvancedFilters());
    for (const char* ir : {"cab", "space"}) {
      q.gear = ir;
      expect(!q.calibratedApplies() && !q.calibratedInForce() && !q.hasAdvancedFilters());
      expect(!q.requestPath(1, 12, 2).contains("calibrated"));
    }
    q.gear = "amp";
    expect(q.calibratedInForce() && q.requestPath(1, 12, 2).contains("&calibrated=true"));
    q.format = "ir";
    expect(!q.calibratedApplies() && !q.requestPath(1, 12, 2).contains("calibrated"));

    beginTest("the architecture rides along with every format (the API ignores it for IR); < 0 omits it");
    q = {};
    q.format = "ir";
    expectEquals(q.requestPath(1, 12, 2), juce::String("/api/v1/tones/search?page=1&page_size=12&format=ir&architecture=2"));
    q.format = "nam";
    expect(q.requestPath(1, 12, 2).endsWith("&format=nam&architecture=2"));
    expect(q.requestPath(1, 12, -1).endsWith("&format=nam"));

    beginTest("a profile filter pages the user's own stream, by title search and gear alone");
    q = {};
    q.text = " plexi ";
    q.tags = {"metal"};
    q.verified = true;
    q.gear = "pedal";
    q.profile = Profile::favorited;
    expectEquals(q.requestPath(3, 12, 2),
                 juce::String("/api/v1/tones/favorited?page=3&page_size=12&query=plexi&gear=pedal"));
    q.profile = Profile::downloaded;
    q.text.clear();
    q.gear.clear();
    expectEquals(q.requestPath(1, 12, 2), juce::String("/api/v1/tones/downloaded?page=1&page_size=12"));

    beginTest("a paginated payload parses to a page");
    const auto page = TonePage::parse(juce::JSON::parse(
        R"({"data":[{"id":1,"title":"A"},{"id":2,"title":"B"}],"page":2,"page_size":2,"total":5,"total_pages":3})"));
    expectEquals(static_cast<int>(page.data.size()), 2);
    expectEquals(page.page, 2);
    expectEquals(page.totalPages, 3);
  }
};

// The keyboard / screen-reader contract every control signs up to.
struct AccessibilityTests : juce::UnitTest {
  AccessibilityTests() : juce::UnitTest("Accessibility", "ui") {}
  void runTest() override {
    beginTest("help::lead names a control from its hint");
    expectEquals(help::lead("Undo: step back through chain edits."), juce::String("Undo"));
    expectEquals(help::lead("Clear"), juce::String("Clear"));
    expectEquals(help::lead(juce::String()), juce::String());
    expectEquals(help::lead(": odd"), juce::String(": odd"));

    beginTest("buttons take focus from Tab, not from clicks (upstream)");
    IconButton icon(Icon::X);
    expect(icon.getWantsKeyboardFocus());
    expect(!icon.getMouseClickGrabsKeyboardFocus());

    beginTest("a button's name: title, else text, else the hint lead");
    icon.setHelpText(help::text(help::Key::undo));
    expectEquals(icon.accessibleName(), help::lead(help::text(help::Key::undo)));
    expectEquals(icon.createAccessibilityHandler()->getTitle(), icon.accessibleName());
    // The hint bar shows the whole hint; a screen reader gets it without the
    // name it opens with, having just read the name.
    expectEquals(icon.getHelpText(), help::text(help::Key::undo));
    expectEquals(icon.createAccessibilityHandler()->getHelp(),
                 help::spokenHelp(icon.accessibleName(), help::text(help::Key::undo)));
    expect(!icon.createAccessibilityHandler()->getHelp().startsWith(icon.accessibleName()));
    ChromeTextButton save("Save", help::Key::presetSave);
    expectEquals(save.accessibleName(), juce::String("Save"));
    save.setTitle("Save preset");
    expectEquals(save.accessibleName(), juce::String("Save preset"));

    beginTest("a chip's name follows its label; Backspace is its x");
    FilterChip chip("Sort");
    chip.setLabel("Newest");
    expectEquals(chip.accessibleName(), juce::String("Newest"));
    int cleared = 0;
    chip.onClear = [&] { ++cleared; };
    chip.setTrailing(FilterChip::Trailing::clear);
    expect(chip.keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey)));
    expectEquals(cleared, 1);
    chip.setTrailing(FilterChip::Trailing::chevron);
    expect(!chip.keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey)));
    expectEquals(cleared, 1);

    beginTest("a knob is a Tab stop and a slider; arrows step it, Space falls through");
    Knob::Options options;
    options.label = "Input";
    options.scale = &scales::gainDb();
    options.help = help::Key::inputLevel;
    Knob knob(options);
    expect(knob.getWantsKeyboardFocus());
    expect(!knob.getMouseClickGrabsKeyboardFocus());  // a click never focuses (upstream)
    expectEquals(knob.getTitle(), juce::String("Input"));
    knob.setValue(0.5f);
    std::vector<float> emitted;
    int gestures = 0;
    knob.onChange = [&](float v) { emitted.push_back(v); };
    knob.onDragStateChange = [&](bool down) { gestures += down ? 1 : -1; };
    expect(knob.keyPressed(juce::KeyPress(juce::KeyPress::rightKey)));
    expectEquals(static_cast<int>(emitted.size()), 1);
    expectWithinAbsoluteError(emitted.back(), 0.51f, 1e-5f);
    expectEquals(gestures, 0);  // begin and end bracketed the step
    expect(knob.keyPressed(juce::KeyPress(juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier, 0)));
    expectWithinAbsoluteError(emitted.back(), 0.51f - 0.01f / 8, 1e-5f);
    expect(knob.keyPressed(juce::KeyPress(juce::KeyPress::endKey)));
    expectWithinAbsoluteError(emitted.back(), 1.0f, 1e-6f);
    expect(!knob.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)));
    auto handler = knob.createAccessibilityHandler();
    expect(handler->getRole() == juce::AccessibilityRole::slider);
    expectEquals(handler->getValueInterface()->getCurrentValueAsString(), juce::String("24.0 dB"));
    handler->getValueInterface()->setValue(0.0);
    expectWithinAbsoluteError(knob.value(), 0.5f, 1e-6f);

    beginTest("the paginator turns pages with the arrows");
    Paginator pages;
    pages.set(2, 5);
    int turnedTo = 0;
    pages.onPageChange = [&](int p) { turnedTo = p; };
    expect(pages.keyPressed(juce::KeyPress(juce::KeyPress::rightKey)));
    expectEquals(turnedTo, 3);
    expect(pages.keyPressed(juce::KeyPress(juce::KeyPress::leftKey)));
    expectEquals(turnedTo, 1);
    expect(pages.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    expectEquals(turnedTo, 3);
    expect(pages.keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    expectEquals(turnedTo, 1);
    expect(pages.keyPressed(juce::KeyPress(juce::KeyPress::endKey)));
    expectEquals(turnedTo, 5);
    expect(pages.keyPressed(juce::KeyPress(juce::KeyPress::homeKey)));
    expectEquals(turnedTo, 1);
    expectEquals(pages.createAccessibilityHandler()->getValueInterface()->getCurrentValueAsString(),
                 juce::String("Page 2 of 5"));

    beginTest("a pill toggle reads as checked when on");
    PillToggle toggle;
    expect(!toggle.createAccessibilityHandler()->getCurrentState().isChecked());
    toggle.setValue(true, /*animate=*/false);
    expect(toggle.createAccessibilityHandler()->getCurrentState().isChecked());

    beginTest("decoration stays out of the accessibility tree");
    expect(!Avatar().isAccessible());
    expect(!FormatBadge().isAccessible());

    beginTest("text and segmented toggles expose their actual states");
    ChromeTextButton pre("PRE", help::Key::eqPre);
    pre.setToggleable(true);
    pre.setArmed(false);
    auto preHandler = pre.createAccessibilityHandler();
    expect(preHandler->getRole() == juce::AccessibilityRole::toggleButton);
    expect(!preHandler->getCurrentState().isChecked());
    pre.setArmed(true);
    expect(preHandler->getCurrentState().isChecked());
    pre.setArmed(false);
    expect(!preHandler->getCurrentState().isChecked());
    SegmentedText segments({{"Solo", "Solo this chain", nullptr, 16}, {"Invert", "Invert polarity", nullptr, 16}}, SegmentedText::armed());
    auto soloHandler = segments.getChildComponent(0)->createAccessibilityHandler();
    auto invertHandler = segments.getChildComponent(1)->createAccessibilityHandler();
    segments.setOn(1, true);
    expect(!soloHandler->getCurrentState().isChecked());
    expect(invertHandler->getCurrentState().isChecked());
    segments.setOn(1, false);
    expect(!invertHandler->getCurrentState().isChecked());

    beginTest("power buttons expose their initial and changed states and a toggle action");
    ChromeIconButton power(Icon::Power, ChromeIconButton::Tone::power, help::Key::blockPower);
    auto powerHandler = power.createAccessibilityHandler();
    expect(powerHandler->getCurrentState().isCheckable());
    expect(powerHandler->getCurrentState().isChecked());
    power.setOn(false);
    expect(!powerHandler->getCurrentState().isChecked());
    power.onClick = [&] { power.setOn(!power.isOn()); };
    expect(powerHandler->getActions().invoke(juce::AccessibilityActionType::toggle));
    drive::wait(150);
    expect(power.isOn());
    expect(powerHandler->getCurrentState().isChecked());
    expect(!icon.createAccessibilityHandler()->getActions().contains(juce::AccessibilityActionType::toggle));
  }
};

// The focus policy end to end, in a real window: keys and presses enter
// through the peer, as the OS delivers them, so JUCE's own focus plumbing
// (click-to-focus, the tab walk, listeners) is what is under test.
struct FocusPolicyTests : juce::UnitTest {
  FocusPolicyTests() : juce::UnitTest("Focus policy", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }
  // The focused component when it is inside the UI; the window itself
  // holding focus (a DocumentWindow does once the OS activates it) is
  // nothing focused as far as the UI is concerned.
  static juce::Component* focused() {
    auto* f = juce::Component::getCurrentlyFocusedComponent();
    return f != nullptr && dynamic_cast<juce::TopLevelWindow*>(f) == nullptr ? f : nullptr;
  }
  static bool key(juce::ComponentPeer& peer, int code, juce::ModifierKeys mods = {}) {
    return peer.handleKeyPress(juce::KeyPress(code, mods, 0));
  }
  // A primary click at the component's centre, through the peer.
  static void click(juce::ComponentPeer& peer, juce::Component& target) {
    const auto pos = peer.getComponent().getLocalPoint(&target, target.getLocalBounds().getCentre().toFloat());
    const auto now = juce::Time::currentTimeMillis();
    using Type = juce::MouseInputSource::InputSourceType;
    peer.handleMouseEvent(Type::mouse, pos, juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, now);
    peer.handleMouseEvent(Type::mouse, pos, juce::ModifierKeys(), 0.0f, 0.0f, now + 1);
    pump(30);
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-stereo");  // stereo input: the Input Mode menu button shows
    if (scenario == nullptr) {
      expect(false, "main-stereo scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("focus policy", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    showTestWindow(window);
    pump(400);
    auto* peer = host.getPeer();
    if (peer == nullptr) {
      expect(false, "no window peer");
      return;
    }
    // JUCE grants keyboard focus only once the OS has focused the window;
    // a run from a terminal or CI may not be allowed to take it.
    juce::Process::makeForegroundProcess();
    window.toFront(true);
    peer->grabFocus();
    for (int i = 0; i < 20 && !peer->isFocused(); ++i) pump(50);
    if (!peer->isFocused()) {
      logMessage("the window could not take OS focus here; focus policy not exercised");
      return;
    }
    auto& root = host.pluginRoot();

    beginTest("nothing is focused until the keyboard asks");
    expect(focused() == nullptr);

    beginTest("Tab from nothing enters the order; Escape leaves it");
    expect(key(*peer, juce::KeyPress::tabKey));
    expect(focused() != nullptr && root.isParentOf(focused()));
    auto* first = focused();
    expect(key(*peer, juce::KeyPress::tabKey));
    expect(focused() != nullptr && focused() != first);
    expect(key(*peer, juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier));
    expect(focused() == first);
    expect(key(*peer, juce::KeyPress::escapeKey));
    expect(focused() == nullptr);

    beginTest("Space with a Tab-focused button is left for the host");
    expect(key(*peer, juce::KeyPress::tabKey));
    expect(dynamic_cast<Clickable*>(focused()) != nullptr);
    expect(!key(*peer, juce::KeyPress::spaceKey));
    expect(!key(*peer, juce::KeyPress::spaceKey));  // and with nothing focused
    key(*peer, juce::KeyPress::escapeKey);

    beginTest("a click never focuses a knob (upstream); keyboard focus keeps it; mouse menus do not focus their button");
    auto* knob = dynamic_cast<Knob*>(drive::find(root, [](juce::Component& c) {
      return dynamic_cast<Knob*>(&c) != nullptr && c.isShowing() && c.isEnabled();
    }));
    auto* inputMode = drive::byHelpPrefix(root, "Input Mode:");
    expect(knob != nullptr && inputMode != nullptr);
    if (knob == nullptr || inputMode == nullptr) return;
    auto* tile = drive::find(root, [](juce::Component& c) {
      return dynamic_cast<GalleryTile*>(&c) != nullptr && c.isShowing() && c.getWantsKeyboardFocus();
    });
    expect(tile != nullptr);
    if (tile != nullptr) {
      tile->grabKeyboardFocus();
      expect(focused() == tile);
      click(*peer, *knob);
      expect(focused() == nullptr, "clicking away releases the tile's keyboard focus");
      expect(!key(*peer, juce::KeyPress::spaceKey), "Space falls through to the host instead of moving the tile");
    }
    knob->grabKeyboardFocus();  // as Tab would
    expect(focused() == knob);
    expect(key(*peer, juce::KeyPress::rightKey));
    expect(focused() == knob);
    knob->getAccessibilityHandler()->getValueInterface()->setValue(0.0);
    expect(focused() == knob, "Screen-reader value changes keep the slider focused");
    click(*peer, *inputMode);  // opens its menu from the mouse
    pump(30);
    expect(focused() != inputMode, "a click does not focus the menu button");
    key(*peer, juce::KeyPress::escapeKey);
    pump(30);
    expect(focused() != inputMode, "a mouse-opened menu does not hand focus to its button");
    if (auto* open = drive::find(root, [](juce::Component& c) {
          auto* p = dynamic_cast<Popover*>(&c);
          return p != nullptr && p->isOpen();
        }))
      dynamic_cast<Popover*>(open)->dismiss();
    pump(30);

    beginTest("a keyboard-opened menu: arrows walk the rows, Escape returns to the anchor");
    inputMode->grabKeyboardFocus();
    expect(focused() == inputMode);
    expect(key(*peer, juce::KeyPress::returnKey));  // Enter presses the button
    // The press is a posted message, and a slow paint ahead of it outlasts a fixed pump.
    for (int i = 0; i < 300 && dynamic_cast<Popover*>(focused()) == nullptr; ++i) pump(10);
    auto* menu = dynamic_cast<Popover*>(focused());
    expect(menu != nullptr);
    if (menu != nullptr) {
      expect(key(*peer, juce::KeyPress::downKey));
      expect(focused() != menu && menu->isParentOf(focused()));
      auto* row = focused();
      expect(key(*peer, juce::KeyPress::downKey));
      expect(focused() != row && menu->isParentOf(focused()));
      expect(key(*peer, juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier));
      expect(focused() == row);
      expect(key(*peer, juce::KeyPress::escapeKey));
      pump(30);
      expect(!menu->isOpen());
      expect(focused() == inputMode);
    }
    key(*peer, juce::KeyPress::escapeKey);
    expect(focused() == nullptr);

    beginTest("Escape goes back without focusing a control first");
    auto* tunerButton = drive::byHelpPrefix(root, "Tuner:");
    expect(tunerButton != nullptr);
    if (tunerButton != nullptr) {
      click(*peer, *tunerButton);
      expect(root.tunerShown());
      expect(focused() == nullptr);
      expect(key(*peer, juce::KeyPress::escapeKey));
      expect(!root.tunerShown());
      expect(focused() == nullptr);
    }
    root.openSettings();
    expect(root.settings() != nullptr);
    expect(key(*peer, juce::KeyPress::escapeKey));
    pump(50);
    expect(root.settings() == nullptr);
    expect(!key(*peer, juce::KeyPress::escapeKey), "Escape falls through on the main screen");

    beginTest("MIDI tuner toggles leave host focus alone");
    window.setWantsKeyboardFocus(true);
    window.grabKeyboardFocus();
    expect(window.hasKeyboardFocus(false));
    backend.fireTunerToggle();
    expect(root.tunerShown());
    expect(window.hasKeyboardFocus(false), "opening the tuner leaves focus with the host");
    backend.fireTunerToggle();
    expect(!root.tunerShown());
    expect(window.hasKeyboardFocus(false), "closing the tuner leaves focus with the host");
    window.setVisible(false);
  }
};

// A scenario in a real window that has OS focus, for tests that drive
// input through the peer as the OS delivers it. `ok` is false where the
// window could not take focus (a run from a terminal or CI may not be
// allowed to); the test logs that and returns.
struct LiveScenario {
  LiveScenario(juce::UnitTest& test, const juce::String& scenarioId)
      : fixtures(Fixtures::load(fixturesDir().getChildFile("scenarios.json"))), scenario(fixtures.find(scenarioId)) {
    if (scenario == nullptr) {
      test.expect(false, scenarioId + " scenario missing");
      return;
    }
    backend = std::make_unique<MockBackend>(scenario->data);
    window = std::make_unique<juce::DocumentWindow>(scenarioId, juce::Colours::black, 0);
    host = std::make_unique<ScaledHost>(*backend, *scenario, fixtures.root);
    window->setContentNonOwned(host.get(), true);
    showTestWindow(*window);
    pump(400);
    peer = host->getPeer();
    if (peer == nullptr) {
      test.expect(false, "no window peer");
      return;
    }
    // JUCE grants keyboard focus only once the OS has focused the window.
    juce::Process::makeForegroundProcess();
    window->toFront(true);
    peer->grabFocus();
    for (int i = 0; i < 20 && !peer->isFocused(); ++i) pump(50);
    ok = peer->isFocused();
    if (!ok) test.logMessage("the window could not take OS focus here; " + scenarioId + " not exercised");
  }
  ~LiveScenario() {
    if (window != nullptr) window->setVisible(false);
  }

  PluginRoot& root() { return host->pluginRoot(); }
  // The scenario's own drive (clicks that open its screen), then its settle.
  void drive() {
    if (const auto* d = driveFor(scenario->id)) (*d)(root(), *backend);
    pump(scenario->settleMs());
  }

  static void pump(int ms) { FocusPolicyTests::pump(ms); }
  // Pump until `ready` holds, up to a deadline; whether it does. For what
  // the UI does on a later message (a focus callback, a store's reply): a
  // fixed pump is too short on a loaded CI machine.
  static bool until(const std::function<bool()>& ready, int deadlineMs = 3000) {
    for (int waited = 0; !ready(); waited += 10) {
      if (waited >= deadlineMs) return false;
      pump(10);
    }
    return true;
  }
  static juce::Component* focused() { return FocusPolicyTests::focused(); }
  bool key(int code, juce::ModifierKeys mods = {}) { return FocusPolicyTests::key(*peer, code, mods); }
  // Focus a control and wait for the Desktop to tell its listeners (the
  // scrollers that follow focus). The Desktop posts that; on a CI machine a
  // paint can hold the queue far longer than a fixed pump, so wait for it.
  static void focus(juce::Component& target) {
    struct Watch : juce::FocusChangeListener {
      bool fired = false;
      void globalFocusChanged(juce::Component*) override { fired = true; }
    } watch;
    if (target.hasKeyboardFocus(false)) return;  // no change, so nothing to wait for
    juce::Desktop::getInstance().addFocusChangeListener(&watch);
    target.grabKeyboardFocus();
    for (int i = 0; i < 300 && !watch.fired; ++i) pump(10);
    juce::Desktop::getInstance().removeFocusChangeListener(&watch);
  }
  // A point of `target` in the peer's space.
  juce::Point<float> at(juce::Component& target, juce::Point<float> local) {
    return peer->getComponent().getLocalPoint(&target, local);
  }
  juce::Point<float> centre(juce::Component& target) { return at(target, target.getLocalBounds().getCentre().toFloat()); }
  // A wheel turn (a trackpad gesture is a run of these) at a point.
  void wheel(juce::Point<float> pos, float deltaX, float deltaY) {
    using Type = juce::MouseInputSource::InputSourceType;
    peer->handleMouseWheel(Type::mouse, pos, juce::Time::currentTimeMillis(), {deltaX, deltaY, false, false, false});
    pump(10);
  }

  // One pointer (mouse, or finger 1 where the platform has touch sources)
  // moving through the peer.
  struct Pointer {
    LiveScenario& live;
    juce::MouseInputSource::InputSourceType type = juce::MouseInputSource::InputSourceType::mouse;
    juce::int64 time = juce::Time::currentTimeMillis();
    void at(juce::Point<float> pos, bool down) {
      const bool touch = type == juce::MouseInputSource::InputSourceType::touch;
      live.peer->handleMouseEvent(type, pos, down ? juce::ModifierKeys::leftButtonModifier : juce::ModifierKeys(), 0.0f,
                                  0.0f, ++time, {}, touch ? 1 : 0);
      pump(10);
    }
    // Press at `from`, move by `delta` in `steps`, release.
    void drag(juce::Point<float> from, juce::Point<float> delta, int steps = 8) {
      at(from, true);
      for (int i = 1; i <= steps; ++i) at(from + delta * (static_cast<float>(i) / static_cast<float>(steps)), true);
      at(from + delta, false);
    }
    void click(juce::Point<float> pos) {
      at(pos, true);
      at(pos, false);
    }
  };
  Pointer mouse() { return Pointer{*this}; }
  // A finger, or nothing where the platform has no touch input source
  // (macOS): the first touch event would add one to the desktop's list.
  std::optional<Pointer> finger() {
    Pointer p{*this, juce::MouseInputSource::InputSourceType::touch};
    p.at(centre(root()).translated(0, -1000.0f), false);  // a move well off the UI
    auto& desktop = juce::Desktop::getInstance();
    for (int i = 0; i < desktop.getNumMouseSources(); ++i)  // the source stays once a platform has made it
      if (desktop.getMouseSource(i)->getType() == juce::MouseInputSource::InputSourceType::touch) return p;
    return std::nullopt;
  }

  Fixtures fixtures;
  const Scenario* scenario = nullptr;
  std::unique_ptr<MockBackend> backend;
  std::unique_ptr<juce::DocumentWindow> window;
  std::unique_ptr<ScaledHost> host;
  juce::ComponentPeer* peer = nullptr;
  bool ok = false;
};

struct MenuTunerAccessibilityTests : juce::UnitTest {
  MenuTunerAccessibilityTests() : juce::UnitTest("Menu and tuner accessibility", "ui") {}
  void runTest() override {
    beginTest("sliders in menus navigate vertically and adjust horizontally");
    LiveScenario live(*this, "chrome-spread-on");
    expect(live.ok);
    if (!live.ok) return;
    Popover menu;
    Knob first(Knob::Options{}), second(Knob::Options{});
    menu.addAndMakeVisible(first); menu.addAndMakeVisible(second);
    first.setBounds(0, 0, 60, 60); second.setBounds(70, 0, 60, 60);
    menu.setSize(140, 80); menu.open(*live.root().getChildComponent(0), Popover::Align::left, 0);
    LiveScenario::focus(first);
    const float before = first.value();
    expect(first.keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    expect(LiveScenario::until([&] { return second.hasKeyboardFocus(false); }), "Down focuses second slider");
    expectEquals(first.value(), before);
    expect(second.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    expect(LiveScenario::until([&] { return first.hasKeyboardFocus(false); }), "Up focuses first slider");
    expect(first.keyPressed(juce::KeyPress(juce::KeyPress::rightKey)));
    expect(first.value() > before);
    menu.close();
    beginTest("tuner exposes live readings, focus and close shortcut");
    live.backend->setTuner(juce::JSON::parse("{\"frequency\":440,\"confidence\":1}"));
    auto* tunerButton = drive::byHelpPrefix(live.root(), "Tuner");
    expect(tunerButton != nullptr);
    if (tunerButton == nullptr) return;
    LiveScenario::focus(*tunerButton);
    expect(live.key(juce::KeyPress::returnKey));
    expect(LiveScenario::until([&] { return dynamic_cast<TunerView*>(LiveScenario::focused()) != nullptr; }));
    auto* tuner = dynamic_cast<TunerView*>(drive::find(live.root(), [](juce::Component& c) { return dynamic_cast<TunerView*>(&c) != nullptr; }));
    expect(tuner != nullptr);
    if (tuner == nullptr) return;
    expect(tuner->hasKeyboardFocus(false));
    auto handler = tuner->createAccessibilityHandler();
    expect(handler->getValueInterface()->isReadOnly());
    expect(tuner->accessibleReading().contains("A 4"));
    expect(tuner->accessibleReading().contains("440.0 hertz, in tune"));
    expect(tuner->keyPressed(juce::KeyPress(juce::KeyPress::returnKey)));
    expect(live.key(juce::KeyPress::escapeKey));
    expect(!live.root().tunerShown());
    expect(tunerButton->hasKeyboardFocus(false));
  }
};
MenuTunerAccessibilityTests menuTunerAccessibilityTests;

// The routing dots on the chains' gaps, the menu they open (Branch here,
// Merge here), the shared lanes, and the dots on the branch and merge points.
struct RoutingTests : juce::UnitTest {
  RoutingTests() : juce::UnitTest("Chain routing", "ui") {}

  static juce::AccessibilityHandler* handlerOf(juce::Component* c) {
    return c != nullptr ? c->getAccessibilityHandler() : nullptr;
  }
  // The shown routing dot after the tone titled `tone` in the lane of `side`.
  static Clickable* gapAfter(PluginRoot& root, ChainSide side, const juce::String& tone) {
    return dynamic_cast<Clickable*>(drive::find(root, [&](juce::Component& c) {
      auto* lane = dynamic_cast<GalleryLane*>(c.getParentComponent());
      return lane != nullptr && lane->side() == side && dynamic_cast<Clickable*>(&c) != nullptr &&
             c.getTitle() == "Routing after " + tone;
    }));
  }
  static juce::StringArray menuRows(PluginRoot& root) {
    juce::StringArray labels;
    drive::find(root, [&](juce::Component& c) {
      if (auto* row = dynamic_cast<MenuRow*>(&c); row != nullptr && row->isShowing()) labels.add(row->getButtonText());
      return false;
    });
    return labels;
  }
  // Press the dot (as a screen reader would), then the menu row.
  bool pick(PluginRoot& root, Clickable* gap, const juce::String& row) {
    auto* handler = handlerOf(gap);
    expect(handler != nullptr, "no routing dot for " + row);
    if (handler == nullptr) return false;
    LiveScenario::focus(*gap);
    handler->getActions().invoke(juce::AccessibilityActionType::press);
    juce::Button* button = nullptr;
    const bool open = LiveScenario::until([&] {
      button = drive::buttonNamed(root, row);
      return button != nullptr && button->isShowing();
    });
    expect(open, "no menu row " + row + "; rows: " + menuRows(root).joinIntoString(", "));
    if (!open) return false;
    handlerOf(button)->getActions().invoke(juce::AccessibilityActionType::press);
    return true;
  }
  static ToneTile* toneTile(PluginRoot& root, const std::string& blockId) {
    return dynamic_cast<ToneTile*>(drive::find(root, [&](juce::Component& c) {
      auto* t = dynamic_cast<ToneTile*>(&c);
      return t != nullptr && t->blockId() == blockId;
    }));
  }
  // The pan rail's MONO chip: the chains are summed at the merge.
  static bool monoChipShown(PluginRoot& root) {
    auto* chip = drive::byHelpPrefix(root, "Merged:");
    return chip != nullptr && chip->isShowing();
  }
  static GalleryLane* laneOf(PluginRoot& root, ChainSide side) {
    return dynamic_cast<GalleryLane*>(drive::find(root, [&](juce::Component& c) {
      auto* lane = dynamic_cast<GalleryLane*>(&c);
      return lane != nullptr && lane->side() == side;
    }));
  }

  static juce::StringArray kinds(const std::vector<ChainItem>& items) {
    juce::StringArray out;
    for (const auto& item : items) out.add(item.isInsert ? "+" : juce::String(item.blockId));
    return out;
  }

  void runTest() override {
    // Pin-drift fix (pre-existing, pre-Vibrato): these constants carried the
    // OLD fixture titles ("'02 Vox AC30/6 Top Boost" / "UK Greenback -
    // Marshall 1960TV 4x12 M201"); the origin-scrub commit 4d4b098d renamed
    // the main-stereo scenario's tones to the current fixture titles (verified
    // against plugin/ui/testbed/fixtures/scenarios.json: the main-stereo
    // scenario's tone titles are "'02 Chime Combo Brilliant" and
    // "UK Vintage - 4x12 M201"). The stale titles made the three
    // "Chain routing / no routing dot" checks fail -- unrelated to Vibrato.
    const juce::String amp = "'02 Chime Combo Brilliant";
    const juce::String cab = "UK Vintage - 4x12 M201";

    // The rows of the menu the dot opens, read and closed again.
    const auto offered = [this](LiveScenario& live, Clickable* gap) -> juce::String {
      expect(gap != nullptr, "no routing dot");
      if (gap == nullptr) return {};
      LiveScenario::focus(*gap);
      handlerOf(gap)->getActions().invoke(juce::AccessibilityActionType::press);
      expect(LiveScenario::until([&] { return !menuRows(live.root()).isEmpty(); }));
      const auto rows = menuRows(live.root()).joinIntoString(", ");
      expect(live.key(juce::KeyPress::escapeKey));
      expect(LiveScenario::until([&] { return menuRows(live.root()).isEmpty(); }));
      return rows;
    };

    beginTest("Branch here moves the start of that chain into the shared lane; the branch point removes it");
    {
      LiveScenario live(*this, "main-stereo");  // L: amp cab ins / R: r1 r2 ins
      expect(live.ok);
      if (!live.ok) return;
      const auto& chain = live.root().services().chain;
      auto* left = laneOf(live.root(), ChainSide::left);
      auto* right = laneOf(live.root(), ChainSide::right);
      auto* head = laneOf(live.root(), ChainSide::head);
      expect(left != nullptr && right != nullptr && head != nullptr);
      if (left == nullptr || right == nullptr || head == nullptr) return;
      expect(!head->isVisible(), "no shared lane until the chains branch");
      expectEquals(offered(live, gapAfter(live.root(), ChainSide::left, amp)), juce::String("Branch here, Merge here"));

      if (!pick(live.root(), gapAfter(live.root(), ChainSide::left, amp), "Branch here")) return;
      expect(LiveScenario::until([&] { return chain.state().branch.has_value() && head->isVisible(); }));
      expectEquals(kinds(head->items()).joinIntoString(" "), juce::String("blk-l1"));
      expect(kinds(left->items()).joinIntoString(" ").startsWith("blk-l2 +"));
      expect(head->tileFor("blk-l1") != nullptr, "the tile moved into the shared lane");
      // The shared lane sits ahead of the chains, centred between them.
      expect(head->getRight() <= left->getX());
      expectEquals(left->getX(), right->getX());
      expectEquals(head->getBounds().getCentreY(), (left->getBounds().getCentreY() + right->getBounds().getCentreY()) / 2);
      expectEquals(head->getTitle(), juce::String("Shared chain before the branch"));
      // A branch keeps both chains on their own side: no MONO chip.
      expect(!monoChipShown(live.root()));
      // The focus went with the routing, to the dot that removes it.
      expect(LiveScenario::until([&] {
        auto* dot = drive::byHelpPrefix(live.root(), "Branch Point:");
        return dot != nullptr && dot->hasKeyboardFocus(false);
      }), "focus is on Remove branch after branching from the keyboard");

      // There is one branch: the gaps offer the merge only, on both chains.
      expectEquals(offered(live, gapAfter(live.root(), ChainSide::left, cab)), juce::String("Merge here"));
      const auto r1 = chain.state().lane(ChainSide::right).front().tone.title;
      expectEquals(offered(live, gapAfter(live.root(), ChainSide::right, r1)), juce::String("Merge here"));
      // The shared lane has no routing of its own.
      expect(gapAfter(live.root(), ChainSide::head, amp) == nullptr);

      // The branch point's dot: the shared blocks go back to the front of
      // the chain the branch was made on.
      auto* junction = dynamic_cast<Clickable*>(drive::byHelpPrefix(live.root(), "Branch Point:"));
      expect(junction != nullptr && junction->isShowing());
      if (junction == nullptr) return;
      expectEquals(junction->getTitle(), juce::String("Remove branch"));
      LiveScenario::focus(*junction);
      handlerOf(junction)->getActions().invoke(juce::AccessibilityActionType::press);
      expect(LiveScenario::until([&] { return !chain.state().branch.has_value(); }));
      expect(LiveScenario::until([&] { return !head->isVisible(); }));
      expect(kinds(left->items()).joinIntoString(" ").startsWith("blk-l1 blk-l2"));
      expect(chain.state().chainHead.empty());
      // The focus stays at that gap, on its routing dot.
      expect(LiveScenario::until([&] {
        auto* gap = gapAfter(live.root(), ChainSide::left, amp);
        return gap != nullptr && gap->hasKeyboardFocus(false);
      }), "focus is on the routing dot where the branch was");
      expectEquals(offered(live, gapAfter(live.root(), ChainSide::left, amp)), juce::String("Branch here, Merge here"));
    }

    beginTest("Merge here on either chain moves the rest of that chain into the shared lane; the merge point removes it");
    {
      LiveScenario live(*this, "main-stereo");  // L: amp cab ins / R: r1 r2 ins
      expect(live.ok);
      if (!live.ok) return;
      const auto& chain = live.root().services().chain;
      auto* left = laneOf(live.root(), ChainSide::left);
      auto* right = laneOf(live.root(), ChainSide::right);
      auto* tail = laneOf(live.root(), ChainSide::tail);
      expect(left != nullptr && right != nullptr && tail != nullptr);
      if (left == nullptr || right == nullptr || tail == nullptr) return;
      expect(!tail->isVisible(), "no shared lane until the chains merge");
      const auto tailKinds = [&] { return kinds(chain.state().chainTail).joinIntoString(" "); };
      const auto monoChip = [&] { return monoChipShown(live.root()); };
      const auto removeMerge = [&] {
        auto* junction = dynamic_cast<Clickable*>(drive::byHelpPrefix(live.root(), "Merge Point:"));
        expect(junction != nullptr && junction->isShowing());
        if (junction == nullptr) return false;
        expectEquals(junction->getTitle(), juce::String("Remove merge"));
        LiveScenario::focus(*junction);
        handlerOf(junction)->getActions().invoke(juce::AccessibilityActionType::press);
        expect(LiveScenario::until([&] { return !chain.state().merge.has_value(); }));
        expect(LiveScenario::until([&] { return !tail->isVisible(); }));
        expect(chain.state().chainTail.empty());
        expect(LiveScenario::until([&] {
          auto* focused = juce::Component::getCurrentlyFocusedComponent();
          return focused != nullptr && focused->getTitle().startsWith("Routing after ");
        }), "focus is on a routing dot after the merge is removed");
        return true;
      };

      // After the cab: both chains end on their last block, and the free
      // slots are the shared lane's.
      if (!pick(live.root(), gapAfter(live.root(), ChainSide::left, cab), "Merge here")) return;
      expect(LiveScenario::until([&] { return chain.state().merge.has_value() && tail->isVisible(); }));
      expectEquals(kinds(left->items()).joinIntoString(" "), juce::String("blk-l1 blk-l2"));
      expectEquals(kinds(right->items()).joinIntoString(" "), juce::String("blk-r1 blk-r2"));
      expectEquals(tailKinds(), juce::String("+ + +"));
      // The shared lane sits after the chains, centred between them.
      expect(tail->getX() >= left->getRight());
      expectEquals(tail->getBounds().getCentreY(), (left->getBounds().getCentreY() + right->getBounds().getCentreY()) / 2);
      expectEquals(tail->getTitle(), juce::String("Shared chain after the merge"));
      expect(tail->tileFor("blk-l1") == nullptr);

      // No amp follows the merge: the chains stay on a stereo bus, so the
      // rail keeps its pans and shows no MONO chip.
      expect(!chain.state().merge->mono);
      expect(!monoChip(), "a merge with no amp after it keeps the pans");

      // There is one merge: the gaps offer the branch only, on both chains.
      const auto r1 = chain.state().lane(ChainSide::right).front().tone.title;
      expectEquals(offered(live, gapAfter(live.root(), ChainSide::left, amp)), juce::String("Branch here"));
      expectEquals(offered(live, gapAfter(live.root(), ChainSide::right, r1)), juce::String("Branch here"));

      // The merge point's dot: the shared blocks go back to the end of the
      // chain the merge was made on.
      if (!removeMerge()) return;
      expect(kinds(left->items()).joinIntoString(" ").startsWith("blk-l1 blk-l2 +"));

      // From the Right chain: its second block becomes shared, and comes
      // back to the Right chain.
      if (!pick(live.root(), gapAfter(live.root(), ChainSide::right, r1), "Merge here")) return;
      expect(LiveScenario::until([&] { return tailKinds().startsWith("blk-r2"); }));
      expectEquals(kinds(right->items()).joinIntoString(" "), juce::String("blk-r1"));
      expect(tail->tileFor("blk-r2") != nullptr, "the tile moved into the shared lane");
      if (!removeMerge()) return;
      expect(kinds(right->items()).joinIntoString(" ").startsWith("blk-r1 blk-r2"));
      expect(!monoChip());
    }

    beginTest("the routing menu's rows are pictures; their names stay for the hint bar and screen readers");
    {
      LiveScenario live(*this, "main-stereo");
      expect(live.ok);
      if (!live.ok) return;
      auto* gap = gapAfter(live.root(), ChainSide::left, amp);
      expect(gap != nullptr);
      if (gap == nullptr) return;
      LiveScenario::focus(*gap);
      handlerOf(gap)->getActions().invoke(juce::AccessibilityActionType::press);
      expect(LiveScenario::until([&] { return menuRows(live.root()).size() == 2; }));
      int rows = 0;
      drive::find(live.root(), [&](juce::Component& c) {
        if (auto* row = dynamic_cast<MenuRow*>(&c); row != nullptr && row->isShowing()) {
          ++rows;
          expect(row->getWidth() <= ContextMenu::kGlyphRowWidth, "a glyph row is as narrow as its picture");
          expect(row->getHelpText().isNotEmpty());
        }
        return false;
      });
      expectEquals(rows, 2);
      expect(live.key(juce::KeyPress::escapeKey));
    }

    beginTest("an amp after the merge sums the chains: the rail shows MONO until the merge is removed");
    {
      LiveScenario live(*this, "main-stereo-merged-amp");  // L: + / R: r1 / shared: amp cab
      expect(live.ok);
      if (!live.ok) return;
      const auto& chain = live.root().services().chain;
      const auto monoChip = [&] { return monoChipShown(live.root()); };
      expect(chain.state().merge && chain.state().merge->mono);
      expect(monoChip(), "the rail's MONO chip names the merge into an amp");

      auto* junction = dynamic_cast<Clickable*>(drive::byHelpPrefix(live.root(), "Merge Point:"));
      expect(junction != nullptr);
      if (junction == nullptr) return;
      LiveScenario::focus(*junction);
      handlerOf(junction)->getActions().invoke(juce::AccessibilityActionType::press);
      expect(LiveScenario::until([&] { return !chain.state().merge.has_value(); }));
      expect(!monoChip());
    }

    beginTest("a block is carried across the merge with the keyboard, into the shared lane and back");
    {
      LiveScenario live(*this, "main-stereo-merged");  // L: amp / R: r1 / shared: cab
      expect(live.ok);
      if (!live.ok) return;
      const auto& chain = live.root().services().chain;
      const auto locate = [&] { return toneTile(live.root(), "blk-r1"); };
      auto* tile = locate();
      expect(tile != nullptr);
      if (tile == nullptr) return;
      expect(tile->getDescription().contains("Right chain"));
      LiveScenario::focus(*tile);
      expect(live.key(juce::KeyPress::spaceKey));
      expect(live.key(juce::KeyPress::rightKey));  // off the chain's end: into the shared lane
      tile = locate();
      expect(tile != nullptr && tile->getDescription().contains("Shared chain after the merge"));
      expect(live.key(juce::KeyPress::leftKey));  // and back to the chain it came from
      tile = locate();
      expect(tile != nullptr && tile->getDescription().contains("Right chain"));
      expect(live.key(juce::KeyPress::rightKey));
      expect(live.key(juce::KeyPress::returnKey));
      expect(LiveScenario::until([&] {
        return !chain.state().chainTail.empty() && chain.state().chainTail.front().blockId == "blk-r1";
      }));
      // The chain it left is a dry path into the merge: one empty slot.
      expectEquals(kinds(chain.state().lane(ChainSide::right)).joinIntoString(" "), juce::String("+"));
      tile = locate();
      expect(tile != nullptr && tile->hasKeyboardFocus(false), "Drop retains block focus");
    }

    beginTest("branch and merge together: head, the two chains, tail, with a dot on each point");
    {
      LiveScenario live(*this, "main-stereo-branch-merge");  // head: amp / L: cab / R: r1 / tail: neve
      expect(live.ok);
      if (!live.ok) return;
      auto* head = laneOf(live.root(), ChainSide::head);
      auto* left = laneOf(live.root(), ChainSide::left);
      auto* right = laneOf(live.root(), ChainSide::right);
      auto* tail = laneOf(live.root(), ChainSide::tail);
      expect(head != nullptr && left != nullptr && right != nullptr && tail != nullptr);
      if (head == nullptr || left == nullptr || right == nullptr || tail == nullptr) return;
      // Signal order, left to right; the shared lanes on the middle line.
      expect(head->isVisible() && tail->isVisible());
      expect(head->getRight() <= left->getX());
      expectEquals(left->getX(), right->getX());
      expect(tail->getX() >= std::max(left->getRight(), right->getRight()));
      const int middle = (left->getBounds().getCentreY() + right->getBounds().getCentreY()) / 2;
      expectEquals(head->getBounds().getCentreY(), middle);
      expectEquals(tail->getBounds().getCentreY(), middle);
      // The same gap on both sides of the chains.
      expectEquals(left->getX() - head->getRight(), tail->getX() - left->getRight());

      auto* branch = dynamic_cast<Clickable*>(drive::byHelpPrefix(live.root(), "Branch Point:"));
      auto* merge = dynamic_cast<Clickable*>(drive::byHelpPrefix(live.root(), "Merge Point:"));
      expect(branch != nullptr && merge != nullptr);
      if (branch == nullptr || merge == nullptr) return;
      expect(branch->isShowing() && merge->isShowing());
      expectEquals(branch->getTitle(), juce::String("Remove branch"));
      expectEquals(merge->getTitle(), juce::String("Remove merge"));
      expect(branch->getScreenX() < left->getScreenX());
      expect(merge->getScreenX() >= left->getScreenX() + left->getWidth());
      // Both routings are set: no gap has anything to offer.
      expect(gapAfter(live.root(), ChainSide::left, cab) == nullptr);
      expect(gapAfter(live.root(), ChainSide::head, amp) == nullptr);
      expect(gapAfter(live.root(), ChainSide::tail, "AMS Neve 88R LB") == nullptr);

      // Left off the start of a chain carries a block into the shared lane
      // before the branch; Right brings it back.
      const auto locate = [&] { return toneTile(live.root(), "blk-l2"); };
      auto* tile = locate();
      expect(tile != nullptr && tile->getDescription().contains("Left chain"));
      if (tile == nullptr) return;
      LiveScenario::focus(*tile);
      expect(live.key(juce::KeyPress::spaceKey));
      expect(live.key(juce::KeyPress::leftKey));
      tile = locate();
      expect(tile != nullptr && tile->getDescription().contains("Shared chain before the branch"));
      expect(live.key(juce::KeyPress::rightKey));
      tile = locate();
      expect(tile != nullptr && tile->getDescription().contains("Left chain"));
      expect(live.key(juce::KeyPress::escapeKey));
    }

    beginTest("the mock backend refuses what native refuses and shapes the lanes as native does");
    {
      const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
      const auto* scenario = fixtures.find("main-stereo-branch-merge");  // head: l1 / L: l2 / R: r1 / tail: l3
      expect(scenario != nullptr);
      if (scenario == nullptr) return;
      MockBackend backend(scenario->data);
      const auto state = [&] { return ChainState::parse(backend.getChainState(-1)); };
      const auto lane = [&](ChainSide side) { return kinds(state().lane(side)).joinIntoString(" "); };

      // One branch and one merge; neither moves.
      expect(!backend.setChainBranch("right", "blk-r1"));
      expect(!backend.setChainMerge("left", "blk-l2"));
      expectEquals(lane(ChainSide::head), juce::String("blk-l1"));

      // Removed, the head goes back to the front of its chain; a routing is
      // made on a chain, not on a shared lane.
      expect(backend.clearChainBranch());
      expect(!state().branch && state().chainHead.empty());
      expectEquals(lane(ChainSide::left), juce::String("blk-l1 blk-l2"));
      expect(!backend.clearChainBranch());
      expect(!backend.setChainBranch("tail", "blk-l3"));
      // Branched after the chain's last block: that chain is a dry path.
      expect(backend.setChainBranch("left", "blk-l2"));
      expectEquals(lane(ChainSide::head), juce::String("blk-l1 blk-l2"));
      expectEquals(lane(ChainSide::left), juce::String("+"));

      // Blocks and empty slots cross the branch and the merge freely.
      expect(backend.moveBlockToChain("blk-l2", "tail", 0));
      expectEquals(lane(ChainSide::head), juce::String("blk-l1"));
      expect(lane(ChainSide::tail).startsWith("blk-l2 blk-l3"));
      expect(backend.moveBlockToChain("blk-l3", "right", 1));
      expectEquals(lane(ChainSide::right), juce::String("blk-r1 blk-l3"));
      const auto slot = state().chainTail.back().blockId;
      expect(backend.moveBlockToChain(slot, "right", 0));
      expectEquals(lane(ChainSide::right), juce::String("+ blk-r1 blk-l3"));
      expect(!state().chainTail.empty() && state().chainTail.back().isInsert, "the shared lane keeps a free slot");

      // Unmerged, the shared blocks return to the end of the chain the merge
      // was made on, and the tail is not a lane.
      expect(backend.clearChainMerge());
      expect(!state().merge && state().chainTail.empty());
      expect((lane(ChainSide::left) + " " + lane(ChainSide::right)).contains("blk-l2"));
      expect(!backend.moveBlockToChain("blk-l2", "tail", 0));
      expect(!backend.clearChainMerge());
      expect(state().branch.has_value(), "removing the merge leaves the branch");
    }
  }
};
RoutingTests routingTests;

struct GroupNavigationTests : juce::UnitTest {
  GroupNavigationTests() : juce::UnitTest("Group navigation", "ui") {}

  static bool press(LiveScenario& live, juce::juce_wchar c, juce::ModifierKeys mods = {}) {
    return live.peer->handleKeyPress(juce::KeyPress(c, mods, c));
  }
  static juce::String groupOfFocus(PluginRoot& root) {
    auto* group = a11y::enclosingGroup(LiveScenario::focused(), &root);
    return group != nullptr ? group->getTitle() : juce::String("(none)");
  }

  void runTest() override {
    beginTest("screen readers see controls nested in named groups");
    LiveScenario live(*this, "main-stereo");
    expect(live.ok);
    if (!live.ok) return;
    auto& root = live.root();
    auto* input = dynamic_cast<Knob*>(drive::find(root, [](juce::Component& c) {
      return dynamic_cast<Knob*>(&c) != nullptr && c.getTitle() == "Input" && c.isShowing();
    }));
    auto* output = dynamic_cast<Knob*>(drive::find(root, [](juce::Component& c) {
      return dynamic_cast<Knob*>(&c) != nullptr && c.getTitle() == "Output" && c.isShowing();
    }));
    expect(input != nullptr && output != nullptr);
    if (input == nullptr || output == nullptr) return;

    auto* handler = input->getAccessibilityHandler();
    expect(handler != nullptr);
    if (handler != nullptr) {
      auto* section = handler->getParent();
      expect(section != nullptr && section->getRole() == juce::AccessibilityRole::group);
      expect(section != nullptr && section->getTitle() == "Input");
      auto* plate = section != nullptr ? section->getParent() : nullptr;
      expect(plate != nullptr && plate->getTitle() == "Global controls");
    }

    beginTest("the faceplate's Tab order reads left to right");
    const auto order = juce::KeyboardFocusTraverser().getAllComponents(&root);
    const auto indexOf = [&](juce::Component* c) { return std::find(order.begin(), order.end(), c) - order.begin(); };
    expect(indexOf(input) < indexOf(output));
    auto* bass = drive::find(root, [](juce::Component& c) { return c.getTitle() == "Bass" && c.isShowing(); });
    expect(bass != nullptr && indexOf(input) < indexOf(bass) && indexOf(bass) < indexOf(output));

    beginTest(". and , walk the groups and wrap");
    expect(LiveScenario::focused() == nullptr);
    expect(!press(live, '.') && !press(live, ','), "with nothing focused the keys are the host's");
    expect(LiveScenario::focused() == nullptr, "and nothing takes focus");
    live.key(juce::KeyPress::tabKey);  // the keyboard user's way in
    expect(press(live, '.'));
    expectEquals(groupOfFocus(root), juce::String("Presets"));
    juce::StringArray visited{groupOfFocus(root)};
    for (int i = 0; i < 20; ++i) {
      expect(press(live, '.'));
      if (groupOfFocus(root) == "Presets") break;
      visited.add(groupOfFocus(root));
    }
    for (auto name : {"Toolbar", "Input", "Gate", "Tone stack", "Output"})
      expect(visited.contains(name), juce::String("visits ") + name + ": " + visited.joinIntoString(", "));
    expect(visited.indexOf("Toolbar") < visited.indexOf("Input"));
    expect(visited.indexOf("Input") < visited.indexOf("Output"));
    expectEquals(groupOfFocus(root), juce::String("Presets"), "wraps to the first group");
    expect(press(live, ','));
    expectEquals(groupOfFocus(root), juce::String("Output"), ", from the first group wraps to the last");
    expect(press(live, ','));
    expectEquals(groupOfFocus(root), visited[visited.size() - 2]);

    beginTest("Shift and Ctrl leave the keys to the host");
    {
      auto* at = LiveScenario::focused();
      expect(!press(live, '>', juce::ModifierKeys::shiftModifier));
      expect(!press(live, '<', juce::ModifierKeys::shiftModifier));
      expect(!press(live, '.', juce::ModifierKeys::ctrlModifier));
      expect(LiveScenario::focused() == at);
    }
    live.key(juce::KeyPress::escapeKey);
  }
};
GroupNavigationTests groupNavigationTests;

// A mouse or touch user never ends up with a focused control: whatever they
// open and close with the pointer, the next Space or Enter is still the
// host's (transport), not a plugin button's.
struct PointerLeavesFocusAloneTests : juce::UnitTest {
  PointerLeavesFocusAloneTests() : juce::UnitTest("Pointer leaves focus alone", "ui") {}
  void runTest() override {
    {
      LiveScenario live(*this, "main-stereo");
      if (!live.ok) return;
      auto& root = live.root();
      auto* knob = dynamic_cast<Knob*>(drive::find(root, [](juce::Component& c) {
        return dynamic_cast<Knob*>(&c) != nullptr && c.getTitle() == "Input" && c.isShowing();
      }));
      expect(knob != nullptr);
      if (knob == nullptr) return;

      beginTest("a knob's type-in opened with a double click leaves nothing focused when it closes");
      for (const int closeKey : {juce::KeyPress::returnKey, juce::KeyPress::escapeKey}) {
        FocusPolicyTests::click(*live.peer, *knob);
        FocusPolicyTests::click(*live.peer, *knob);
        expect(dynamic_cast<juce::TextEditor*>(LiveScenario::focused()) != nullptr, "the entry field has the keyboard");
        live.key(closeKey);
        LiveScenario::pump(50);
        expect(LiveScenario::focused() == nullptr, "nothing is focused afterwards");
        expect(!live.key(juce::KeyPress::spaceKey), "Space is the host's again");
      }

      beginTest("the same type-in opened from the keyboard hands focus back to the knob");
      LiveScenario::focus(*knob);
      live.key(juce::KeyPress::returnKey);
      expect(dynamic_cast<juce::TextEditor*>(LiveScenario::focused()) != nullptr);
      live.key(juce::KeyPress::escapeKey);
      LiveScenario::pump(50);
      expect(LiveScenario::focused() == knob);
      live.key(juce::KeyPress::escapeKey);
    }
    {
      LiveScenario live(*this, "chrome-preset-browse");
      if (!live.ok) return;
      auto& root = live.root();
      beginTest("a preset renamed with the mouse leaves nothing focused");
      drive::clickByHelp(root, "Presets:");
      drive::wait(200);
      drive::clickByHelp(root, "Rename:");
      drive::wait(100);
      expect(dynamic_cast<juce::TextEditor*>(LiveScenario::focused()) != nullptr, "the name field has the keyboard");
      live.key(juce::KeyPress::escapeKey);
      drive::wait(100);
      expect(LiveScenario::focused() == nullptr, "nothing is focused afterwards");
    }
    {
      LiveScenario live(*this, "load-update-notice");
      if (!live.ok) return;
      live.drive();
      auto* modal = dynamic_cast<UpdateNotice*>(drive::find(live.root(), [](juce::Component& c) {
        return dynamic_cast<UpdateNotice*>(&c) != nullptr && c.isShowing();
      }));
      expect(modal != nullptr);
      if (modal == nullptr) return;
      beginTest("a dialog that appears takes no button: Space and Enter stay the host's");
      expect(LiveScenario::until([&] { return modal->hasKeyboardFocus(false); }), "focus rests on the dialog itself");
      juce::Component::SafePointer<UpdateNotice> safe(modal);
      expect(!live.key(juce::KeyPress::spaceKey) && !live.key(juce::KeyPress::returnKey));
      expect(!live.key('.'), "and so are the group keys");
      LiveScenario::pump(100);
      expect(safe != nullptr && live.root().services().updates.notice().has_value(), "nothing was pressed");
    }
  }
};
PointerLeavesFocusAloneTests pointerLeavesFocusAloneTests;

// The Spread advanced panel's PRE button: the placement is chain routing, so
// a click goes to the chain store and the button follows the chain state.
struct SpreadPreButtonTests : juce::UnitTest {
  SpreadPreButtonTests() : juce::UnitTest("Spread PRE button", "ui") {}
  void runTest() override {
    beginTest("the Spread advanced panel opens with PRE off");
    LiveScenario live(*this, "chrome-spread-deck");
    expect(live.ok);
    if (!live.ok) return;
    live.drive();
    auto pre = [&] { return dynamic_cast<ChromeTextButton*>(drive::byHelpPrefix(live.root(), "PRE:")); };
    auto placedPre = [&] {
      return static_cast<bool>(live.root().services().backend.getChainState(-1)["spreadPre"]);
    };
    expect(pre() != nullptr && pre()->isShowing());
    if (pre() == nullptr) return;
    expectEquals(pre()->getHelpText(), help::text(help::Key::spreadPre));
    expect(!pre()->isArmed());
    expect(!placedPre());

    beginTest("a click places the Spread before the chain and arms the button");
    drive::clickByHelp(live.root(), "PRE:");
    expect(LiveScenario::until([&] { return pre() != nullptr && pre()->isArmed(); }));
    expect(placedPre());

    beginTest("a second click places it after the chain again");
    drive::clickByHelp(live.root(), "PRE:");
    expect(LiveScenario::until([&] { return pre() != nullptr && !pre()->isArmed(); }));
    expect(!placedPre());
  }
};
SpreadPreButtonTests spreadPreButtonTests;

struct ToggleContextAccessibilityTests : juce::UnitTest {
  ToggleContextAccessibilityTests() : juce::UnitTest("Toggle and context accessibility", "ui") {}
  void runTest() override {
    beginTest("effect controls mount in a focused editor");
    LiveScenario live(*this, "chrome-spread-on");
    expect(live.ok);
    if (!live.ok) return;
    // This fixture needs no drive; its effect state is already mounted.
    live.root().services().prefs.setBool(UiPrefs::kShowPitchControl, true);
    LiveScenario::pump(100);
    beginTest("effect power toggles retain focus and expose state changes");
    for (const auto* prefix : {"Gate Power:", "Pitch Power:"}) {
      auto* power = dynamic_cast<Clickable*>(drive::byHelpPrefix(live.root(), prefix));
      expect(power != nullptr);
      if (power == nullptr) continue;
      auto* handler = power->getAccessibilityHandler();
      const bool before = handler->getCurrentState().isChecked();
      expect(handler->getActions().invoke(juce::AccessibilityActionType::toggle));
      expect(LiveScenario::until([&] { return handler->getCurrentState().isChecked() != before; }));
      expect(power->hasKeyboardFocus(false));
    }
    beginTest("Spread collapsing and expanding transfers focus to the matching switch");
    auto* power = dynamic_cast<Clickable*>(drive::byHelpPrefix(live.root(), "Spread Power:"));
    expect(power != nullptr && power->isShowing());
    if (power == nullptr || !power->isShowing()) return;
    expect(power->getAccessibilityHandler()->getCurrentState().isChecked());
    expect(power->getAccessibilityHandler()->getActions().invoke(juce::AccessibilityActionType::toggle));
    Clickable* advert = nullptr;
    expect(LiveScenario::until([&] {
      advert = dynamic_cast<Clickable*>(drive::buttonNamed(live.root(), "SPREAD"));
      return advert != nullptr && advert->hasKeyboardFocus(false);
    }));
    if (advert == nullptr) return;
    expect(!advert->getAccessibilityHandler()->getCurrentState().isChecked());
    expect(advert->getAccessibilityHandler()->getActions().invoke(juce::AccessibilityActionType::toggle));
    expect(LiveScenario::until([&] { return power->isShowing() && power->hasKeyboardFocus(false); }));
    expect(power->getAccessibilityHandler()->getCurrentState().isChecked());

    beginTest("Shift F10 opens advanced from each power button; Escape returns to the exact opener");
    for (const auto* prefix : {"Gate Power:", "Pitch Power:", "Spread Power:"}) {
      auto* opener = drive::byHelpPrefix(live.root(), prefix);
      expect(opener != nullptr);
      if (opener == nullptr) continue;
      LiveScenario::focus(*opener);
      expect(live.key(juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier));
      expect(dynamic_cast<Popover*>(LiveScenario::focused()) != nullptr);
      expect(live.key(juce::KeyPress::escapeKey));
      expect(opener->hasKeyboardFocus(false));
#if JUCE_WINDOWS
      expect(live.key(a11y::kApplicationsKey));
      expect(dynamic_cast<Popover*>(LiveScenario::focused()) != nullptr);
      expect(live.key(juce::KeyPress::escapeKey));
      expect(opener->hasKeyboardFocus(false));
#endif
    }
    beginTest("advanced also opens from knobs and returns focus to the same knob");
    for (const auto* prefix : {"Gate:", "Pitch Shift:", "Offset:"}) {
      auto* opener = drive::byHelpPrefix(live.root(), prefix);
      expect(opener != nullptr);
      if (opener == nullptr) continue;
      LiveScenario::focus(*opener);
      expect(live.key(juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier));
      expect(dynamic_cast<Popover*>(LiveScenario::focused()) != nullptr);
      expect(live.key(juce::KeyPress::escapeKey));
      expect(opener->hasKeyboardFocus(false));
    }
  }
};

struct BrowserAccessibilityTests : juce::UnitTest {
  BrowserAccessibilityTests() : juce::UnitTest("Browser accessibility", "ui") {}
  void runTest() override {
    beginTest("gear filters activate from screen-reader actions and retain focus");
    LiveScenario live(*this, "browser-signed-out");
    expect(live.ok);
    if (!live.ok) return;
    live.drive();
    auto* chip = dynamic_cast<FilterChip*>(drive::find(live.root(), [](juce::Component& c) {
      auto* filter = dynamic_cast<FilterChip*>(&c);
      return filter != nullptr && filter->getButtonText() == "Amp Head" && filter->isShowing();
    }));
    expect(chip != nullptr);
    if (chip == nullptr) return;
    // The hint bar shows upstream's copy; the gear's definition is the
    // chip's spoken description.
    expectEquals(chip->getHelpText(), help::text(help::Key::browserGear));
    auto* handler = chip->getAccessibilityHandler();
    expect(handler->getDescription().contains("without a speaker cabinet"));
    expect(handler->getActions().invoke(juce::AccessibilityActionType::press));
    LiveScenario::pump(100);
    expectEquals(live.root().services().browser.query.gear, juce::String("amp"));
    expect(chip->hasKeyboardFocus(false));
    expect(handler->getCurrentState().isChecked());
    expect(LiveScenario::until([&] {
      const auto& result = live.root().services().browser.result;
      return result && std::all_of(result->data.begin(), result->data.end(), [](const Tone& tone) {
        return tone.gear == "amp";
      });
    }), "Results are filtered by gear");
    expect(handler->getActions().invoke(juce::AccessibilityActionType::press));
    LiveScenario::pump(100);
    expect(live.root().services().browser.query.gear.isEmpty());
    expect(!handler->getCurrentState().isChecked());
    expect(chip->hasKeyboardFocus(false));
  }
};

// Where the tone browser opens: an add leaves it where it was, a swap
// stands it on the search the block's tone was picked from, or on the
// block's gear type when nothing was recorded for it.
struct SwapBrowserViewTests : juce::UnitTest {
  SwapBrowserViewTests() : juce::UnitTest("Swap browser view", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-mono");  // blk-1 pedal (104), blk-2 amp (101), ins-1
    if (scenario == nullptr) {
      expect(false, "main-mono scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    MockSession session(scenario->data, fixtures.root);
    UiClock clock;
    ChainStore chain(backend, clock);
    chain.refresh(true);
    ConnectionGate connection(session);
    Toast toast;
    ToneAudition audition(chain, session, toast);
    BrowserState browser;
    ToneLoadFlow flow(chain, connection, session, audition, browser);

    beginTest("an audition pins the Auditioning toast until it stops");
    {
      Tone tone;
      tone.id = 104;
      tone.title = "Muff";
      audition.start(tone, "ins-1");
      expectEquals(toast.message(), juce::String("Auditioning"));
      audition.stop();
      expect(toast.message().isEmpty());
      toast.pin("Listening");
      audition.start(tone, "ins-1");
      toast.pin("Listening");  // another pin replaces it mid-audition
      audition.stop();
      expectEquals(toast.message(), juce::String("Listening"), "a toast that replaced it stays");
      toast.clear();
    }

    beginTest("a failed audition says so in readable text and takes the toast down");
    {
      Tone tone;
      tone.id = 104;
      tone.title = "Muff";
      audition.start(tone, "ins-1");  // the mock backend cannot audition
      for (int waited = 0; audition.active() && waited < 3000; waited += 10) pump(10);
      expectEquals(audition.error(), juce::String::fromUTF8("Couldn\xe2\x80\x99t audition Muff. Please try again."));
      expect(toast.message().isEmpty());
    }

    BrowserView fender;
    fender.query.text = "Fender";
    fender.query.gear = "amp";
    fender.query.verified = true;
    fender.page = 3;
    const auto leaveOnFender = [&] {
      browser.show(fender);
      browser.result = TonePage{};
    };

    beginTest("an add opens the browser where it was left");
    leaveOnFender();
    flow.select(ChainSide::left, "ins-1");
    expect(browser.view() == fender);
    expect(browser.result.has_value());

    beginTest("a swap with nothing recorded opens on the block's gear alone");
    flow.select(ChainSide::left, "blk-1");
    BrowserView pedals;
    pedals.query.gear = "pedal";
    expect(browser.view() == pedals);
    expect(!browser.result.has_value(), "another view's page is not shown");

    beginTest("a pick records the view it was made from against the block");
    BrowserView muffs = pedals;
    muffs.query.text = "muff";
    muffs.page = 2;
    browser.show(muffs);
    bool landed = false;
    session.selectTone(104, [&](const juce::String&) { landed = true; });
    for (int waited = 0; !landed && waited < 3000; waited += 10) pump(10);
    expect(landed);
    const auto* origin = browser.originOf("blk-1", 104);
    expect(origin != nullptr && *origin == muffs);
    expect(browser.originOf("blk-1", 101) == nullptr, "only while the block carries that tone");

    beginTest("a swap of that block reopens on the recorded view");
    leaveOnFender();
    flow.select(ChainSide::left, "blk-1");
    expect(browser.view() == muffs);
    expect(!browser.result.has_value());

    beginTest("swapping it again straight away keeps the page already shown");
    browser.result = TonePage{};
    flow.select(ChainSide::left, "blk-1");
    expect(browser.view() == muffs);
    expect(browser.result.has_value());

    beginTest("another block still falls back to its own gear");
    flow.select(ChainSide::left, "blk-2");
    BrowserView amps;
    amps.query.gear = "amp";
    expect(browser.view() == amps);
  }
};

struct ToneInfoKeyboardTests : juce::UnitTest {
  ToneInfoKeyboardTests() : juce::UnitTest("Tone Info keyboard", "ui") {}
  void runTest() override {
    beginTest("Favorites toggles with Enter and keeps focus");
    {
      LiveScenario live(*this, "main-detail");
      if (live.ok) {
        auto* favorite = drive::buttonNamed(live.root(), "Bookmark");
        expect(favorite != nullptr);
        if (favorite) {
          const bool saved = favorite->getToggleState();
          LiveScenario::focus(*favorite);
          expect(live.key(juce::KeyPress::returnKey));
          expect(LiveScenario::until([&] { return favorite->getToggleState() != saved; }));
          expect(favorite->hasKeyboardFocus(false));
          expectEquals(favorite->getTitle(), juce::String(saved ? "Add to favorites" : "Remove from favorites"));
          expect(favorite->getAccessibilityHandler()->getCurrentState().isChecked() != saved);
          LiveScenario::pump(100);
          live.key(juce::KeyPress::returnKey);
          expect(LiveScenario::until([&] { return favorite->getToggleState() == saved; }));
        }
      }
    }
    beginTest("Enter opens EQ and focuses a fader that responds to arrows");
    {
      LiveScenario live(*this, "main-detail");
      if (live.ok) {
        auto* eq = drive::find(live.root(), [](juce::Component& c) {
          return dynamic_cast<juce::Button*>(&c) != nullptr && c.isShowing() && c.getHelpText().startsWith("EQ:");
        });
        expect(eq != nullptr);
        if (eq) {
          LiveScenario::focus(*eq);
          expect(live.key(juce::KeyPress::returnKey));
          expect(LiveScenario::until([] {
            auto* focused = LiveScenario::focused();
            return focused && focused->getHelpText().startsWith("EQ Power:");
          }), "Bypassed EQ focuses its power button");
          live.key(juce::KeyPress::returnKey);
          LiveScenario::pump(100);
          LiveScenario::focus(*eq);
          live.key(juce::KeyPress::returnKey); // close
          LiveScenario::pump(50);
          live.key(juce::KeyPress::returnKey); // reopen enabled EQ
          expect(LiveScenario::until([] { return dynamic_cast<juce::Slider*>(LiveScenario::focused()) != nullptr; }));
          if (auto* fader = dynamic_cast<juce::Slider*>(LiveScenario::focused())) {
            const double before = fader->getValue();
            expect(live.key(juce::KeyPress::upKey));
            expectWithinAbsoluteError(fader->getValue(), before + 0.5, 0.001);
            auto* editor = fader->findParentComponentOfClass<BlockEqView>();
            expect(editor != nullptr);
            if (editor) expectWithinAbsoluteError(editor->bands()[1].gainDb, before + 0.5, 0.001);
            expect(live.key(juce::KeyPress::downKey));
            expectWithinAbsoluteError(fader->getValue(), before, 0.001);
          }
        }
      }
    }
    for (const auto* scenario : {"main-detail", "main-detail-info-signed-out"}) {
      beginTest(juce::String("Enter opens Info and focuses its content: ") + scenario);
      LiveScenario live(*this, scenario);
      if (!live.ok) continue;
      auto* info = drive::find(live.root(), [](juce::Component& c) {
        return dynamic_cast<juce::Button*>(&c) != nullptr && c.isShowing() && c.getHelpText().startsWith("Info:");
      });
      expect(info != nullptr);
      if (!info) continue;
      LiveScenario::focus(*info);
      expect(live.key(juce::KeyPress::returnKey));
      expect(LiveScenario::until([&] {
        auto* focused = LiveScenario::focused();
        for (auto* c = focused; c != nullptr; c = c->getParentComponent())
          if (dynamic_cast<BlockInfoPanel*>(c) != nullptr) return focused->isShowing();
        return false;
      }), "Info should focus its overview or sign-in prompt after opening");
    }
  }
};
static SwapBrowserViewTests swapBrowserViewTests;
static ToneInfoKeyboardTests toneInfoKeyboardTests;

struct BrowseInfoTests : juce::UnitTest {
  BrowseInfoTests() : juce::UnitTest("Browse tone information", "ui") {}
  void runTest() override {
    beginTest("browsing results initialize and accept keyboard focus");
    LiveScenario live(*this, "browser-search");
    if (!live.ok) return;
    auto* card = dynamic_cast<ToneCard*>(drive::find(live.root(), [](juce::Component& component) {
      return dynamic_cast<ToneCard*>(&component) != nullptr && component.isShowing();
    }));
    expect(card != nullptr);
    if (!card) return;
    // The hint bar shows nothing for a card, as upstream; a screen reader
    // gets the creator's description as the card's description.
    expect(card->getHelpText().isEmpty(), "a card has no hint-bar text");
    if (card->tone().description.trim().isNotEmpty())
      expect(card->createAccessibilityHandler()->getDescription().contains(card->tone().description.trim()),
             "Results retain the original creator description");
    int picks = 0;
    juce::String openedUrl;
    card->onClick = [&] { ++picks; };
    card->onOpenUrl = [&](const juce::String& url) { openedUrl = url; };
    LiveScenario::focus(*card);
    beginTest("Applications key opens Open on web without selecting a tone; no More info");
    expect(live.key(a11y::kApplicationsKey));
    auto* web = drive::buttonNamed(live.root(), "Open on web");
    expect(web != nullptr);
    expect(drive::buttonNamed(live.root(), "More info") == nullptr, "the card menu has no More info row");
    expectEquals(picks, 0);
    if (!web) return;
    beginTest("Escape closes the card menu and returns focus to the card");
    auto* menu = web->findParentComponentOfClass<Popover>();
    expect(menu != nullptr);
    if (menu) expect(menu->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    expect(LiveScenario::until([&] { return card->hasKeyboardFocus(false); }));
    expectEquals(picks, 0);
    beginTest("Shift F10 is routed through the window to the browsing card");
    expect(live.key(juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier));
    auto* keyboardMenuRow = drive::buttonNamed(live.root(), "Open on web");
    expect(keyboardMenuRow != nullptr);
    if (keyboardMenuRow) {
      keyboardMenuRow->onClick();
      expectEquals(openedUrl, card->tone().url.isNotEmpty() ? card->tone().url :
          "https://www.tone3000.com/tones/" + juce::String(card->tone().id));
      if (auto* keyboardMenu = keyboardMenuRow->findParentComponentOfClass<Popover>()) keyboardMenu->dismiss();
    }
    expect(LiveScenario::until([&] { return card->hasKeyboardFocus(false); }));
    expectEquals(picks, 0);
    beginTest("a right-click on a card opens no menu (upstream)");
    live.root().unfocusAllComponents();
    LiveScenario::pump(30);
    {
      // Through the peer, as the OS delivers it: a right press and release.
      const auto pos = live.centre(*card);
      auto t = juce::Time::currentTimeMillis();
      using Type = juce::MouseInputSource::InputSourceType;
      live.peer->handleMouseEvent(Type::mouse, pos, juce::ModifierKeys(), 0.0f, 0.0f, ++t, {}, 0);
      live.peer->handleMouseEvent(Type::mouse, pos, juce::ModifierKeys::rightButtonModifier, 0.0f, 0.0f, ++t, {}, 0);
      LiveScenario::pump(20);
      live.peer->handleMouseEvent(Type::mouse, pos, juce::ModifierKeys(), 0.0f, 0.0f, ++t, {}, 0);
      LiveScenario::pump(50);
    }
    expect(drive::buttonNamed(live.root(), "Open on web") == nullptr);
    expect(!card->hasKeyboardFocus(false), "a click does not focus the card");
    picks = 0;  // a right press clicks a JUCE button, as upstream
    beginTest("unloadable cards are disabled and say why to a screen reader");
    card->setDisabled(true);
    expect(!card->isEnabled());
    auto handler = card->createAccessibilityHandler();
    expect(handler->getDescription().startsWith("Unavailable in the plugin."));
    handler->getActions().invoke(juce::AccessibilityActionType::press);
    handler->getActions().invoke(juce::AccessibilityActionType::showMenu);
    LiveScenario::pump(30);
    expectEquals(picks, 0);
    expect(drive::buttonNamed(live.root(), "Open on web") == nullptr);
  }
};
BrowseInfoTests browseInfoTests;

struct PresetAccessibilityTests : juce::UnitTest {
  PresetAccessibilityTests() : juce::UnitTest("Preset accessibility", "ui") {}
  void runTest() override {
    LiveScenario live(*this, "chrome-preset-browse");
    if (!live.ok) return;
    auto& root = live.root();
    beginTest("search narrows named preset buttons and Enter loads the selected chain");
    drive::clickByHelp(root, "Presets:");
    auto* presetSearch = drive::inputTitled(root, "Search presets");
    expect(presetSearch != nullptr);
    if (presetSearch == nullptr) return;
    expect(!presetSearch->hasKeyboardFocus(true), "opening the browser leaves the field unfocused");
    presetSearch->setText("Church", true);
    drive::wait(400);
    auto* result = drive::buttonNamed(root, "Church Sunday");
    expect(result != nullptr);
    expect(drive::buttonNamed(root, "My Lead Tone") == nullptr);
    if (result != nullptr) {
      LiveScenario::focus(*presetSearch);  // Enter in the field loads the highlighted first match
      live.key(juce::KeyPress::returnKey);
      drive::wait(200);
      const auto& active = root.services().chain.state().preset;
      expect(active.has_value());
      if (active) expectEquals(active->name, juce::String("Church Sunday"));
      expect(drive::find(root, [](juce::Component& c) {
        auto* button = dynamic_cast<Clickable*>(&c);
        return button != nullptr && button->isShowing() && button->accessibleName() == "Presets: Church Sunday";
      }) != nullptr);
    }

    beginTest("Enter on Add Tone opens browsing instead of starting a sort");
    auto* add = dynamic_cast<AddTile*>(drive::find(root, [](juce::Component& c) {
      return dynamic_cast<AddTile*>(&c) != nullptr && c.isShowing();
    }));
    expect(add != nullptr);
    if (add != nullptr) {
      int opens = 0;
      add->onAdd = [&](const std::string&) { ++opens; };
      expect(add->keyPressed(juce::KeyPress(juce::KeyPress::returnKey)));
      expectEquals(opens, 1);
      expect(!add->travelling());
      beginTest("Shift F10 opens the local-file actions by keyboard");
      add->keyboardContextMenu();
      expect(drive::buttonNamed(root, "Load File") != nullptr);
      expect(drive::buttonNamed(root, "Load Folder") != nullptr);
    }
  }
};

struct DialogAccessibilityTests : juce::UnitTest {
  DialogAccessibilityTests() : juce::UnitTest("Dialog accessibility", "ui") {}
  void runTest() override {
    beginTest("update text, version and reminder labels are accessible; Tab stays inside; Escape closes");
    {
      LiveScenario live(*this, "load-update-notice");
      expect(live.ok);
      if (!live.ok) return;
      live.drive();
      auto* modal = dynamic_cast<UpdateNotice*>(drive::find(live.root(), [](juce::Component& c) {
        return dynamic_cast<UpdateNotice*>(&c) != nullptr && c.isShowing();
      }));
      expect(modal != nullptr);
      if (modal == nullptr) return;
      expect(modal->getTitle().contains("1.5.0"));
      expect(modal->getDescription().contains("per-block EQ"));
      expectEquals(static_cast<int>(modal->getAccessibilityHandler()->getRole()),
                   static_cast<int>(juce::AccessibilityRole::dialogWindow));
      expect(LiveScenario::until([&] { return modal->hasKeyboardFocus(true); }), "Dialog takes initial focus");
      modal->giveAwayKeyboardFocus();
      expect(LiveScenario::until([&] { return modal->hasKeyboardFocus(true); }),
             "Active host reacquires dialog focus after native activation clears it");
      live.window->grabKeyboardFocus();
      expect(LiveScenario::until([&] { return modal->hasKeyboardFocus(true); }),
             "Dialog takes focus when its parent host window holds it");
      live.window->setVisible(false);
      modal->giveAwayKeyboardFocus();
      modal->takeFocus();
      LiveScenario::pump(100);
      expect(!modal->hasKeyboardFocus(true), "Hidden editor waits for host focus");
      showTestWindow(*live.window);
      live.window->toFront(true);
      live.peer->grabFocus();
      expect(LiveScenario::until([&] { return modal->hasKeyboardFocus(true); }),
             "Existing dialog receives focus when the host activates the editor");
      auto* remind = drive::buttonNamed(*modal, "7 days");
      expect(remind != nullptr);
      if (remind) expectEquals(remind->getAccessibilityHandler()->getTitle(), juce::String("Remind me in 7 days"));
      for (int i = 0; i < 12; ++i) {
        live.key(juce::KeyPress::tabKey, i < 6 ? juce::ModifierKeys() : juce::ModifierKeys::shiftModifier);
        expect(modal->hasKeyboardFocus(true), "Tab cannot enter controls behind the dialog");
      }
      modal->giveAwayKeyboardFocus(); // models entering the editor with no JUCE control focused
      live.key(juce::KeyPress::tabKey);
      expect(modal->hasKeyboardFocus(true), "Tab from host enters the dialog");
      juce::Component::SafePointer<UpdateNotice> safe(modal);
      live.key(juce::KeyPress::escapeKey);
      expect(LiveScenario::until([&] { return safe == nullptr; }));
      expect(!live.root().services().updates.notice().has_value());
    }
    beginTest("connection dialog describes the problem and restores its opener on Escape");
    {
      LiveScenario live(*this, "load-offline-modal");
      expect(live.ok);
      if (!live.ok) return;
      auto* add = drive::find(live.root(), [](juce::Component& c) { return dynamic_cast<AddTile*>(&c) != nullptr && c.isShowing(); });
      expect(add != nullptr);
      if (!add) return;
      LiveScenario::focus(*add);
      live.key(juce::KeyPress::returnKey);
      ConnectionModal* modal = nullptr;
      expect(LiveScenario::until([&] {
        modal = dynamic_cast<ConnectionModal*>(drive::find(live.root(), [](juce::Component& c) {
          return dynamic_cast<ConnectionModal*>(&c) != nullptr && c.isShowing();
        }));
        return modal != nullptr;
      }));
      if (!modal) return;
      expect(modal->getDescription().contains("No internet connection"));
      expect(modal->hasKeyboardFocus(true));
      juce::Component::SafePointer<ConnectionModal> safe(modal);
      live.key(juce::KeyPress::escapeKey);
      expect(LiveScenario::until([&] { return safe == nullptr; }));
      expect(add->hasKeyboardFocus(false), "Returns to Add tone");
    }
    beginTest("rich dialog text is readable and links activate without a mouse");
    RichTextView text(13, 20, juce::Colours::white);
    text.setText(Html::toRichText("Read <a href='https://example.com/notes'>release notes</a>."));
    auto handler = text.createAccessibilityHandler();
    expectEquals(handler->getTitle(), juce::String("Read release notes."));
    expectEquals(static_cast<int>(handler->getRole()), static_cast<int>(juce::AccessibilityRole::staticText));
    juce::String opened;
    text.onLink = [&](const juce::String& url) { opened = url; };
    expectEquals(text.getNumChildComponents(), 1);
    if (auto* link = text.getChildComponent(0)) {
      expect(link->getWantsKeyboardFocus());
      expect(link->keyPressed(juce::KeyPress(juce::KeyPress::returnKey)));
      expectEquals(opened, juce::String("https://example.com/notes"));
    }
    beginTest("secure-connection message and dismissal are accessible");
    ConnectionModal secure({}, ConnectionGate::Problem::insecure, true);
    expect(secure.getDescription().contains("wrong date & time"));
    bool dismissed = false;
    secure.onDismiss = [&] { dismissed = true; };
    expect(secure.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    expect(dismissed);
    expect(drive::find(secure, [](juce::Component& c) {
      return dynamic_cast<juce::Button*>(&c) != nullptr && c.getName() == "Date & time settings";
    }) != nullptr);
    beginTest("Escape from preset popup text fields closes and restores the opening button");
    {
      LiveScenario live(*this, "chrome-preset-browse");
      expect(live.ok);
      if (!live.ok) return;
      for (const auto& prefix : {"Save Preset:", "Presets:"}) {
        auto* opener = drive::byHelpPrefix(live.root(), prefix);
        expect(opener != nullptr);
        if (!opener) continue;
        LiveScenario::focus(*opener);
        live.key(juce::KeyPress::returnKey);
        drive::wait(50);
        auto* panel = dynamic_cast<Popover*>(drive::find(live.root(), [](juce::Component& c) {
          auto* p = dynamic_cast<Popover*>(&c);
          return p != nullptr && p->isShowing() && p->isOpen();
        }));
        expect(panel != nullptr);
        if (!panel) continue;
        expect(dynamic_cast<juce::TextEditor*>(LiveScenario::focused()) != nullptr);
        live.key(juce::KeyPress::escapeKey);
        drive::wait(50);
        expect(!panel->isOpen());
        expect(opener->hasKeyboardFocus(false), "Popup returns to the opening button");
      }
      if (juce::SystemStats::getEnvironmentVariable("T3K_DIALOG_PREVIEW", "") == "1") {
        beginTest("opt-in previews open real dialogs and close without changing update or connection state");
        for (const auto code : {'U', 'O', 'S'}) {
          live.key(code, juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier | juce::ModifierKeys::shiftModifier);
          auto* modal = dynamic_cast<ModalLayer*>(drive::find(live.root(), [](juce::Component& c) {
            return dynamic_cast<ModalLayer*>(&c) != nullptr && c.isShowing();
          }));
          expect(modal != nullptr);
          if (!modal) continue;
          expect(modal->hasKeyboardFocus(true));
          juce::Component::SafePointer<ModalLayer> safe(modal);
          live.key(juce::KeyPress::escapeKey);
          expect(LiveScenario::until([&] { return safe == nullptr; }));
          expect(!live.root().services().connection.problem().has_value());
        }
      }
    }
  }
};

struct ChainAccessibilityTests : juce::UnitTest {
  ChainAccessibilityTests() : juce::UnitTest("Chain accessibility", "ui") {}
  void runTest() override {
    beginTest("loading transitions report completion, failure and retry without polling chatter");
    ChainState before, after;
    ChainItem item;
    item.isInsert = false;
    item.blockId = "test-model";
    item.tone.title = "Test amp";
    after.chain.push_back(item);
    expect(ChainStore::loadingFeedback(before, after).startsWith("Loading Test amp"));
    before = after;
    expect(ChainStore::loadingFeedback(before, after).isEmpty());
    after.chain[0].loaded = true;
    expect(ChainStore::loadingFeedback(before, after).startsWith("Loaded Test amp"));
    before = after;
    after.chain[0].params.enabled = false;
    expect(ChainStore::loadingFeedback(before, after).isEmpty());
    after.chain[0].modelLoading = true; // old model can still be playing
    expect(ChainStore::loadingFeedback(before, after).startsWith("Loading Test amp"));
    before = after;
    after.chain[0].modelLoading = false;
    after.chain[0].loadFailed = true;
    expect(ChainStore::loadingFeedback(before, after).startsWith("Could not load Test amp"));
    before = after;
    expect(ChainStore::loadingFeedback(before, after).isEmpty());
    after.chain[0].loadFailed = false;
    after.chain[0].modelLoading = true;
    expect(ChainStore::loadingFeedback(before, after).startsWith("Loading Test amp"));
    before = after;
    after.chain.clear();
    expect(ChainStore::loadingFeedback(before, after).isEmpty());

    beginTest("keyboard moving crosses lanes, keeps focus, commits and cancels");
    LiveScenario live(*this, "main-stereo");
    expect(live.ok);
    if (!live.ok) return;
    auto* tile = dynamic_cast<ToneTile*>(drive::find(live.root(), [](juce::Component& c) {
      auto* t = dynamic_cast<ToneTile*>(&c);
      auto* lane = c.findParentComponentOfClass<GalleryLane>();
      return t != nullptr && t->isShowing() && lane != nullptr && lane->side() == ChainSide::left;
    }));
    expect(tile != nullptr);
    if (tile == nullptr) return;
    const auto id = tile->blockId();
    const auto locate = [&]() {
      return dynamic_cast<ToneTile*>(drive::find(live.root(), [&](juce::Component& c) {
        auto* t = dynamic_cast<ToneTile*>(&c);
        return t != nullptr && t->blockId() == id;
      }));
    };
    expect(tile->getDescription().contains("Left chain"));
    LiveScenario::focus(*tile);
    expect(live.key(juce::KeyPress::spaceKey));
    expect(tile->travelling());
    const auto startDescription = tile->getDescription();
    expect(live.key(juce::KeyPress::rightKey));
    expect(tile->getDescription() != startDescription, "Right arrow changes the position");
    expect(live.key(juce::KeyPress::leftKey));
    expectEquals(tile->getDescription(), startDescription);
    expect(live.key(juce::KeyPress::downKey));
    tile = locate();
    expect(tile != nullptr && tile->hasKeyboardFocus(false));
    if (tile == nullptr) return;
    expect(tile->getDescription().contains("Right chain"));
    expect(live.key(juce::KeyPress::returnKey));
    tile = locate();
    expect(tile != nullptr && !tile->travelling() && tile->hasKeyboardFocus(false), "Drop retains block focus");
    if (tile == nullptr) return;
    expect(tile->getDescription().contains("Right chain"));
    const auto committed = tile->getDescription();
    expect(live.key(juce::KeyPress::spaceKey));
    expect(live.key(juce::KeyPress::upKey));
    expect(live.key(juce::KeyPress::escapeKey));
    tile = locate();
    expect(tile != nullptr && !tile->travelling() && tile->hasKeyboardFocus(false), "Cancel retains block focus");
    if (tile != nullptr) expectEquals(tile->getDescription(), committed);
  }
};

struct AudioSettingsAccessibilityTests : juce::UnitTest {
  AudioSettingsAccessibilityTests() : juce::UnitTest("Audio settings accessibility", "ui") {}
  void runTest() override {
    using KP = juce::KeyPress;
    beginTest("selectors expose a combo box, its label and read-back value");
    SelectField device("Audio device");
    device.setOptions({{"audient", "Audient USB Audio ASIO Driver", {}}, {"other", "Other interface", {}}});
    device.setValue("audient");
    auto handler = device.createAccessibilityHandler();
    expect(handler->getRole() == juce::AccessibilityRole::comboBox);
    expectEquals(handler->getTitle(), juce::String("Audio device"));
    expectEquals(handler->getValueInterface()->getCurrentValueAsString(), juce::String("Audient USB Audio ASIO Driver"));
    expect(handler->getActions().contains(juce::AccessibilityActionType::showMenu));
    expect(device.getWantsKeyboardFocus());
    device.setDisabled(true);
    // Dimmed and inert, as upstream (the component stays enabled so the
    // mouse behaves as before); it leaves the Tab order.
    expect(!device.getWantsKeyboardFocus());
    expect(!device.keyPressed(KP(KP::returnKey)));
    handler->getActions().invoke(juce::AccessibilityActionType::showMenu);
    expect(!device.isOpen());

    LiveScenario live(*this, "settings-system");
    expect(live.ok, "a real window is required for the audio-settings keyboard test");
    if (!live.ok) return;
    auto& root = live.root();
    root.openSettings(SettingsScreen::Tab::system);
    live.pump(100);
    auto* rate = dynamic_cast<SelectField*>(drive::find(root, [](juce::Component& c) {
      return dynamic_cast<SelectField*>(&c) != nullptr && c.getName() == "Sample rate";
    }));
    expect(rate != nullptr);
    if (rate == nullptr) return;
    expect(rate->options().size() > 1);
    if (rate->options().size() < 2) return;
    // Isolate the UI interaction from real hardware and emulate the owner's
    // read-back, as the live AudioDeviceStore does after an accepted change.
    juce::String picked;
    rate->onChange = [&](const juce::String& value) { picked = value; rate->setValue(value); };
    beginTest("Enter opens the current option; polling preserves keyboard focus");
    LiveScenario::focus(*rate);
    expect(live.key(KP::returnKey));
    live.pump(30);
    expect(rate->isOpen());
    auto* focused = live.focused();
    expect(focused != nullptr && focused != rate);
    if (focused != nullptr) expectEquals(focused->getName(), rate->selectedLabel());
    const auto options = rate->options();
    rate->setOptions(options);
    rate->setValue(rate->value());
    expect(live.focused() == focused, "unchanged device read-back must not destroy the focused row");

    beginTest("arrows and Enter select an option and return to the named combo box");
    expect(live.key(KP::downKey));
    live.pump(20);
    const auto* next = live.focused();
    const auto expectedLabel = next != nullptr ? next->getName() : juce::String();
    expect(live.key(KP::returnKey));
    live.pump(30);
    expect(picked.isNotEmpty());
    expect(!rate->isOpen());
    expect(live.focused() == rate);
    expectEquals(rate->getAccessibilityHandler()->getValueInterface()->getCurrentValueAsString(), expectedLabel);

    beginTest("screen-reader expand opens options; Escape cancels without changing the value");
    const auto prior = rate->value();
    expect(rate->getAccessibilityHandler()->getActions().invoke(juce::AccessibilityActionType::showMenu));
    expect(rate->isOpen());
    expect(live.key(KP::escapeKey));
    live.pump(20);
    expect(!rate->isOpen());
    expect(live.focused() == rate);
    expect(rate->value() == prior);
    rate->onChange = nullptr;
  }
};

// The Settings page from the keyboard, in a real window. Issue #203: a
// pointer with no wheel (a wheel-less mouse; a touchscreen the OS presents
// as a mouse) has no other way to reach the device picker below the fold. With
// nothing focused the scroll keys move the page and Space / Enter still go
// to the host; the Tab walk stays on the page and lands every control in
// view; a focused control passes the keys it does not take on to the page.
struct SettingsKeyboardTests : juce::UnitTest {
  SettingsKeyboardTests() : juce::UnitTest("Settings keyboard", "ui") {}

  void runTest() override {
    using KP = juce::KeyPress;
    LiveScenario live(*this, "settings-system");  // standalone: the long System page
    if (!live.ok) return;
    auto& root = live.root();
    root.openSettings(SettingsScreen::Tab::system);
    live.pump(500);
    auto* settings = root.settings();
    expect(settings != nullptr);
    if (settings == nullptr) return;
    auto& view = settings->scroller();
    auto* page = view.getViewedComponent();
    const int maxY = page->getHeight() - view.getMaximumVisibleHeight();
    expect(maxY > DragScroller::kKeyLineStep * 4, "the System page overflows the window");
    const auto inView = [&](const juce::Component& c) {
      const auto box = page->getLocalArea(&c, c.getLocalBounds());
      const juce::Rectangle<int> visible(0, view.getViewPositionY(), page->getWidth(), view.getMaximumVisibleHeight());
      return visible.contains(box) || box.getHeight() > visible.getHeight();
    };

    beginTest("with nothing focused, arrows, Page and Home / End scroll the page");
    expect(live.focused() == nullptr);
    expect(live.key(KP::downKey));
    expectEquals(view.getViewPositionY(), DragScroller::kKeyLineStep);
    expect(live.key(KP::pageDownKey));
    expect(view.getViewPositionY() > DragScroller::kKeyLineStep);
    expect(live.key(KP::endKey));
    expectEquals(view.getViewPositionY(), maxY);
    expect(live.key(KP::pageUpKey));
    expect(view.getViewPositionY() < maxY);
    expect(live.key(KP::homeKey));
    expectEquals(view.getViewPositionY(), 0);

    beginTest("Space and Enter are still the host's; a modified arrow is not the page's");
    expect(!live.key(KP::spaceKey));
    expect(!live.key(KP::returnKey));
    expect(!live.key(KP::downKey, juce::ModifierKeys::shiftModifier));
    expectEquals(view.getViewPositionY(), 0);

    beginTest("a Tab walk stays on the page and wraps; the page follows it below the fold");
    bool followed = false, wrapped = false;
    int stops = 0;
    juce::Component* first = nullptr;
    for (int i = 0; i < 200; ++i) {
      expect(live.key(KP::tabKey));
      live.pump(30);  // the focus callback that reveals is posted
      auto* f = live.focused();
      if (f == nullptr || !page->isParentOf(f)) break;  // walked off the page: the chrome underneath
      if (first == nullptr) first = f;
      else if (f == first) {
        wrapped = true;
        break;
      }
      ++stops;
      expect(inView(*f), "Tab stop " + juce::String(stops) + " (" + f->getName() + ") is out of view");
      if (view.getViewPositionY() > 0) followed = true;
    }
    expect(wrapped, "the cycle came back to its first stop without leaving the page");
    expect(stops > 3 && followed, "the walk reached controls below the fold and the page followed");
    // Clear focus without Escape (Escape closes Settings).
    juce::Component::unfocusAllComponents();
    live.pump(30);
    expect(live.focused() == nullptr);

    beginTest("a focused control passes the page's keys up to the page");
    view.setViewPosition(0, 0);
    expect(live.key(KP::tabKey));  // the first stop: the Close button
    live.pump(30);
    expect(dynamic_cast<Clickable*>(live.focused()) != nullptr);
    expect(live.key(KP::downKey));
    expectEquals(view.getViewPositionY(), DragScroller::kKeyLineStep);
    expect(!live.key(KP::spaceKey));  // and Space still falls through to the host
    juce::Component::unfocusAllComponents();
    live.pump(30);
    expect(live.focused() == nullptr);
  }
};

// Every scroll surface in the UI, in a real window, moved every way a
// device can move it: a wheel turn (a trackpad gesture is a run of them;
// a plain wheel pans a sideways lane too), a mouse drag, a finger where the
// platform has touch sources, the keys with nothing focused (the screen's
// main scroller only), the keys bubbling up from a focused control inside
// (a menu's list leaves them to the menu, which walks its rows instead),
// and keyboard focus landing on a control out of view, which the surface
// scrolls to. One table, so a surface added later gets the whole matrix.
struct ScrollSurfacesTests : juce::UnitTest {
  ScrollSurfacesTests() : juce::UnitTest("Scroll surfaces", "ui") {}

  struct Surface {
    const char* name;
    const char* scenario;
    // Before the scenario's own drive: lengthen the data so the surface
    // overflows. After it: open a panel the scenario does not.
    std::function<void(LiveScenario&)> before, after;
    std::function<DragScroller*(PluginRoot&)> scroller;
    bool mainScroller;  // the root's scroll keys with nothing focused go here
    bool ownKeys;       // Keys::scroll; else a menu's list (its owner walks the rows)
    // Where a drag starts, in the scroller's space; default its centre. The
    // chain lane's centre is a tile, which sorts on a drag: the gap pans.
    std::function<juce::Point<float>(DragScroller&)> grab;
  };

  static DragScroller* scrollerWhere(juce::Component& root, const std::function<bool(DragScroller&)>& pred) {
    return dynamic_cast<DragScroller*>(drive::find(root, [&](juce::Component& c) {
      auto* s = dynamic_cast<DragScroller*>(&c);
      return s != nullptr && s->isShowing() && pred(*s);
    }));
  }
  static bool overflows(const DragScroller& s) {
    const auto* content = s.getViewedComponent();
    if (content == nullptr) return false;
    return s.axis() == DragScroller::Axis::vertical ? content->getHeight() > s.getMaximumVisibleHeight()
                                                     : content->getWidth() > s.getMaximumVisibleWidth();
  }
  static bool inPopover(const juce::Component& c) { return c.findParentComponentOfClass<Popover>() != nullptr; }
  // The screen's own scroller along `axis`: showing, overflowing, not a panel's.
  static std::function<DragScroller*(PluginRoot&)> screenScroller(DragScroller::Axis axis) {
    return [axis](PluginRoot& root) {
      return scrollerWhere(root, [&](DragScroller& s) { return s.axis() == axis && overflows(s) && !inPopover(s); });
    };
  }
  // The list inside the open panel.
  static DragScroller* panelScroller(PluginRoot& root) {
    return scrollerWhere(root, [](DragScroller& s) { return inPopover(s); });
  }

  // Eight blocks: the lane overflows the window with room to pan.
  static void lengthenChain(LiveScenario& live) {
    auto chain = live.scenario->data["chain"].clone();
    auto* blocks = chain["chain"].getArray();
    const auto seed = *blocks;
    for (int i = 0; blocks->size() < 8; ++i) {
      auto block = seed[i % seed.size()].clone();
      block.getDynamicObject()->setProperty("blockId", "blk-long-" + juce::String(i));
      blocks->add(block);
    }
    live.backend->setChain(chain);
    live.pump(600);  // the store polls the revision
  }
  // A dozen more presets: the browser's list overflows its cap.
  static void lengthenPresets(LiveScenario& live) {
    for (int i = 0; i < 12; ++i) live.root().services().presets.save("Long list " + juce::String(i + 1));
    live.pump(100);
  }
  // A dozen input devices: the Input device select's list overflows its cap.
  static void lengthenDevices(LiveScenario& live) {
    auto device = live.scenario->data["device"].clone();
    auto* inputs = device["inputDevices"].getArray();
    for (int i = 0; inputs->size() < 12; ++i) inputs->add("Interface " + juce::String(i + 1));
    live.backend->setDevice(device);
    live.pump(200);
  }
  static void openInputDeviceSelect(LiveScenario& live) {
    if (auto* select = drive::find(live.root(), [](juce::Component& c) { return c.getName() == "Input device"; }))
      drive::click(live.root(), *select);
    live.pump(300);
  }
  // The gap after the first tile.
  static juce::Point<float> laneGap(DragScroller& lane) {
    auto* tile = drive::find(lane, [](juce::Component& c) { return dynamic_cast<GalleryTile*>(&c) != nullptr; });
    if (tile == nullptr) return lane.getLocalBounds().getCentre().toFloat();
    const auto box = lane.getLocalArea(tile, tile->getLocalBounds()).toFloat();
    return {box.getRight() + gallery::kTileGap / 2.0f, box.getCentreY()};
  }

  void runTest() override {
    const auto settingsPage = [](PluginRoot& root) {
      return root.settings() != nullptr ? &root.settings()->scroller() : nullptr;
    };
    const Surface surfaces[] = {
        // main-meters-hot (not main-mono): the same chain in the GALLERY view.
        // Since e24236b main-mono's fixture carries t3k.nodeView=true and starts
        // in the node view, where the lane's scroller (a gallery child) is
        // isShowing()==false and screenScroller() finds nothing.
        {"the chain lane", "main-meters-hot", lengthenChain, nullptr,
         screenScroller(DragScroller::Axis::horizontal), true,
         true, laneGap},
        {"a block's detail column with its info open", "main-detail-info", nullptr, nullptr,
         screenScroller(DragScroller::Axis::vertical), true, true},
        {"the Settings page", "settings-system", nullptr, nullptr, settingsPage, true, true},
        {"the tone browser's results", "browser-search", nullptr, nullptr, screenScroller(DragScroller::Axis::vertical),
         true, true},
        {"the browser's filter chips", "browser-filters-expanded", nullptr, nullptr,
         screenScroller(DragScroller::Axis::horizontal), false, true},
        {"the preset browser's list (a panel's rows)", "chrome-preset-browse", lengthenPresets, nullptr, panelScroller,
         false, false},
        {"a select field's options (a panel's rows)", "settings-system", lengthenDevices, openInputDeviceSelect,
         panelScroller, false, false},
    };
    for (const auto& surface : surfaces) run(surface);

    beginTest("a mouse drag on a tile sorts it; the lane around it stays put");
    {
      // Gallery view (main-meters-hot) — see the chain-lane entry above.
      LiveScenario live(*this, "main-meters-hot");
      if (!live.ok) return;
      live.drive();
      lengthenChain(live);
      auto* lane = screenScroller(DragScroller::Axis::horizontal)(live.root());
      auto* tile = dynamic_cast<GalleryTile*>(drive::find(live.root(), [](juce::Component& c) {
        return dynamic_cast<GalleryTile*>(&c) != nullptr && c.isShowing();
      }));
      expect(lane != nullptr && tile != nullptr);
      if (lane == nullptr || tile == nullptr) return;
      auto mouse = live.mouse();
      const auto from = live.centre(*tile);
      mouse.at(from, true);
      for (int i = 1; i <= 6; ++i) mouse.at(from.translated(-20.0f * i, 0), true);
      expectEquals(lane->getViewPositionX(), 0);
      mouse.at(from.translated(-120.0f, 0), false);
      live.pump(300);
      expectEquals(lane->getViewPositionX(), 0);
    }

    beginTest("a mouse drag across a text field selects its text; the page around it stays put");
    {
      LiveScenario live(*this, "settings-advanced");
      if (!live.ok) return;
      live.drive();
      auto* settings = live.root().settings();
      auto* editor = settings != nullptr ? dynamic_cast<juce::TextEditor*>(drive::find(*settings, [](juce::Component& c) {
        return dynamic_cast<juce::TextEditor*>(&c) != nullptr && c.isShowing();
      })) : nullptr;
      expect(editor != nullptr, "a text field on the page");
      if (editor == nullptr) return;
      auto& page = settings->scroller();
      page.reveal(*editor, 0);
      live.pump(50);
      const int before = page.getViewPositionY();
      auto mouse = live.mouse();
      mouse.drag(live.at(*editor, {2.0f, editor->getHeight() / 2.0f}), {static_cast<float>(editor->getWidth()), 0.0f});
      live.pump(100);
      expect(!editor->getHighlightedRegion().isEmpty(), "the drag selected text");
      expectEquals(page.getViewPositionY(), before);
    }
  }

  void run(const Surface& surface) {
    using KP = juce::KeyPress;
    beginTest(surface.name);
    LiveScenario live(*this, surface.scenario);
    if (!live.ok) return;
    if (surface.before) surface.before(live);
    live.drive();
    if (surface.after) surface.after(live);
    auto* scroller = surface.scroller(live.root());
    expect(scroller != nullptr, "the scroller is showing");
    if (scroller == nullptr) return;
    const bool vertical = scroller->axis() == DragScroller::Axis::vertical;
    auto* content = scroller->getViewedComponent();
    const auto range = [&] {
      return vertical ? content->getHeight() - scroller->getMaximumVisibleHeight()
                      : content->getWidth() - scroller->getMaximumVisibleWidth();
    };
    // The content has settled (a store's reply, images, a relayout) when
    // its size has held for a while.
    for (int held = 0, last = range(); held < 300; held += 10) {
      live.pump(10);
      if (range() != last) held = 0, last = range();
    }
    expect(range() > DragScroller::kKeyLineStep, "the content overflows the view");
    if (range() <= DragScroller::kKeyLineStep) return;
    const auto pos = [&] { return vertical ? scroller->getViewPositionY() : scroller->getViewPositionX(); };
    const auto rewind = [&] {
      for (int still = 0; still < 500; still += 10) {  // a drag's momentum outlasts any fixed wait on a slow machine
        live.pump(10);
        if (pos() != 0) scroller->setViewPosition(0, 0), still = 0;
      }
    };
    const auto along = [&](float d) { return vertical ? juce::Point<float>(0.0f, d) : juce::Point<float>(d, 0.0f); };
    const auto inView = [&](const juce::Component& c) {
      const auto box = content->getLocalArea(&c, c.getLocalBounds());
      const int start = vertical ? box.getY() : box.getX(), end = vertical ? box.getBottom() : box.getRight();
      const int visible = vertical ? scroller->getMaximumVisibleHeight() : scroller->getMaximumVisibleWidth();
      return (start >= pos() && end <= pos() + visible) || end - start > visible;
    };
    const int forward = vertical ? KP::downKey : KP::rightKey;
    // Recompute after rewind: scrolling moves the tile that defines a lane gap.
    const auto middle = [&] { return surface.grab ? live.at(*scroller, surface.grab(*scroller)) : live.centre(*scroller); };

    // A plain wheel turn pans it, whichever way it runs.
    rewind();
    live.wheel(middle(), 0.0f, -0.5f);
    expect(pos() > 0, "the wheel pans");

    // A mouse drag pans it.
    rewind();
    live.mouse().drag(middle(), along(-150.0f));
    expect(pos() > 0, "a mouse drag pans");

    // A finger pans it, where the platform has touch sources.
    rewind();
    if (auto finger = live.finger()) {
      finger->drag(middle(), along(-150.0f));
      expect(pos() > 0, "a touch drag pans");
    } else {
      logMessage("no touch input source on this platform; the touch pan is not exercised");
    }

    // The keys with nothing focused: the screen's main scroller's. (A
    // panel holds the focus while it is open, so there is no such state.)
    rewind();
    if (live.focused() == nullptr) {
      const bool took = live.key(forward);
      if (surface.mainScroller) {
        expect(took, "the root sends the key here");
        expectEquals(pos(), DragScroller::kKeyLineStep);
      } else {
        expectEquals(pos(), 0, "not the screen's main scroller: the root's keys go elsewhere");
      }
    }

    // The keys from a focused control inside.
    rewind();
    const auto stops = juce::KeyboardFocusTraverser().getAllComponents(content);
    expect(stops.size() >= 2, "controls inside to focus");
    if (stops.size() < 2) return;
    live.focus(*stops.front());
    live.until([&] { return inView(*stops.front()); });  // the view has followed the focus, if it had to
    const int before = pos();
    expect(live.key(forward), "the key is taken");
    // The key's work is synchronous: read it before anything else moves the view.
    if (surface.ownKeys) {
      expectEquals(pos(), juce::jmin(before + DragScroller::kKeyLineStep, range()), "the scroller took the key");
      expect(live.focused() == stops.front(), "and the focus stayed");
    } else {
      expect(live.focused() == stops[1], "the menu walked to the next row");
    }

    // Focus landing out of view scrolls into it, both ways. (The focus must
    // move for the view to follow: start it at the front.)
    live.focus(*stops.front());
    rewind();
    live.focus(*stops.back());
    expect(live.until([&] { return inView(*stops.back()); }), "the last control is in view once focused");
    expect(pos() > 0, "the view moved to it");
    live.focus(*stops.front());
    expect(live.until([&] { return inView(*stops.front()); }), "and back to the first");
    live.key(KP::escapeKey);
  }
};

// A press on the tone browser's results that pans the list, through the
// peer and JUCE's own drag-to-scroll: a tap picks, a scroll gesture pans and
// does not pick the card it started on. Any pointer pans (DragScroller), so
// the mouse source stands in for a finger here; the Button state under
// test is the same either way (the card stays under the pointer while
// the content pans).
struct TouchScrollTests : juce::UnitTest {
  TouchScrollTests() : juce::UnitTest("Touch scroll", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  struct Pointer {
    juce::ComponentPeer& peer;
    juce::int64 time = juce::Time::currentTimeMillis();
    void at(juce::Point<float> pos, bool down) {
      peer.handleMouseEvent(juce::MouseInputSource::InputSourceType::mouse, pos,
                            down ? juce::ModifierKeys::leftButtonModifier : juce::ModifierKeys(), 0.0f, 0.0f, ++time);
      pump(10);
    }
  };

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("browser-search");
    if (scenario == nullptr) {
      expect(false, "browser-search scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("touch scroll", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    showTestWindow(window);
    pump(400);
    auto* peer = host.getPeer();
    auto* card = dynamic_cast<ToneCard*>(drive::find(host.pluginRoot(), [](juce::Component& c) {
      return dynamic_cast<ToneCard*>(&c) != nullptr && c.isShowing();
    }));
    auto* scroller = card != nullptr ? card->findParentComponentOfClass<DragScroller>() : nullptr;
    expect(peer != nullptr && card != nullptr && scroller != nullptr);
    if (peer == nullptr || card == nullptr || scroller == nullptr) return;
    int picks = 0;
    card->onClick = [&] { ++picks; };
    Pointer pointer{*peer};
    const auto centre = peer->getComponent().getLocalPoint(card, card->getLocalBounds().getCentre().toFloat());

    beginTest("a tap picks the card");
    pointer.at(centre, true);
    pointer.at(centre, false);
    expectEquals(picks, 1);
    expectEquals(scroller->getViewPositionY(), 0);

    beginTest("a scroll gesture pans the list and picks nothing");
    pointer.at(centre, true);
    for (int i = 1; i <= 6; ++i) pointer.at(centre.translated(0, -15.0f * i), true);
    expect(!card->isDown());  // let go as soon as the pan began
    pointer.at(centre.translated(0, -90.0f), false);
    expectEquals(picks, 1);
    expect(scroller->getViewPositionY() > 0);
    window.setVisible(false);
  }
};

// A popover hangs off something in a viewport (a tile in the chain lane, a
// dropdown on the settings page, a chip in the filter row): it must move
// with its anchor as the viewport scrolls, and go once the anchor has
// scrolled out of view.
struct PopoverFollowTests : juce::UnitTest {
  PopoverFollowTests() : juce::UnitTest("Popover follows its anchor", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  struct Root : juce::Component, OverlayHost {
    Root() {
      setSize(800, 600);
      overlay.setBounds(getLocalBounds());
      addAndMakeVisible(overlay);
    }
    juce::Component& overlayLayer() override { return overlay; }
    juce::Component overlay;
  };
  struct Panel : Popover {
    Panel() { setSize(100, 60); }
  };

  void runTest() override {
    Root root;
    juce::Viewport viewport;
    viewport.setBounds(100, 100, 400, 300);
    root.addAndMakeVisible(viewport);
    juce::Component content;
    content.setSize(400, 2000);
    viewport.setViewedComponent(&content, false);
    juce::Component anchor;
    anchor.setBounds(50, 200, 120, 40);
    content.addAndMakeVisible(anchor);
    root.overlay.toFront(false);

    beginTest("an anchored panel scrolls with its anchor");
    Panel panel;
    panel.open(anchor, Popover::Align::left, 4);
    expect(panel.isOpen());
    const auto before = panel.getPosition();
    expectEquals(before.y, root.overlay.getLocalPoint(&anchor, juce::Point<int>()).y + anchor.getHeight() + 4);
    viewport.setViewPosition(0, 120);
    expectEquals(panel.getX(), before.x);
    expectEquals(panel.getY(), before.y - 120);

    beginTest("a panel placed at a point (a context menu) scrolls with its context");
    Panel menu;
    menu.openAt(anchor, {10, 10});
    const auto menuBefore = menu.getPosition();
    viewport.setViewPosition(0, 150);
    expectEquals(menu.getY(), menuBefore.y - 30);
    expectEquals(panel.getY(), before.y - 150);

    beginTest("a partly visible anchor keeps its panel");
    viewport.setViewPosition(0, 220);  // the anchor's 200..240 is half under the top edge
    pump(50);
    expect(panel.isOpen() && menu.isOpen());

    beginTest("an anchor scrolled out of view dismisses");
    int dismissed = 0;
    panel.onDismiss = [&] { ++dismissed; };
    viewport.setViewPosition(0, 600);
    pump(50);
    expect(!panel.isOpen() && !menu.isOpen());
    expectEquals(dismissed, 1);

    beginTest("a hidden anchor (its subtree toggled off, not scrolled) dismisses");
    {
      // Hiding an anchor's ANCESTOR never fires the anchor's own visibility
      // watcher, so the owner must sweep the overlay layer at the toggle
      // (ChainScreen::setView does exactly this, m00157 item 7). This test
      // proves the sweep itself: a panel whose anchor's subtree is gone must
      // come down with it, and not resurrect when it comes back.
      juce::Component hiddenSubtree;
      hiddenSubtree.setBounds(20, 20, 100, 90);
      root.addAndMakeVisible(hiddenSubtree);
      juce::Component anchor2;
      anchor2.setBounds(10, 10, 80, 30);
      hiddenSubtree.addAndMakeVisible(anchor2);
      Panel p2;
      int d2 = 0;
      p2.onDismiss = [&] { ++d2; };
      p2.open(anchor2, Popover::Align::left, 4);
      expect(p2.isOpen());
      expect(anchor2.isVisible());
      hiddenSubtree.setVisible(false);
      expect(!anchor2.isShowing());  // JUCE hides the subtree (isVisible reads only its own flag)
      Popover::dismissAll(root.overlay);  // the owner's sweep at the toggle
      pump(50);
      expect(!p2.isOpen());
      expectEquals(d2, 1);
      hiddenSubtree.setVisible(true);
      expect(!p2.isOpen());  // it doesn't resurrect on re-show
    }
  }
};

// Sibling preset-bar pin helpers (the JuneChorus/BbdChorus/TapeEcho/
// BbdDelayStripShowsPresetBar wave): collect the strip's four preset-bar
// buttons and find a single TextButton by help-text prefix, walking the
// component tree (NodeStrip internals are private to NodeView.cpp -- the
// oceanReverb preset-bar pin's idiom). Help-prefix hits are help texts the
// reveal branches set verbatim, or knobDesktop("Name", ...) "Name: ..." texts.
struct PresetBarButtonSet {
  juce::TextButton* preset = nullptr;
  juce::TextButton* name = nullptr;
  juce::TextButton* save = nullptr;
  juce::TextButton* del = nullptr;
};

PresetBarButtonSet collectPresetBarButtons(juce::Component& root) {
  PresetBarButtonSet out;
  std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
    for (auto* ch : c.getChildren()) {
      if (ch == nullptr) continue;
      if (auto* tb = dynamic_cast<juce::TextButton*>(ch)) {
        const auto h = tb->getHelpText();
        if (h == "Choose a preset (built-in or user)") out.preset = tb;
        else if (h == "Rename the current user preset") out.name = tb;
        else if (h.startsWith("Save the current program")) out.save = tb;
        else if (h == "Delete the current user preset") out.del = tb;
      }
      walk(*ch);
    }
  };
  walk(root);
  return out;
}

juce::TextButton* findButtonByHelpPrefix(juce::Component& root, const char* prefix) {
  juce::TextButton* hit = nullptr;
  std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
    if (hit != nullptr) return;
    for (auto* ch : c.getChildren()) {
      if (ch == nullptr) continue;
      if (auto* tb = dynamic_cast<juce::TextButton*>(ch)) {
        if (tb->getHelpText().startsWith(prefix)) {
          hit = tb;
          return;
        }
      }
      walk(*ch);
    }
  };
  walk(root);
  return hit;
}

// m00157 item 7: the gallery view must be usable after a node-view toggle —
// no leftover mode/type menu in the overlay layer, tiles clickable, wheel
// scroll alive. These run against the real PluginRoot window (a leftover is
// invisible unless a live peer is involved).
struct GalleryViewTests : juce::UnitTest {
  GalleryViewTests() : juce::UnitTest("Gallery view after node toggle", "ui") {}

  static juce::Component* first(juce::Component& parent, const std::function<bool(juce::Component&)>& pred) {
    for (auto* c : parent.getChildren()) {
      if (c == nullptr) continue;
      if (pred(*c)) return c;
      if (auto* hit = first(*c, pred)) return hit;
    }
    return nullptr;
  }
  static bool isPopover(juce::Component& c) { return dynamic_cast<Popover*>(&c) != nullptr; }
  static nodeview::NodeView* findNode(juce::Component& root) {
    return dynamic_cast<nodeview::NodeView*>(
        first(root, [](juce::Component& c) { return dynamic_cast<nodeview::NodeView*>(&c) != nullptr; }));
  }
  static ChainView* findGallery(juce::Component& root) {
    return dynamic_cast<ChainView*>(first(root, [](juce::Component& c) { return dynamic_cast<ChainView*>(&c) != nullptr; }));
  }
  // Short-click the first non-empty node cell (the node-main chain starts in
  // node view; the cell is a direct child of the NodeView).
  static void selectFirstNode(PluginRoot& root) {
    auto* node = findNode(root);
    if (node == nullptr) return;
    for (auto* c : node->getChildren()) {
      if (c == nullptr) continue;
      const auto h = c->getHelpText();
      if (h.isNotEmpty() && !h.startsWith("Empty slot")) {
        drive::click(root, *c);
        return;
      }
    }
  }
  // Toggle to the gallery and wait for the NodeView container to disappear.
  // Pre-fix, setVisible(false) was never called on it and the visible empty
  // container ate every gallery click and wheel (m00157 item 7).
  static bool toGallery(LiveScenario& live) {
    auto* toggle = (NodeViewToggle*)first(
        live.root(), [](juce::Component& c) { return dynamic_cast<NodeViewToggle*>(&c) != nullptr; });
    jassert(toggle != nullptr && toggle->getChildComponent(0) != nullptr);
    if (toggle == nullptr || toggle->getChildComponent(0) == nullptr) return false;
    drive::click(live.root(), *toggle->getChildComponent(0));
    auto* node = findNode(live.root());
    if (node == nullptr) return false;
    return LiveScenario::until([node] { return !node->isVisible(); }, 4000);
  }

  void runTest() override {
    {
      beginTest("gallery tiles are selectable after a node-view cycle");
      // main-mono carries real tone blocks (a detail card is the point);
      // the node-view cycle around it proves the toggle both ways.
      LiveScenario live(*this, "main-mono");
      if (!live.ok) return;
      auto* chain = findGallery(live.root());
      expect(chain != nullptr);
      if (chain == nullptr) return;
      auto* toggle = (NodeViewToggle*)first(
          live.root(), [](juce::Component& c) { return dynamic_cast<NodeViewToggle*>(&c) != nullptr; });
      expect(toggle != nullptr && toggle->getChildComponent(0) != nullptr);
      if (toggle == nullptr || toggle->getChildComponent(0) == nullptr) return;
      drive::click(live.root(), *toggle->getChildComponent(0));  // into the node view
      LiveScenario::pump(300);
      expect(findNode(live.root()) != nullptr);
      expect(toGallery(live));  // and back: the toggle must work BOTH ways
      expect(chain->isVisible());
      // A tone tile (built-in EffectTiles have no detail card; the + slot
      // opens the Select flow). The pre-fix visible NodeView container ate
      // this click.
      auto* tile = (ToneTile*)first(
          *chain, [](juce::Component& c) { return dynamic_cast<ToneTile*>(&c) != nullptr; });
      expect(tile != nullptr);
      if (tile == nullptr) return;
      drive::click(live.root(), *tile);  // the pre-fix container ate this click
      const auto findDetail = [&live] { return first(live.root(), [](juce::Component& c) { return dynamic_cast<BlockDetail*>(&c) != nullptr; }); };
      LiveScenario::until([findDetail] { return findDetail() != nullptr; }, 4000);
      auto* detail = (BlockDetail*)findDetail();
      expect(detail != nullptr);
      if (detail == nullptr) return;
      auto* back = (BackLink*)first(
          *detail, [](juce::Component& c) { return dynamic_cast<BackLink*>(&c) != nullptr; });
      expect(back != nullptr);
      if (back == nullptr) return;
      drive::click(live.root(), *back);
      LiveScenario::until([detail] { return detail->getParentComponent() == nullptr; }, 4000);
      expect(first(live.root(), [](juce::Component& c) { return isPopover(c); }) == nullptr);
      expect(chain->isVisible());
    }
    {
      beginTest("an open strip mode menu does not leak over the gallery");
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      selectFirstNode(live.root());  // the mode/type buttons only show on the armed strip
      LiveScenario::pump(300);
      auto* modeB = (juce::TextButton*)first(
          live.root(), [](juce::Component& c) { return c.getHelpText().startsWith("Click to open the mode menu"); });
      expect(modeB != nullptr);
      if (modeB == nullptr) return;
      live.mouse().click(live.centre(*modeB));
      const auto findMenu = [&] { return first(live.root(), [](juce::Component& c) { return isPopover(c); }); };
      LiveScenario::until([findMenu] { return findMenu() != nullptr; }, 4000);
      auto* menu = (Popover*)findMenu();
      expect(menu != nullptr);  // the live proof the menu opened
      if (menu == nullptr) return;
      expect(toGallery(live));
      LiveScenario::pump(300);  // the dismiss posts off the watcher callback
      // Do NOT read `menu` past the toggle: dismiss() removes the popover
      // from the overlay layer AND deletes it — the pointer dangles (UAF
      // turned this expect into a flaky failure under Release optimisation).
      // The survival proof is the absence of any popover in the layer.
      int survivors = 0;
      for (auto* ch : live.root().overlayLayer().getChildren())
        if (isPopover(*ch)) ++survivors;
      expect(survivors == 0);
    }
    {
      beginTest("the conv strip shows the IR filename line (not just an invisible label)");
      // m04356: the gallery tile reads "NAME · N.N s Stereo"; the conv strip's
      // filename line above the waveform was created hidden and
      // pullConvPreview set its text but never revealed it. Inject a loaded
      // IR into the node-knob-change conv block and pin BOTH the text and
      // the visibility.
      LiveScenario live(*this, "node-knob-change");
      if (!live.ok) return;
      // getChainState caches: pass the live revision to get the FULL chain
      // (a matching revision returns {revision, unchanged} with no "chain"
      // key — setChain on that would crash bumpChain). Rebuild the inner
      // array (withConv pattern): the top-level clone is shallow, so the
      // element DynamicObjects are shared with the fixture.
      auto c = live.backend->getChainState(-1);
      juce::Array<juce::var> fresh;
      if (auto* oldArr = c["chain"].getArray()) {
        for (int i = 0; i < oldArr->size(); ++i) {
          auto el = (*oldArr)[i].clone();
          if (el["effectKind"].toString() == "convolution"
              && el.getDynamicObject() != nullptr) {
            auto* o = el.getDynamicObject();
            // ChainState reads the IR identity at the BLOCK top level but
            // convIrChannels from params — set both, creating params if the
            // fixture block carries none.
            o->setProperty("convIrName", "t3k-ir-fixture.wav");
            o->setProperty("convIrLoaded", true);
            o->setProperty("convSeconds", 1.8);
            juce::var pv = o->getProperty("params");
            if (pv.getDynamicObject() == nullptr) {
              pv = juce::var(new juce::DynamicObject());
              o->setProperty("params", pv);
            }
            pv.getDynamicObject()->setProperty("convIrChannels", 2);
          }
          fresh.add(el);
        }
      }
      c.getDynamicObject()->setProperty("chain", juce::var(fresh));
      live.backend->setChain(c);
      LiveScenario::pump(300);
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* convCell = nullptr;
      for (auto* ch : node->getChildren()) {
        if (ch != nullptr && ch->getHelpText().contains("Conv Rev")) convCell = ch;
      }
      expect(convCell != nullptr);
      if (convCell == nullptr) return;
      drive::click(live.root(), *convCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto label = node->convIrLabelForShot();
      expect(label.startsWith("visible|"), "the filename line must be VISIBLE (was hidden: " + label + ")");
      expect(label.contains("t3k-ir-fixture.wav"), "the loaded kernel's name must render: " + label);
      expect(label.contains("1.80 s"), "the engine seconds must render: " + label);
      expect(label.contains("Stereo"), "the mono/stereo type must render: " + label);
    }
    {
      beginTest("the echoBoost strip exposes the Tone/Style cycle strips (Link hidden) with gallery-identical writes");
      // The node view used to fall through to the wrong "Tone" mode-line
      // fallback and expose NONE of EchoBoost's header controls (they
      // rode the gallery FULL tile only). Pin the strip face: the mode line
      // is the live "Tone · Style" summary, the two CycleToggles carry the
      // gallery's Dark|Mid|Brt / Vint|Mod|Hifi labels, and a click on
      // each writes the SAME stored value the gallery tile writes (the tone
      // strip's UI-side Dark->stored-2 swap included). The Link toggle is
      // HIDDEN for now (spec spc-1796674140746-79150, kEchoBoostShowLink
      // false): the hidden contract is pinned here -- no Link control on the
      // strip and the parameter left at its OFF default.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string ebId = svc.chain.addEffect("echoBoost", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!ebId.empty(), "echoBoost addEffect returned no id");
      if (ebId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* ebCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Echo Boost")) ebCell = ch;
      expect(ebCell != nullptr, "no Echo Boost cell in the node grid");
      if (ebCell == nullptr) return;
      drive::click(live.root(), *ebCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      // Collect the strip's header controls (the gallery is a SIBLING of the
      // NodeView, so its tile's CycleToggles are not in this walk).
      std::vector<CycleToggle*> cycles;
      juce::TextButton* modeB = nullptr;
      juce::TextButton* linkB = nullptr;
      std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* ch : c.getChildren()) {
          if (ch == nullptr) continue;
          // Only the SELECTED kind's strips count: every kind's CycleToggles
          // ride the strip as children, hidden until refreshModeLine shows
          // the selected kind's pair (the ebTone_/ebStyle_ no-leak rule).
          if (auto* ct = dynamic_cast<CycleToggle*>(ch))
            if (ct->isVisible()) cycles.push_back(ct);
          if (auto* tb = dynamic_cast<juce::TextButton*>(ch)) {
            if (tb->getHelpText().startsWith("Click to open the mode menu")) modeB = tb;
            if (tb->getHelpText() == help::text(help::Key::echoBoostTrimLink)) linkB = tb;
          }
          walk(*ch);
        }
      };
      walk(*node);
      expect(cycles.size() == 2,
             "expected the two echoBoost CycleToggles on the strip, got " +
                 juce::String((int)cycles.size()));
      expect(modeB != nullptr, "the mode line is missing on the echoBoost strip");
      expect(linkB == nullptr,
             "the Link toggle must be HIDDEN from the echoBoost strip while kEchoBoostShowLink is false");
      if (cycles.size() != 2 || modeB == nullptr) return;
      CycleToggle* tone = nullptr;
      CycleToggle* style = nullptr;
      for (auto* ct : cycles) {
        if (ct->labels().size() == 3 && ct->labels()[0] == "Dark") tone = ct;
        if (ct->labels().size() == 3 && ct->labels()[0] == "Vint") style = ct;
      }
      expect(tone != nullptr && style != nullptr, "the Dark|Mid|Brt / Vint|Mod|Hifi strips are missing");
      if (tone == nullptr || style == nullptr) return;
      // Defaults: stored mode 2 (Dark) / load 0 (Vint) -> the line reads
      // "Dark · Vint" and each strip highlights its first cell.
      const juce::String dot = juce::String(juce::CharPointer_UTF8(" \u00b7 "));
      expect(modeB->getButtonText() == juce::String("Dark") + dot + juce::String("Vint"),
             "the mode line must be the live Tone · Style summary, got: " + modeB->getButtonText());
      expect(tone->selected() == 0 && style->selected() == 0, "the strips must start on Dark / Vint");
      // Tone click: Dark (cell 0) -> Mid (cell 1) -> stored 1 (Bright=0 /
      // Mid=1 / Dark=2, the gallery's kEchoBoostToneStored swap).
      drive::click(live.root(), *tone);
      LiveScenario::pump(300);
      const auto* blk = svc.chain.state().findBlock(ebId);
      expect(blk != nullptr && blk->echoBoostMode == 1.0,
             "the tone strip click must store Mid=1, got " +
                 (blk == nullptr ? juce::String("no block") : juce::String(blk->echoBoostMode)));
      // Style click: Vint (cell 0) -> Mod (cell 1) -> stored 1 (pure relabel).
      drive::click(live.root(), *style);
      LiveScenario::pump(300);
      const auto* blk2 = svc.chain.state().findBlock(ebId);
      expect(blk2 != nullptr && blk2->echoBoostOutputLoad == 1.0,
             "the style strip click must store Mod=1, got " +
                 (blk2 == nullptr ? juce::String("no block") : juce::String(blk2->echoBoostOutputLoad)));
      // Link hidden contract: no Link control exists on the strip, and the
      // still-registered echoBoostTrimLink parameter stays at its OFF default
      // (0.0 = unlinked trims, the pre-Link behavior).
      const auto* blk3 = svc.chain.state().findBlock(ebId);
      expect(blk3 != nullptr && blk3->echoBoostTrimLink == 0.0,
             "echoBoostTrimLink must default OFF (0.0) with the Link control hidden, got " +
                 (blk3 == nullptr ? juce::String("no block") : juce::String(blk3->echoBoostTrimLink)));
    }
    {
      beginTest("the imperator strip exposes the Clip/Supply cycle strips (identity writes) with a gallery-identical face");
      // The node view used to show only the plain mode-line summary and the
      // face knobs carried the selects. Pin the new contract: the mode line
      // is the live "Clip · Supply" summary, the two CycleToggles carry the
      // gallery's Open|Soft|Hard / 9V|12V|18V labels, and a click on each
      // writes the SAME stored value the gallery tile writes (identity:
      // cell == stored). The gallery FULL tile keeps the 4 pot knobs + the
      // two strips, resynced from the stored values, with every wired knob
      // placed (the pre-fix layout left the wired slots at the 0,0 stack).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string impId = svc.chain.addEffect("imperator", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!impId.empty(), "imperator addEffect returned no id");
      if (impId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* impCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Imperator")) impCell = ch;
      expect(impCell != nullptr, "no Imperator cell in the node grid");
      if (impCell == nullptr) return;
      drive::click(live.root(), *impCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      std::vector<CycleToggle*> cycles;
      juce::TextButton* modeB = nullptr;
      std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* ch : c.getChildren()) {
          if (ch == nullptr) continue;
          // visible-only: the other kinds' strips ride along hidden
          if (auto* ct = dynamic_cast<CycleToggle*>(ch))
            if (ct->isVisible()) cycles.push_back(ct);
          if (auto* tb = dynamic_cast<juce::TextButton*>(ch))
            if (tb->getHelpText().startsWith("Click to open the mode menu")) modeB = tb;
          walk(*ch);
        }
      };
      walk(*node);
      expect(cycles.size() == 2,
             "expected the two imperator CycleToggles on the strip, got " +
                 juce::String((int)cycles.size()));
      expect(modeB != nullptr, "the mode line is missing on the imperator strip");
      if (cycles.size() != 2 || modeB == nullptr) return;
      CycleToggle* clip = nullptr;
      CycleToggle* supply = nullptr;
      for (auto* ct : cycles) {
        if (ct->labels().size() == 3 && ct->labels()[0] == "Open") clip = ct;
        if (ct->labels().size() == 3 && ct->labels()[0] == "9V") supply = ct;
      }
      expect(clip != nullptr && supply != nullptr, "the Open|Soft|Hard / 9V|12V|18V strips are missing");
      if (clip == nullptr || supply == nullptr) return;
      const juce::String dot = juce::String(juce::CharPointer_UTF8(" \u00b7 "));
      // Defaults: clipMode 1 (Soft) / supply 0 (9V) -> the line reads
      // "Soft · 9V"; the clip strip highlights its MIDDLE cell, the supply
      // its first.
      expect(modeB->getButtonText() == juce::String("Soft") + dot + juce::String("9V"),
             "the mode line must be the live Clip · Supply summary, got: " + modeB->getButtonText());
      expect(clip->selected() == 1 && supply->selected() == 0,
             "the strips must start on Soft (stored 1) / 9V (stored 0)");
      // Clip click: Soft (cell 1) -> Hard (cell 2) -> stored 2 (identity).
      drive::click(live.root(), *clip);
      LiveScenario::pump(300);
      const auto* blk = svc.chain.state().findBlock(impId);
      expect(blk != nullptr && blk->imperatorClipMode == 2.0,
             "the clip strip click must store Hard=2, got " +
                 (blk == nullptr ? juce::String("no block") : juce::String(blk->imperatorClipMode)));
      expect(modeB->getButtonText() == juce::String("Hard") + dot + juce::String("9V"),
             "the mode line must follow the clip strip, got: " + modeB->getButtonText());
      // Wrap: Hard (cell 2) -> Open (cell 0) -> stored 0.
      drive::click(live.root(), *clip);
      LiveScenario::pump(300);
      const auto* blkWrap = svc.chain.state().findBlock(impId);
      expect(blkWrap != nullptr && blkWrap->imperatorClipMode == 0.0,
             "the clip strip must wrap to Open=0, got " +
                 (blkWrap == nullptr ? juce::String("no block") : juce::String(blkWrap->imperatorClipMode)));
      // Supply click: 9V (cell 0) -> 12V (cell 1) -> stored 1 (identity).
      drive::click(live.root(), *supply);
      LiveScenario::pump(300);
      const auto* blk2 = svc.chain.state().findBlock(impId);
      expect(blk2 != nullptr && blk2->imperatorSupply == 1.0,
             "the supply strip click must store 12V=1, got " +
                 (blk2 == nullptr ? juce::String("no block") : juce::String(blk2->imperatorSupply)));
      expect(modeB->getButtonText() == juce::String("Open") + dot + juce::String("12V"),
             "the mode line must follow both strips, got: " + modeB->getButtonText());
      // The selected cell carries the brand-yellow highlight (the widget's
      // paint law, probed on the live strip): clip cell 0 (Open) yellow,
      // cell 1 (Soft) on the bare track.
      {
        const auto yellowAt = [](CycleToggle& ct, int cell) {
          juce::Image image(juce::Image::ARGB, ct.getWidth(), ct.getHeight(), true);
          image.clear(image.getBounds(), theme::kSurface);
          juce::Graphics g(image);
          ct.paintEntireComponent(g, false);
          const auto px = image.getPixelAt(juce::roundToInt(cell * ct.cellWidth()) + 2,
                                           ct.getHeight() - 3);
          return px.getRed() > 0.95f && px.getGreen() > 0.95f && px.getBlue() < 0.05f;
        };
        expect(yellowAt(*clip, 0), "the selected clip cell must carry the brand-yellow fill");
        expect(!yellowAt(*clip, 1), "an unselected clip cell stays on the bare track");
        expect(yellowAt(*supply, 1), "the selected supply cell must carry the brand-yellow fill");
      }
      // The gallery FULL tile: the two strips ride the y=44 band resynced
      // from the stored values, and the face is the 4 pot knobs + trio --
      // every wired knob placed, no 0,0 stack.
      expect(toGallery(live));
      LiveScenario::pump(300);
      auto* tile = (EffectTile*)first(
          live.root(), [&](juce::Component& c) {
            auto* t = dynamic_cast<EffectTile*>(&c);
            return t != nullptr && t->block().blockId == impId;
          });
      expect(tile != nullptr, "imperator EffectTile not constructed in the gallery");
      if (tile == nullptr) return;
      CycleToggle* tileClip = nullptr;
      CycleToggle* tileSupply = nullptr;
      int nonZeroKnobs = 0;
      for (auto* ch : tile->getChildren()) {
        if (ch == nullptr) continue;
        if (auto* ct = dynamic_cast<CycleToggle*>(ch)) {
          if (ct->labels().size() == 3 && ct->labels()[0] == "Open") tileClip = ct;
          if (ct->labels().size() == 3 && ct->labels()[0] == "9V") tileSupply = ct;
        }
        if (auto* k = dynamic_cast<Knob*>(ch))
          if (k->getWidth() > 0 && k->getHeight() > 0) ++nonZeroKnobs;
      }
      expect(tileClip != nullptr && tileSupply != nullptr,
             "the gallery tile must carry the Clip + Supply strips");
      expect(nonZeroKnobs >= 7,
             "expected >= 7 placed knobs (mix/in/out + the 4 pot knobs), got " +
                 juce::String(nonZeroKnobs));
      if (tileClip != nullptr && tileSupply != nullptr) {
        expect(tileClip->selected() == 0 && tileSupply->selected() == 1,
               "the tile strips must resync from the stored values (Open / 12V)");
        expect(tileClip->isVisible() && tileSupply->isVisible(),
               "the tile strips ride the full tile's y=44 band");
      }
    }
    {
      beginTest("the studioCompressor strip exposes the None/Stan/HQ latency cycle (uniform cells, Stan default, identity writes)");
      // The cycle replaces the retired binary HQ tap-toggle in the same header
      // slot (the imperator Clip/Supply pattern): three options on ONE
      // CycleToggle strip with the widget's uniform-cell spacing (every cell
      // the widest label's width, so preferredWidth() == 3 * cellWidth()),
      // Stan (stored 1) highlighted by default, and a click cycles Stan -> HQ
      // -> None -> Stan writing the stored value identity (cell == stored).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string scId = svc.chain.addEffect("studioCompressor", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!scId.empty(), "studioCompressor addEffect returned no id");
      if (scId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* scCell = nullptr;
      for (auto* ch : node->getChildren())
        // the node cell's title is the SHORT "Studio Comp" (EffectTile's
        // tileTitleForKind abbreviation), not the full "Studio Compressor"
        if (ch != nullptr && ch->getHelpText().contains("Studio Comp")) scCell = ch;
      expect(scCell != nullptr, "no Studio Compressor cell in the node grid");
      if (scCell == nullptr) return;
      drive::click(live.root(), *scCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      std::vector<CycleToggle*> cycles;
      juce::TextButton* modeB = nullptr;
      std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* ch : c.getChildren()) {
          if (ch == nullptr) continue;
          // visible-only: the other kinds' strips ride along hidden
          if (auto* ct = dynamic_cast<CycleToggle*>(ch))
            if (ct->isVisible()) cycles.push_back(ct);
          if (auto* tb = dynamic_cast<juce::TextButton*>(ch))
            if (tb->getHelpText().startsWith("Click to open the mode menu")) modeB = tb;
          walk(*ch);
        }
      };
      walk(*node);
      expect(cycles.size() == 1,
             "expected the one studioCompressor latency CycleToggle on the strip, got " +
                 juce::String((int)cycles.size()));
      expect(modeB != nullptr, "the mode line is missing on the studioCompressor strip");
      if (cycles.size() != 1 || modeB == nullptr) return;
      CycleToggle* lat = nullptr;
      for (auto* ct : cycles)
        if (ct->labels().size() == 3 && ct->labels()[0] == "None") lat = ct;
      expect(lat != nullptr, "the None|Stan|HQ cycle strip is missing");
      if (lat == nullptr) return;
      expect(lat->labels()[1] == "Stan" && lat->labels()[2] == "HQ",
             "the cycle must read None | Stan | HQ");
      // Uniform spacing: the widget's convention -- one cell width for every
      // option, so the track is exactly three cells wide.
      expect(lat->cellWidth() > 0.0f &&
                 lat->preferredWidth() == 3 * juce::roundToInt(lat->cellWidth()),
             "the cycle's three options must share one uniform cell width, got " +
                 juce::String(lat->preferredWidth()) + " px over 3 cells of " +
                 juce::String(lat->cellWidth()));
      // Default = Stan: stored 1, highlighted, help + screen-reader name set.
      expect(lat->selected() == 1, "the cycle must start on Stan (the default)");
      expect(lat->getHelpText() == help::text(help::Key::studioCompressorLatencyMode),
             "the cycle must carry the latency-mode help text");
      expect(lat->getButtonText() == juce::String("Latency: Stan"),
             "the cycle's screen-reader name must read the selected option, got: " +
                 lat->getButtonText());
      // Click cycles Stan (1) -> HQ (2) -> stored 2 (identity) and persists.
      drive::click(live.root(), *lat);
      LiveScenario::pump(300);
      const auto* blk = svc.chain.state().findBlock(scId);
      expect(blk != nullptr && blk->studioCompressorLatencyMode == 2.0,
             "the cycle click must store HQ=2, got " +
                 (blk == nullptr ? juce::String("no block")
                                 : juce::String(blk->studioCompressorLatencyMode)));
      // Wrap: HQ (2) -> None (0) -> stored 0.
      drive::click(live.root(), *lat);
      LiveScenario::pump(300);
      const auto* blk2 = svc.chain.state().findBlock(scId);
      expect(blk2 != nullptr && blk2->studioCompressorLatencyMode == 0.0,
             "the cycle must wrap to None=0, got " +
                 (blk2 == nullptr ? juce::String("no block")
                                  : juce::String(blk2->studioCompressorLatencyMode)));
      // And back: None (0) -> Stan (1).
      drive::click(live.root(), *lat);
      LiveScenario::pump(300);
      const auto* blk3 = svc.chain.state().findBlock(scId);
      expect(blk3 != nullptr && blk3->studioCompressorLatencyMode == 1.0,
             "the cycle must advance back to Stan=1, got " +
                 (blk3 == nullptr ? juce::String("no block")
                                  : juce::String(blk3->studioCompressorLatencyMode)));
      // No-leak regression: selecting another kind after the compressor must
      // hide the latency cycle. It used to ride hidden (and LIVE) onto other
      // blocks' strips -- its clicks would setBlockParam on the wrong block.
      const std::string srId = svc.chain.addEffect("studioreverb", ChainSide::left, 3);
      LiveScenario::pump(300);
      expect(!srId.empty(), "studioreverb addEffect returned no id");
      if (srId.empty()) return;
      juce::Component* srCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Studio Reverb")) srCell = ch;
      expect(srCell != nullptr, "no Studio Reverb cell in the node grid");
      if (srCell == nullptr) return;
      drive::click(live.root(), *srCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      int visibleCycles = 0;
      std::function<void(juce::Component&)> walkAll = [&](juce::Component& c) {
        for (auto* ch : c.getChildren()) {
          if (ch == nullptr) continue;
          if (dynamic_cast<CycleToggle*>(ch) != nullptr && ch->isVisible()) ++visibleCycles;
          walkAll(*ch);
        }
      };
      walkAll(*node);
      expect(visibleCycles == 0,
             "the compressor latency cycle leaked onto the Studio Reverb strip (" +
                 juce::String(visibleCycles) + " visible cycle strips)");
    }
    {
      beginTest("the NAM Amp Fitted/Static voicing toggle hides on other kinds' strips (FittedStaticToggleHiddenOnNonNamBlocks)");
      // User screenshot: switching NAM Amp -> Spring Reverb left the Fitted/
      // Static CycleToggle riding on the reverb's strip with stale NAM bounds
      // (rendered between Presets and Save), and its onCycle would write
      // ampToneStackStatic on the WRONG block (the startsWith("amp") gate
      // passes on any block). Pin the no-leak rule: the toggle shows ONLY on
      // the NAM Amp strip (style > 0) and refreshModeLine's default hide
      // covers it like every other kind-specific header control.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      // The NAM Amp is a tone-kind block flagged by params.namAmp (the real
      // backend serializes it that way; MockBackend::addEffectBlock has no
      // NAM path), so inject it into the chain the way lengthenChain does.
      // ampToneStackStyle 5 (a circuit, not Generic) so the toggle's show
      // branch is live.
      auto chain = live.scenario->data["chain"].clone();
      auto* blocks = chain["chain"].getArray();
      expect(blocks != nullptr);
      if (blocks == nullptr) return;
      juce::DynamicObject::Ptr namParams = new juce::DynamicObject();
      namParams->setProperty("enabled", true);
      namParams->setProperty("mix", 1.0);
      namParams->setProperty("inputGain", 0.5);
      namParams->setProperty("outputGain", 0.5);
      namParams->setProperty("namAmp", true);
      namParams->setProperty("ampToneStackStyle", 5);
      namParams->setProperty("ampToneStackStatic", false);
      juce::DynamicObject::Ptr namTone = new juce::DynamicObject();
      namTone->setProperty("id", 1);
      namTone->setProperty("title", "Leak Test Amp");
      namTone->setProperty("format", "nam");
      juce::DynamicObject::Ptr namBlock = new juce::DynamicObject();
      namBlock->setProperty("blockId", "blk-namamp-leak");
      namBlock->setProperty("kind", "tone");
      namBlock->setProperty("activeModelId", 1);
      namBlock->setProperty("loaded", true);
      namBlock->setProperty("tone", juce::var(namTone.get()));
      namBlock->setProperty("params", juce::var(namParams.get()));
      blocks->add(juce::var(namBlock.get()));
      live.backend->setChain(chain);
      LiveScenario::pump(600);  // the store polls the revision
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      // Count the VISIBLE CycleToggles carrying the Voicing label (the
      // tsModeToggle's a11y button text). NodeStrip internals are private to
      // NodeView.cpp, so the component-tree walk is the only seam.
      auto countVoicingToggles = [](nodeview::NodeView* n) {
        int visible = 0;
        std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
          for (auto* ch : c.getChildren()) {
            if (ch == nullptr) continue;
            if (auto* ct = dynamic_cast<CycleToggle*>(ch))
              if (ct->isVisible() && ct->getButtonText().startsWith("Voicing:")) ++visible;
            walk(*ch);
          }
        };
        walk(*n);
        return visible;
      };
      // Select the injected NAM Amp cell (a tone block's help text is its
      // tone title).
      juce::Component* namCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Leak Test Amp")) namCell = ch;
      expect(namCell != nullptr, "no NAM Amp cell in the node grid");
      if (namCell == nullptr) return;
      drive::click(live.root(), *namCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      // Positive control: the Voicing toggle IS visible on the NAM strip.
      expect(countVoicingToggles(node) == 1,
             "the NAM Amp strip must show its Fitted/Static voicing toggle");
      // No-leak regression: selecting Spring Reverb after the NAM Amp must
      // hide it. It used to ride over with stale NAM bounds (user screenshot).
      const std::string srId = svc.chain.addEffect("springReverb", ChainSide::left, 3);
      LiveScenario::pump(300);
      expect(!srId.empty(), "springReverb addEffect returned no id");
      if (srId.empty()) return;
      juce::Component* srCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Spring Reverb")) srCell = ch;
      expect(srCell != nullptr, "no Spring Reverb cell in the node grid");
      if (srCell == nullptr) return;
      drive::click(live.root(), *srCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      expect(countVoicingToggles(node) == 0,
             "the NAM Amp Fitted/Static toggle leaked onto the Spring Reverb strip");
      // And back: the NAM strip must re-show it (syncStrip -> refreshModeLine
      // re-asserts visibility; layoutStripKnobs resyncs the bounds). Re-find
      // the cell: the cells are persistent components updated in place, and
      // the springReverb add shifted the NAM block to a different slot.
      juce::Component* namCell2 = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Leak Test Amp")) namCell2 = ch;
      expect(namCell2 != nullptr, "the NAM Amp cell vanished after the springReverb add");
      if (namCell2 == nullptr) return;
      drive::click(live.root(), *namCell2);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      expect(countVoicingToggles(node) == 1,
             "the NAM Amp strip lost its voicing toggle after switching away and back");
    }
    {
      beginTest("the bbdChorus strip's AA knob commit is live (AAKnobCommitIsLiveThroughStrip)");
      // User report: "AA doesnt seem to apply on anything via the AA knob
      // unless you are actively moving it" -- the value-vs-committed
      // divergence class. Commit AA through the strip's REAL knob path and
      // pin the UI-side half of the contract: (1) the commit reaches the
      // BACKEND's chain under the AA param name, (2) the knob HOLDS the
      // committed value through the post-release resync (no snap-back to a
      // stale model value), (3) the UI model converged on it. The engine-side
      // half lives in DspTests
      // (BbdChorusModeTest.AAKnobCommitIsLiveThroughCarrierPath).
      LiveScenario live(*this, "node-bbdchorus-aa-knob");
      if (!live.ok) return;
      auto& svc = live.root().services();
      auto* node = findNode(live.root());
      expect(node != nullptr, "no NodeView in the bbdChorus scenario");
      if (node == nullptr) return;
      juce::Component* bcCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("BBD Chorus")) bcCell = ch;
      expect(bcCell != nullptr, "no BBD Chorus cell in the node grid");
      if (bcCell == nullptr) return;
      drive::click(live.root(), *bcCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      Knob* aa = nullptr;
      for (auto* k : node->knobsForE2E())
        if (k != nullptr && k->knobLabel() == "AA") aa = k;
      expect(aa != nullptr, "the bbdChorus strip has no AA knob");
      if (aa == nullptr) return;
      const auto* blk0 = svc.chain.state().findBlock("fx-bbdchorus");
      expect(blk0 != nullptr && std::abs(blk0->bbdChorusAA - 0.4) < 1e-6,
             "the scenario's AA dial did not land at the factory 0.4");
      // Commit through the knob's real emit path (the drag/wheel/key routes
      // all funnel through emit -> onChange -> ChainStore::setBlockParam).
      aa->driveEmit(0.9f);
      LiveScenario::pump(600);  // the mock revision + the store's resync settle
      // (1) The COMMIT lives in the BACKEND's chain -- the knob's value
      // reached MockBackend::setBlockParam under the AA param name.
      double committed = -1.0;
      if (auto* st = live.backend->getChainState(0).getDynamicObject())
        if (const auto* lane = st->getProperty("chain").getArray())
          for (const auto& b : *lane)
            if (b["blockId"].toString() == "fx-bbdchorus")
              if (const auto* p = b["params"].getDynamicObject())
                committed = static_cast<double>(p->getProperty("bbdChorusAA"));
      expect(std::abs(committed - 0.9) < 1e-3,
             "the AA knob's commit never reached the backend (bbdChorusAA=" +
                 juce::String(committed) + ")");
      // (2) The knob HOLDS the committed value through the resync -- no
      // snap-back (the documented face-order divergence class).
      expect(std::abs(aa->value() - 0.9f) < 0.01f,
             "the AA knob snapped back after release (value=" +
                 juce::String(aa->value()) + ")");
      // (3) The UI model (the resync's source) converged on the commit.
      const auto* blk1 = svc.chain.state().findBlock("fx-bbdchorus");
      expect(blk1 != nullptr && std::abs(blk1->bbdChorusAA - 0.9) < 1e-3,
             "the UI model did not converge on the committed AA");
    }
    {
      beginTest("the oceanReverb strip shows the Hall mode line (mode menu) and the preset bar");
      // The M0 mode axis: a fresh block sits at mode 0 (kHall), so the mode
      // line reads the MODE NAME ("Hall"), its tooltip truthfully promises the
      // mode menu (openModeMenu now finds an oceanReverb modeTable entry),
      // the menu carries the six mode rows (M4 widened the axis with the
      // kSpringBed hybrid, M5 with the kTankBed hybrid), and picking one
      // re-labels the line. The preset
      // bar must stay visible (it carries the 5 factory ocean characters,
      // all pinned to mode 0 until M6 re-cuts them one-per-mode).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string ocId = svc.chain.addEffect("oceanReverb", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!ocId.empty(), "oceanReverb addEffect returned no id");
      if (ocId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* ocCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Ocean Reverb")) ocCell = ch;
      expect(ocCell != nullptr, "no Ocean Reverb cell in the node grid");
      if (ocCell == nullptr) return;
      drive::click(live.root(), *ocCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      // Collect the strip's mode-line and preset-bar buttons (the echoBoost
      // walk pattern; the mode line is found by its truthful menu tooltip --
      // the strip name is a Label, so no TextButton collides with it).
      juce::TextButton* modeB = nullptr;
      juce::TextButton* presetB = nullptr;
      std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* ch : c.getChildren()) {
          if (ch == nullptr) continue;
          if (auto* tb = dynamic_cast<juce::TextButton*>(ch)) {
            if (tb->getHelpText().startsWith("Click to open the mode menu")) modeB = tb;
            else if (tb->getButtonText() == "Presets") presetB = tb;
          }
          walk(*ch);
        }
      };
      walk(*node);
      expect(modeB != nullptr,
             "the oceanReverb strip must show a mode line with the menu tooltip");
      expect(presetB != nullptr && presetB->isVisible(),
             "the oceanReverb strip must show the preset bar (the 5 factory characters)");
      if (modeB == nullptr) return;
      expect(modeB->getButtonText() == "Hall",
             "a fresh oceanReverb block must read mode 0 (Hall), got: "
                 + modeB->getButtonText());
      // The menu opens with the six mode rows (the modeTable entry M0 added,
      // widened to five by M4's kSpringBed and to six by M5's kTankBed).
      live.mouse().click(live.centre(*modeB));
      const auto findMenu = [&] {
        return first(live.root(), [](juce::Component& c) { return isPopover(c); });
      };
      LiveScenario::until([findMenu] { return findMenu() != nullptr; }, 4000);
      auto* menu = dynamic_cast<t3k::ui::ContextMenu*>(findMenu());
      expect(menu != nullptr, "the mode-line click must open the ocean mode menu");
      if (menu == nullptr) return;
      juce::String joined;
      int rowCount = 0;
      t3k::ui::MenuRow* shimmer = nullptr;
      for (int i = 0; i < menu->getNumChildComponents(); ++i)
        if (auto* row = dynamic_cast<t3k::ui::MenuRow*>(menu->getChildComponent(i))) {
          ++rowCount;
          joined += (joined.isEmpty() ? juce::String() : juce::String(" /"))
                      + row->getButtonText();
          if (row->getButtonText() == "Shimmer") shimmer = row;
        }
      expect(rowCount == OceanReverb::kNumModes,
             "the ocean mode menu must carry the six mode rows, got "
                 + juce::String(rowCount) + " [" + joined + "]");
      expect(joined == juce::String("Hall /Tape /Gated /Shimmer /Surf /Swell"),
             "the ocean mode rows must read Hall/Tape/Gated/Shimmer/Surf/"
             "Swell (the mode-4/5 display rename, spec spc-1797180294690-"
             "80628), got: " + joined);
      // Picking "Shimmer" re-labels the mode line (the menu's onSelect writes
      // oceanReverbMode; refreshModeLine re-reads it). The strip's mode button
      // is a persistent member, so modeB stays valid across the refresh.
      expect(shimmer != nullptr, "the Shimmer row is missing from the ocean mode menu");
      if (shimmer != nullptr && shimmer->onClick) shimmer->onClick();
      LiveScenario::pump(300);
      expect(modeB->getButtonText() == "Shimmer",
             "picking Shimmer must re-label the mode line, got: " + modeB->getButtonText());
    }
    {
      beginTest("the ampTremolo strip reveals the four preset buttons (AmpTremoloStripShowsPresetBar)");
      // The 2026-12 ampTremolo wave copied the juneChorus preset-bar pattern:
      // refreshModeLine's ampTremolo branch reveals the bar. The bug this
      // pins: refreshModeLine's SECOND (type-line) if-chain ended in a final
      // else that hid presetB() for every kind NOT listed in that chain --
      // the branch reveal was squashed after the fact, layoutStripKnobs
      // skipped the bar's bounds (it only lays the bar out when presetB is
      // visible), and NONE of the four buttons appeared on the strip (user
      // report: no preset UI on the Amp Tremolo node view). NodeStrip
      // internals are private to NodeView.cpp, so the component-tree walk
      // is the only seam (the oceanReverb preset-bar pin's idiom).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string atId = svc.chain.addEffect("ampTremolo", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!atId.empty(), "ampTremolo addEffect returned no id");
      if (atId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* atCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Amp Trem")) atCell = ch;
      expect(atCell != nullptr, "no Amp Trem cell in the node grid");
      if (atCell == nullptr) return;
      drive::click(live.root(), *atCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      // Find the four preset-bar buttons by the help texts the reveal branch
      // sets; isVisible() alone is not enough -- an un-laid-out JUCE
      // component is still "visible" with 0x0 bounds, which is exactly the
      // broken state's shape, so pin width > 0 too.
      juce::TextButton* presetB = nullptr;
      juce::TextButton* presetNameB = nullptr;
      juce::TextButton* savePresetB = nullptr;
      juce::TextButton* deletePresetB = nullptr;
      std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* ch : c.getChildren()) {
          if (ch == nullptr) continue;
          if (auto* tb = dynamic_cast<juce::TextButton*>(ch)) {
            const auto h = tb->getHelpText();
            if (h == "Choose a preset (built-in or user)") presetB = tb;
            else if (h == "Rename the current user preset") presetNameB = tb;
            else if (h.startsWith("Save the current program")) savePresetB = tb;
            else if (h == "Delete the current user preset") deletePresetB = tb;
          }
          walk(*ch);
        }
      };
      walk(*node);
      expect(presetB != nullptr && presetB->isVisible() && presetB->getWidth() > 0,
             "the ampTremolo strip must show the Presets button (the second "
             "if-chain's final else used to squash the branch reveal)");
      expect(presetNameB != nullptr && presetNameB->isVisible() && presetNameB->getWidth() > 0,
             "the ampTremolo strip must show the preset-name button");
      expect(savePresetB != nullptr && savePresetB->isVisible() && savePresetB->getWidth() > 0,
             "the ampTremolo strip must show the Save button");
      expect(deletePresetB != nullptr && deletePresetB->isVisible() && deletePresetB->getWidth() > 0,
             "the ampTremolo strip must show the Delete button");
    }
    {
      beginTest("the juneChorus strip reveals the preset bar clear of M1/M2 (JuneChorusStripShowsPresetBar)");
      // The sibling preset-wave fix: refreshModeLine's juneChorus branch
      // reveals the bar, and the second chain's final else used to squash that
      // reveal with its presetB hide (gone now). layoutStripKnobs shifts the
      // bar right of the M1/M2 toggles (+2x44+6, the rackReverb pattern) so
      // the bar cannot overlap them.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string jcId = svc.chain.addEffect("juneChorus", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!jcId.empty(), "juneChorus addEffect returned no id");
      if (jcId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* jcCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("June Chorus")) jcCell = ch;
      expect(jcCell != nullptr, "no June Chorus cell in the node grid");
      if (jcCell == nullptr) return;
      drive::click(live.root(), *jcCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the juneChorus strip must show the Presets button (the second "
             "if-chain's final else used to squash the branch reveal)");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the juneChorus strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the juneChorus strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the juneChorus strip must show the Delete button");
      auto* m1 = findButtonByHelpPrefix(*node, "M1: ");
      auto* m2 = findButtonByHelpPrefix(*node, "M2: ");
      expect(m1 != nullptr && m1->isVisible() && m1->getWidth() > 0,
             "the juneChorus M1 toggle must stay visible + laid out");
      expect(m2 != nullptr && m2->isVisible() && m2->getWidth() > 0,
             "the juneChorus M2 toggle must stay visible + laid out");
      if (m2 != nullptr && bar.preset != nullptr)
        expect(bar.preset->getX() >= m2->getRight(),
               "the juneChorus preset bar must sit clear of the M1/M2 toggles "
               "(the +2x44+6 header shift), got bar x=" + juce::String(bar.preset->getX())
                   + " vs M2 right=" + juce::String(m2->getRight()));
    }
    {
      beginTest("the bbdChorus strip reveals the preset bar with the Clean toggle (BbdChorusStripShowsPresetBar)");
      // Same squash fix as juneChorus, plus the pre-existing Clean gap: the
      // Clean toggle was revealed by refreshModeLine but no layout branch ever
      // positioned it (stale bounds). layoutStripKnobs' bcChorus slot now lays
      // it out and the bar shifts +44+6 around it.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string bcId = svc.chain.addEffect("bbdChorus", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!bcId.empty(), "bbdChorus addEffect returned no id");
      if (bcId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* bcCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("BBD Chorus")) bcCell = ch;
      expect(bcCell != nullptr, "no BBD Chorus cell in the node grid");
      if (bcCell == nullptr) return;
      drive::click(live.root(), *bcCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the bbdChorus strip must show the Presets button (the second "
             "if-chain's final else used to squash the branch reveal)");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the bbdChorus strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the bbdChorus strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the bbdChorus strip must show the Delete button");
      auto* clean = findButtonByHelpPrefix(*node, "Clean: ");
      expect(clean != nullptr && clean->isVisible() && clean->getWidth() > 0,
             "the bbdChorus Clean toggle must be visible + laid out (it used "
             "to render at stale bounds)");
      if (clean != nullptr && bar.preset != nullptr)
        expect(bar.preset->getX() >= clean->getRight(),
               "the bbdChorus preset bar must sit clear of the Clean toggle "
               "(the +44+6 header shift), got bar x=" + juce::String(bar.preset->getX())
                   + " vs Clean right=" + juce::String(clean->getRight()));
    }
    {
      beginTest("the c1Chorus strip reveals the preset bar with the Spread knob, no toggle (C1ChorusStripShowsPresetBar)");
      // The c1Chorus branch carries its OWN reveal (the bbdChorus pattern):
      // the bar shows. The 2026-12 spread-knob wave (spec spc-1797562717247)
      // replaced the tapA On/Off toggle with an 8th strip knob: no TextButton
      // may carry the "Spread: " help any more, the grid is 8 knobs ending in
      // "Spread", and the mode-inactive grey-out (spec spc-1797562658291)
      // flips live when the mode changes.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string c1Id = svc.chain.addEffect("c1Chorus", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!c1Id.empty(), "c1Chorus addEffect returned no id");
      if (c1Id.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* c1Cell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("C-1 Chorus")) c1Cell = ch;
      expect(c1Cell != nullptr, "no C-1 Chorus cell in the node grid");
      if (c1Cell == nullptr) return;
      drive::click(live.root(), *c1Cell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the c1Chorus strip must show the Presets button (its own reveal branch)");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the c1Chorus strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the c1Chorus strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the c1Chorus strip must show the Delete button");
      // The tapA Spread toggle is GONE (the spc-1797562717247 wave): no
      // TextButton may carry its help prefix any more, and the preset bar no
      // longer shifts around a header slot.
      expect(findButtonByHelpPrefix(*node, "Spread: ") == nullptr,
             "the c1Chorus strip must NOT carry the old Spread On/Off toggle");
      // Spread is now the strip's 8th knob (trio + 5 dials); the grey-out pin
      // re-looks-up the knobs each time (a rebuild would stale the pointers).
      auto findKnob = [node](const char* lbl) -> Knob* {
        for (auto* k : node->knobsForE2E())
          if (k != nullptr && k->knobLabel() == juce::String(lbl)) return k;
        return nullptr;
      };
      expectEquals((int)node->knobsForE2E().size(), 8,
                   "the c1Chorus strip must carry 8 knobs (trio + 5 dials)");
      expect(findKnob("Spread") != nullptr && findKnob("Spread")->isVisible(),
             "the c1Chorus strip must carry the Spread knob (the tapA toggle's replacement)");
      expect(findKnob("Gain") != nullptr, "the c1Chorus strip's dial must be labelled Gain (the Level rename)");
      // Mode-inactive grey-out at the default Chorus mode: the Vibrato dials
      // are inert (dimmed + disabled); Gain/Intensity/Spread stay live.
      expect(findKnob("Vib Depth") != nullptr && !findKnob("Vib Depth")->isEnabled(),
             "Chorus mode: the Vib Depth knob must be greyed out (inert)");
      expect(findKnob("Vib Rate") != nullptr && !findKnob("Vib Rate")->isEnabled(),
             "Chorus mode: the Vib Rate knob must be greyed out (inert)");
      expect(findKnob("Gain") != nullptr && findKnob("Gain")->isEnabled()
                 && findKnob("Intensity") != nullptr && findKnob("Intensity")->isEnabled()
                 && findKnob("Spread") != nullptr && findKnob("Spread")->isEnabled(),
             "Chorus mode: Gain/Intensity/Spread must stay live");
      // A mode pick flips the dimming live (the ChainStore listener ->
      // chainChanged -> syncStrip -> refreshModeLine path): Vibrato
      // supersedes Intensity (the vib pair drives rate+depth) and mutes the
      // dry, which makes Stereo Spread behaviorally inert.
      svc.chain.setBlockParam(c1Id, "c1ChorusMode", 1.0);
      LiveScenario::pump(600);
      expect(findKnob("Intensity") != nullptr && !findKnob("Intensity")->isEnabled(),
             "Vibrato mode: the Intensity knob must be greyed out (inert)");
      expect(findKnob("Spread") != nullptr && !findKnob("Spread")->isEnabled(),
             "Vibrato mode: the Spread knob must be greyed out (dry muted -- spread inert)");
      expect(findKnob("Vib Depth") != nullptr && findKnob("Vib Depth")->isEnabled()
                 && findKnob("Vib Rate") != nullptr && findKnob("Vib Rate")->isEnabled(),
             "Vibrato mode: the Vib Depth/Rate knobs must be live");
    }
    {
      beginTest("the vibrato strip reveals the preset bar (VibratoStripShowsPresetBar)");
      // The 2026-12-15 vibrato wave joins the SECOND-chain reveal list
      // (k == "retroreverb" || ... || k == "uniMod" || k == "vibrato") --
      // this pin proves the bar shows for the new kind (no header toggles
      // in v1, so there is no M1/M2/Clean clearance assertion here).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string viId = svc.chain.addEffect("vibrato", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!viId.empty(), "vibrato addEffect returned no id");
      if (viId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* viCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Vibrato")) viCell = ch;
      expect(viCell != nullptr, "no Vibrato cell in the node grid");
      if (viCell == nullptr) return;
      drive::click(live.root(), *viCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the vibrato strip must show the Presets button (the six factory "
             "characters come from presetFactoryTable(\"vibrato\"))");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the vibrato strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the vibrato strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the vibrato strip must show the Delete button");
    }
    {
      beginTest("the phaser strip reveals the preset bar (PhaserStripShowsPresetBar)");
      // Phaser joins the SECOND-chain preset-bar reveal list (NodeView.cpp:
      // ... || k == "vibrato" || k == "phaser") -- this pin proves the bar shows
      // for the new kind (no header toggles in v1, so there is no M1/M2/Clean
      // clearance assertion here). The six factory characters come from
      // presetFactoryTable("phaser").
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string phId = svc.chain.addEffect("phaser", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!phId.empty(), "phaser addEffect returned no id");
      if (phId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* phCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Phaser")) phCell = ch;
      expect(phCell != nullptr, "no Phaser cell in the node grid");
      if (phCell == nullptr) return;
      drive::click(live.root(), *phCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the phaser strip must show the Presets button (the six factory "
             "characters come from presetFactoryTable(\"phaser\"))");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the phaser strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the phaser strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the phaser strip must show the Delete button");
    }
    {
      beginTest("the autowah strip reveals the preset bar (AutoWahStripShowsPresetBar)");
      // AutoWah joins the SECOND-chain preset-bar reveal list (NodeView.cpp:
      // ... || k == "phaser" || k == "autowah") -- this pin proves the bar
      // shows for the new kind. It would FAIL pre-fix: without the reveal-list
      // entry the bar never shows (the rackDelay dead-no-op law). The six
      // factory rows come from presetFactoryTable("autowah"). The strip ALSO
      // carries the Direction header toggle (a true Up/Down toggle) -- asserted
      // here via the cell's presence, the toggle state rides refreshModeLine.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string awId = svc.chain.addEffect("autowah", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!awId.empty(), "autowah addEffect returned no id");
      if (awId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* awCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Auto Wah")) awCell = ch;
      expect(awCell != nullptr, "no Auto Wah cell in the node grid");
      if (awCell == nullptr) return;
      drive::click(live.root(), *awCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the autowah strip must show the Presets button (the six factory "
             "rows come from presetFactoryTable(\"autowah\"))");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the autowah strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the autowah strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the autowah strip must show the Delete button");
    }
    {
      beginTest("the fetCompressor strip reveals the preset bar (FetCompressorStripShowsPresetBar)");
      // FET Compressor joins the SECOND-chain shared preset-bar reveal list
      // (NodeView.cpp: ... || k == "rackDelay" || k == "fetCompressor") --
      // the node-strip preset-bar wave retired the FET type-line preset menu
      // (the old fet branch + openTypeMenu's fet branch) in the bar's favor.
      // This pin proves the bar shows for the new kind (it would FAIL
      // pre-fix: without the reveal-list entry the bar never shows -- the
      // rackDelay dead-no-op law) and that the retired type line leaves no
      // visible surface. The six factory rows come from
      // presetFactoryTable("fetCompressor") (built from
      // FetCompressor::presetName/presetForMode).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string fetId =
          svc.chain.addEffect("fetCompressor", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!fetId.empty(), "fetCompressor addEffect returned no id");
      if (fetId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* fetCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("FET Comp")) fetCell = ch;
      expect(fetCell != nullptr, "no FET Comp cell in the node grid");
      if (fetCell == nullptr) return;
      drive::click(live.root(), *fetCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the fetCompressor strip must show the Presets button (the six factory "
             "rows come from presetFactoryTable(\"fetCompressor\"))");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the fetCompressor strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the fetCompressor strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the fetCompressor strip must show the Delete button");
      // The mode line keeps the CIRCUIT mode name (the fresh-insert default
      // is circuit 0, "Classic") and the bar takes the header row unshifted
      // (FET carries no header toggles): the mode button (nameW wide) and
      // the Presets button must NOT overlap -- both are NodeStrip children,
      // so their getBounds() (PARENT-relative; getLocalBounds() is always
      // (0,0,w,h) and would false-positive) share a coordinate space.
      auto* modeB = findButtonByHelpPrefix(*node, "Click to open the mode menu");
      expect(modeB != nullptr && modeB->getButtonText() == "Classic",
             "the FET mode line must carry the circuit mode name (Classic at "
             "the fresh-insert default)");
      if (modeB != nullptr && bar.preset != nullptr) {
        std::printf("  [fet-strip-geom] strip w=%d modeB=%s presetB=%s\n",
                    node->getWidth(), modeB->getBounds().toString().toRawUTF8(),
                    bar.preset->getBounds().toString().toRawUTF8());
        expect(!modeB->getBounds().intersects(bar.preset->getBounds()),
               "the preset bar must not overlap the mode button (the header "
               "row layout: bar at 14+nameW+8, no shift for FET)");
      }
      // The retired type-line preset menu leaves no visible surface: its
      // identity help ("Click to open the preset menu") is gone from the
      // code, and typeB_ is asserted hidden by the first-chain fet branch
      // (the shared reveal branch never touches tb -- the ampTremolo
      // precedent). No visible TextButton may carry the old help anywhere
      // in the tree.
      std::function<void(juce::Component&)> noOldTypeLine =
          [&](juce::Component& c) {
            for (auto* ch : c.getChildren()) {
              if (ch == nullptr) continue;
              if (auto* tb = dynamic_cast<juce::TextButton*>(ch))
                expect(!(tb->isVisible() &&
                         tb->getHelpText() == "Click to open the preset menu"),
                       "the retired FET type-line preset menu must not linger "
                       "visible");
              noOldTypeLine(*ch);
            }
          };
      noOldTypeLine(live.root());
    }
    {
      beginTest("the fetCompressor Presets menu carries the six factory rows and a Pump pick lands re-base-safe (FetCompressorFactoryMenu)");
      // Dead-no-op trap guard: openPresetMenu early-returns on an EMPTY
      // factory table, so an empty presetFactoryTable("fetCompressor") would
      // make the Presets button dead (the studioreverb law). This pin opens
      // the REAL menu -- the PresetMenu Popover lands in the overlay layer,
      // a descendant of the root -- and asserts the six factory rows, then
      // picks Pump through a real row click.
      // Capture-order observable equivalent: presetCapture/presetFactoryTable
      // are file-local statics in NodeView.cpp with no test seam (the
      // autowah/phaser "rows duplicated verbatim" pattern), so the row order
      // is pinned by APPLYING a factory row through the real openPresetMenu
      // path: the Pump pick writes the fetPreset label first (the persisted
      // factory identity stays in sync), then the 11 control keys in capture
      // order. NOTE the re-base law itself (ratio-first vs threshold-first)
      // is engine-side and pinned by
      // FetCompressorPresetPushOrderingIsRebaseSafe + FactoryRowsLandInRowOrder
      // in DspTests -- the testbed mock writes raw params and never re-bases.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string fetId =
          svc.chain.addEffect("fetCompressor", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!fetId.empty());
      if (fetId.empty()) return;
      auto* node = findNode(live.root());
      if (node == nullptr) return;
      juce::Component* fetCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("FET Comp")) fetCell = ch;
      if (fetCell == nullptr) return;
      drive::click(live.root(), *fetCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      if (bar.preset == nullptr) return;
      drive::click(live.root(), *bar.preset);
      LiveScenario::pump(200);
      t3k::ui::Popover* menu = nullptr;
      std::function<void(juce::Component&)> findMenu =
          [&](juce::Component& c) {
            if (menu != nullptr) return;
            for (auto* ch : c.getChildren()) {
              if (ch == nullptr) continue;
              if (auto* p = dynamic_cast<t3k::ui::Popover*>(ch))
                if (p->isOpen()) { menu = p; return; }
              findMenu(*ch);
            }
          };
      findMenu(live.root());
      expect(menu != nullptr,
             "the Presets click must open the PresetMenu popover -- an EMPTY "
             "presetFactoryTable(\"fetCompressor\") makes openPresetMenu "
             "early-return (the dead-no-op trap)");
      if (menu == nullptr) return;
      // The six factory rows, the engine's preset names (presetName order).
      for (const char* nm : {"Studio", "Vocal", "Fat Bass", "SnareSnap", "Pump",
                             "AllFET"}) {
        bool found = false;
        for (auto* ch : menu->getChildren())
          if (auto* row = dynamic_cast<t3k::ui::MenuRow*>(ch))
            if (row->getButtonText() == nm) found = true;
        expect(found, juce::String("the factory menu must list ") + nm);
      }
      // Pick Pump (preset 4) through the real row click.
      t3k::ui::MenuRow* pumpRow = nullptr;
      for (auto* ch : menu->getChildren())
        if (auto* row = dynamic_cast<t3k::ui::MenuRow*>(ch))
          if (row->getButtonText() == "Pump") pumpRow = row;
      expect(pumpRow != nullptr);
      if (pumpRow == nullptr) return;
      drive::click(live.root(), *pumpRow);
      LiveScenario::pump(300);
      expect(!menu->isOpen(), "picking a factory row closes the menu");
      // The row's values landed through the generic apply, in the row's key
      // order: the fetPreset label first (the persisted factory identity
      // stays in sync), then the 11 controls (compared against the engine's
      // pinned table -- a re-hardcoded row would diverge here).
      const auto* blk = svc.chain.state().findBlock(fetId);
      expect(blk != nullptr);
      if (blk != nullptr) {
        const auto pr = FetCompressor::presetForMode(4);
        expect(blk->fetPreset == 4,
               "the factory row must sync the fetPreset identity");
        expect(std::abs(blk->fetRatio - pr.ratio) < 1e-9, "Pump ratio");
        expect(std::abs(blk->fetThreshold - pr.threshold) < 1e-9, "Pump threshold");
        expect(std::abs(blk->fetAttack - pr.attack) < 1e-9, "Pump attack");
        expect(std::abs(blk->fetRelease - pr.release) < 1e-9, "Pump release");
        expect(std::abs(blk->fetSag - pr.sag) < 1e-9, "Pump sag");
        expect(std::abs(blk->fetScHp - pr.scHp) < 1e-9, "Pump scHp");
        expect(std::abs(blk->fetScLp - pr.scLp) < 1e-9, "Pump scLp");
        expect(std::abs(blk->fetBody - pr.body) < 1e-9, "Pump body");
        expect(std::abs(blk->fetMid - pr.mid) < 1e-9, "Pump mid");
        expect(std::abs(blk->fetPresence - pr.presence) < 1e-9, "Pump presence");
        expect(std::abs(blk->fetSat - pr.sat) < 1e-9, "Pump sat");
      }
      // The bar reflects the pick: the name button reads "Pump" and stays
      // disabled (a factory preset is not a user preset).
      expect(bar.name != nullptr && bar.name->getButtonText() == "Pump",
             "the preset-name button must reflect the factory pick");
      if (bar.name != nullptr)
        expect(!bar.name->isEnabled(),
               "a factory preset must leave the name/delete buttons disabled");
    }
    {
      beginTest("the autowah strip exposes the Up/Down direction cycle (help + a11y + identity writes, name-only mode line)");
      // The 2026-12-15 ruling replaced the plain tapC Up/Down toggle (which no
      // header branch ever laid out) with the studioCompressor latency-cycle
      // idiom: a momentary 2-cell CycleToggle beside the name-only mode line.
      // Pins: uniform cells, Up (stored 0) highlighted by default, the help +
      // screen-reader name wiring, identity writes (cell == stored, wrap
      // Down -> Up), and the mode line reading the mode NAME ONLY ("Quack" --
      // the fresh-insert default; the old "Quack · Up" format is retired).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string awId = svc.chain.addEffect("autowah", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!awId.empty(), "autowah addEffect returned no id");
      if (awId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* awCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Auto Wah")) awCell = ch;
      expect(awCell != nullptr, "no Auto Wah cell in the node grid");
      if (awCell == nullptr) return;
      drive::click(live.root(), *awCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      std::vector<CycleToggle*> cycles;
      juce::TextButton* modeB = nullptr;
      juce::TextButton* presetB = nullptr;
      std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* ch : c.getChildren()) {
          if (ch == nullptr) continue;
          // visible-only: the other kinds' strips ride along hidden
          if (auto* ct = dynamic_cast<CycleToggle*>(ch))
            if (ct->isVisible()) cycles.push_back(ct);
          if (auto* tb = dynamic_cast<juce::TextButton*>(ch)) {
            if (tb->getHelpText().startsWith("Click to open the mode menu")) modeB = tb;
            if (tb->getHelpText().startsWith("Choose a preset")) presetB = tb;
          }
          walk(*ch);
        }
      };
      walk(*node);
      expect(cycles.size() == 1,
             "expected the one autowah direction CycleToggle on the strip, got " +
                 juce::String((int)cycles.size()));
      expect(modeB != nullptr, "the mode line is missing on the autowah strip");
      expect(presetB != nullptr, "the Presets button is missing on the autowah strip");
      if (cycles.size() != 1 || modeB == nullptr || presetB == nullptr) return;
      CycleToggle* dir = nullptr;
      for (auto* ct : cycles)
        if (ct->labels().size() == 2 && ct->labels()[0] == "Up") dir = ct;
      expect(dir != nullptr, "the Up|Down cycle strip is missing");
      if (dir == nullptr) return;
      expect(dir->labels()[1] == "Down", "the cycle must read Up | Down");
      // REGRESSION PROOF (the autowah6 overlap bug): the cycle must NOT
      // intersect the mode button OR the Presets button -- the preset bar
      // shifts right by the cycle's preferredWidth() + 6 (the autowah entry
      // in NodeView's px block), so the cycle sits between them. This pin
      // FAILS pre-fix (the unshifted bar started at the cycle's tx).
      std::printf("  [autowah-cycle-geom] strip w=%d modeB=%s dir=%s presetB=%s\n",
                  node->getWidth(), modeB->getBounds().toString().toRawUTF8(),
                  dir->getBounds().toString().toRawUTF8(),
                  presetB->getBounds().toString().toRawUTF8());
      expect(!dir->getBounds().intersects(modeB->getBounds()),
             "the direction cycle must not overlap the mode button, got " +
                 dir->getBounds().toString() + " vs " + modeB->getBounds().toString());
      expect(!dir->getBounds().intersects(presetB->getBounds()),
             "the direction cycle must not overlap the Presets button, got " +
                 dir->getBounds().toString() + " vs " + presetB->getBounds().toString());
      // Uniform spacing: the widget's convention -- one cell width for every
      // option, so the track is exactly two cells wide.
      expect(dir->cellWidth() > 0.0f &&
                 dir->preferredWidth() == 2 * juce::roundToInt(dir->cellWidth()),
             "the cycle's two options must share one uniform cell width, got " +
                 juce::String(dir->preferredWidth()) + " px over 2 cells of " +
                 juce::String(dir->cellWidth()));
      // Default = Up: stored 0, highlighted, help + screen-reader name set.
      expect(dir->selected() == 0, "the cycle must start on Up (the default)");
      expect(dir->getHelpText() == help::text(help::Key::autowahDirection),
             "the cycle must carry the direction help text");
      expect(dir->getButtonText() == juce::String("Direction: Up"),
             "the cycle's screen-reader name must read the selected option, got: " +
                 dir->getButtonText());
      // The mode line is NAME ONLY now (the direction half retired onto the
      // cycle): the fresh insert reads "Quack" (the 2026-12-15 default ruling).
      expect(modeB->getButtonText() == juce::String("Quack"),
             "the mode line must read the mode name only, got: " +
                 modeB->getButtonText());
      // Click cycles Up (0) -> Down (1) -> stored 1 and persists.
      drive::click(live.root(), *dir);
      LiveScenario::pump(300);
      const auto* blk = svc.chain.state().findBlock(awId);
      expect(blk != nullptr && blk->autoWahDirection == 1,
             "the cycle click must store Down=1, got " +
                 (blk == nullptr ? juce::String("no block")
                                 : juce::String(blk->autoWahDirection)));
      // Wrap: Down (1) -> Up (0) -> stored 0.
      drive::click(live.root(), *dir);
      LiveScenario::pump(300);
      const auto* blk2 = svc.chain.state().findBlock(awId);
      expect(blk2 != nullptr && blk2->autoWahDirection == 0,
             "the cycle must wrap to Up=0, got " +
                 (blk2 == nullptr ? juce::String("no block")
                                  : juce::String(blk2->autoWahDirection)));
    }
    {
      beginTest("the tapeEcho strip reveals the preset bar and wraps its five toggles to row 2 (TapeEchoStripShowsPresetBar)");
      // Same squash fix as juneChorus, plus the row-2 call: the stale
      // 2026-11-30 guard (heads = tapeEcho && !presetB().isVisible()) used to
      // SKIP laying out the five H1/H2/H3/Rev/Sync routing toggles once the
      // bar was visible; they now ride the second header row (y=45, 44x18,
      // above the knob grid at knobTop >= 64 -- nothing clips).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string teId = svc.chain.addEffect("tapeEcho", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!teId.empty(), "tapeEcho addEffect returned no id");
      if (teId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* teCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Tape Echo")) teCell = ch;
      expect(teCell != nullptr, "no Tape Echo cell in the node grid");
      if (teCell == nullptr) return;
      drive::click(live.root(), *teCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the tapeEcho strip must show the Presets button (the second "
             "if-chain's final else used to squash the branch reveal)");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the tapeEcho strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the tapeEcho strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the tapeEcho strip must show the Delete button");
      const char* heads[5] = {"H1: ", "H2: ", "H3: ", "REV: ", "Sync: "};
      for (const char* prefix : heads) {
        auto* tb = findButtonByHelpPrefix(*node, prefix);
        expect(tb != nullptr && tb->isVisible() && tb->getWidth() > 0,
               juce::String("the tapeEcho ") + prefix
                   + " toggle must stay visible + laid out (the row-2 wrap)");
        if (tb == nullptr) continue;
        expect(tb->getY() >= 45,
               juce::String("the tapeEcho ") + prefix
                   + " toggle must ride the second header row (y >= 45), got y="
                   + juce::String(tb->getY()));
        if (bar.preset != nullptr)
          expect(tb->getY() >= bar.preset->getBottom(),
                 juce::String("the tapeEcho ") + prefix
                     + " toggle must not overlap the preset bar row, got y="
                     + juce::String(tb->getY()) + " vs bar bottom="
                     + juce::String(bar.preset->getBottom()));
      }
    }
    {
      beginTest("the bbdDelay strip reveals the preset bar beside the T1-T3 taps (BbdDelayStripShowsPresetBar)");
      // Same squash fix as juneChorus. The T1/T2/T3 tap toggles keep their
      // header slot (no !presetB guard, pre-existing) and the bar shifts
      // +3x44+6 around them.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string bdId = svc.chain.addEffect("bbdDelay", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!bdId.empty(), "bbdDelay addEffect returned no id");
      if (bdId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* bdCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("BBD Delay")) bdCell = ch;
      expect(bdCell != nullptr, "no BBD Delay cell in the node grid");
      if (bdCell == nullptr) return;
      drive::click(live.root(), *bdCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      const auto bar = collectPresetBarButtons(*node);
      expect(bar.preset != nullptr && bar.preset->isVisible() && bar.preset->getWidth() > 0,
             "the bbdDelay strip must show the Presets button (the second "
             "if-chain's final else used to squash the branch reveal)");
      expect(bar.name != nullptr && bar.name->isVisible() && bar.name->getWidth() > 0,
             "the bbdDelay strip must show the preset-name button");
      expect(bar.save != nullptr && bar.save->isVisible() && bar.save->getWidth() > 0,
             "the bbdDelay strip must show the Save button");
      expect(bar.del != nullptr && bar.del->isVisible() && bar.del->getWidth() > 0,
             "the bbdDelay strip must show the Delete button");
      for (const char* prefix : {"T1: ", "T2: ", "T3: "}) {
        auto* tb = findButtonByHelpPrefix(*node, prefix);
        expect(tb != nullptr && tb->isVisible() && tb->getWidth() > 0,
               juce::String("the bbdDelay ") + prefix
                   + " tap toggle must stay visible + laid out");
      }
    }
    {
      beginTest("the timotheos strip exposes the Clip/Supply strips with the display-order swap (Open writes stored 1)");
      // The permutation contract: the strip displays Open|Soft|Hard while the
      // engine stores Hard=0 / Open=1 (default) / Soft=2 -- display cell 0
      // (Open) writes stored 1, cell 1 (Soft) writes stored 2, cell 2 (Hard)
      // writes stored 0 (the kTimotheosClipStored table, mirrored in
      // EffectTile.cpp + NodeView.cpp). The Supply strip is identity
      // (9V|12V|18V = stored 0/1/2). The mode line routes the clip name
      // through the SAME swap, so summary and highlight cannot disagree.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string timId = svc.chain.addEffect("timotheos", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!timId.empty(), "timotheos addEffect returned no id");
      if (timId.empty()) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* timCell = nullptr;
      for (auto* ch : node->getChildren())
        if (ch != nullptr && ch->getHelpText().contains("Timotheos")) timCell = ch;
      expect(timCell != nullptr, "no Timotheos cell in the node grid");
      if (timCell == nullptr) return;
      drive::click(live.root(), *timCell);
      LiveScenario::until([node] { return node->stripShown(); }, 4000);
      std::vector<CycleToggle*> cycles;
      juce::TextButton* modeB = nullptr;
      std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* ch : c.getChildren()) {
          if (ch == nullptr) continue;
          // visible-only: the other kinds' strips ride along hidden
          if (auto* ct = dynamic_cast<CycleToggle*>(ch))
            if (ct->isVisible()) cycles.push_back(ct);
          if (auto* tb = dynamic_cast<juce::TextButton*>(ch))
            if (tb->getHelpText().startsWith("Click to open the mode menu")) modeB = tb;
          walk(*ch);
        }
      };
      walk(*node);
      expect(cycles.size() == 2,
             "expected the two timotheos CycleToggles on the strip, got " +
                 juce::String((int)cycles.size()));
      expect(modeB != nullptr, "the mode line is missing on the timotheos strip");
      if (cycles.size() != 2 || modeB == nullptr) return;
      CycleToggle* clip = nullptr;
      CycleToggle* supply = nullptr;
      for (auto* ct : cycles) {
        if (ct->labels().size() == 3 && ct->labels()[0] == "Open") clip = ct;
        if (ct->labels().size() == 3 && ct->labels()[0] == "9V") supply = ct;
      }
      expect(clip != nullptr && supply != nullptr, "the Open|Soft|Hard / 9V|12V|18V strips are missing");
      if (clip == nullptr || supply == nullptr) return;
      const juce::String dot = juce::String(juce::CharPointer_UTF8(" \u00b7 "));
      // Defaults: clip stored 1 (Open) -> display cell 0; supply 0 (9V).
      expect(modeB->getButtonText() == juce::String("Open") + dot + juce::String("9V"),
             "the mode line must be the live Clip · Supply summary, got: " + modeB->getButtonText());
      expect(clip->selected() == 0 && supply->selected() == 0,
             "the strips must start on Open (stored 1) / 9V (stored 0)");
      // Clip click 1: Open (cell 0) -> Soft (cell 1) -> stored 2 (PERMUTED).
      drive::click(live.root(), *clip);
      LiveScenario::pump(300);
      const auto* blk = svc.chain.state().findBlock(timId);
      expect(blk != nullptr && blk->timotheosClip == 2.0,
             "display cell 1 (Soft) must write stored 2, got " +
                 (blk == nullptr ? juce::String("no block") : juce::String(blk->timotheosClip)));
      expect(modeB->getButtonText() == juce::String("Soft") + dot + juce::String("9V"),
             "the mode line must follow the clip strip, got: " + modeB->getButtonText());
      // Clip click 2: Soft (cell 1) -> Hard (cell 2, LAST) -> stored 0.
      drive::click(live.root(), *clip);
      LiveScenario::pump(300);
      const auto* blk2 = svc.chain.state().findBlock(timId);
      expect(blk2 != nullptr && blk2->timotheosClip == 0.0,
             "display cell 2 (Hard) must write stored 0, got " +
                 (blk2 == nullptr ? juce::String("no block") : juce::String(blk2->timotheosClip)));
      expect(modeB->getButtonText() == juce::String("Hard") + dot + juce::String("9V"),
             "the mode line must show Hard when stored 0, got: " + modeB->getButtonText());
      // Yellow highlight on the LAST cell (the permutation's Hard position).
      {
        const auto yellowAt = [](CycleToggle& ct, int cell) {
          juce::Image image(juce::Image::ARGB, ct.getWidth(), ct.getHeight(), true);
          image.clear(image.getBounds(), theme::kSurface);
          juce::Graphics g(image);
          ct.paintEntireComponent(g, false);
          const auto px = image.getPixelAt(juce::roundToInt(cell * ct.cellWidth()) + 2,
                                           ct.getHeight() - 3);
          return px.getRed() > 0.95f && px.getGreen() > 0.95f && px.getBlue() < 0.05f;
        };
        expect(yellowAt(*clip, 2), "the selected Hard cell (LAST) must carry the brand-yellow fill");
        expect(!yellowAt(*clip, 0), "the unselected Open cell stays on the bare track");
      }
      // Clip click 3: Hard (cell 2) -> Open (cell 0) -> stored 1 (the default).
      drive::click(live.root(), *clip);
      LiveScenario::pump(300);
      const auto* blk3 = svc.chain.state().findBlock(timId);
      expect(blk3 != nullptr && blk3->timotheosClip == 1.0,
             "display cell 0 (Open) must write stored 1, got " +
                 (blk3 == nullptr ? juce::String("no block") : juce::String(blk3->timotheosClip)));
      // Supply click: 9V (cell 0) -> 12V (cell 1) -> stored 1 (identity).
      drive::click(live.root(), *supply);
      LiveScenario::pump(300);
      const auto* blk4 = svc.chain.state().findBlock(timId);
      expect(blk4 != nullptr && blk4->timotheosSupply == 1.0,
             "the supply strip click must store 12V=1, got " +
                 (blk4 == nullptr ? juce::String("no block") : juce::String(blk4->timotheosSupply)));
      expect(modeB->getButtonText() == juce::String("Open") + dot + juce::String("12V"),
             "the mode line must follow both strips, got: " + modeB->getButtonText());
      // The gallery FULL tile resyncs both strips from the stored values.
      expect(toGallery(live));
      LiveScenario::pump(300);
      auto* tile = (EffectTile*)first(
          live.root(), [&](juce::Component& c) {
            auto* t = dynamic_cast<EffectTile*>(&c);
            return t != nullptr && t->block().blockId == timId;
          });
      expect(tile != nullptr, "timotheos EffectTile not constructed in the gallery");
      if (tile == nullptr) return;
      CycleToggle* tileClip = nullptr;
      CycleToggle* tileSupply = nullptr;
      int nonZeroKnobs = 0;
      for (auto* ch : tile->getChildren()) {
        if (ch == nullptr) continue;
        if (auto* ct = dynamic_cast<CycleToggle*>(ch)) {
          if (ct->labels().size() == 3 && ct->labels()[0] == "Open") tileClip = ct;
          if (ct->labels().size() == 3 && ct->labels()[0] == "9V") tileSupply = ct;
        }
        if (auto* k = dynamic_cast<Knob*>(ch))
          if (k->getWidth() > 0 && k->getHeight() > 0) ++nonZeroKnobs;
      }
      expect(tileClip != nullptr && tileSupply != nullptr,
             "the gallery tile must carry the Clip + Supply strips");
      expect(nonZeroKnobs >= 7,
             "expected >= 7 placed knobs (mix/in/out + the 4 pot knobs), got " +
                 juce::String(nonZeroKnobs));
      if (tileClip != nullptr && tileSupply != nullptr) {
        expect(tileClip->selected() == 0 && tileSupply->selected() == 1,
               "the tile strips must resync from the stored values (Open / 12V)");
        expect(tileClip->isVisible() && tileSupply->isVisible(),
               "the tile strips ride the full tile's y=44 band");
      }
    }
    {
      beginTest("1-2 param gallery tiles construct (wave/volume OOB crash)");
      // user m07658: adding a wave or volume effect CRASHED the app — the
      // EffectTile ctor read ps[0..2] unguarded, but wave has 2 params and
      // volume 1. Drive the REAL add path, then toggle to the gallery: the
      // GalleryLane builds the EffectTile, so construction + face render are
      // both proven here (the strip e2e covers the node path only).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string waveId = svc.chain.addEffect("wave", ChainSide::left, 2);
      const std::string volumeId = svc.chain.addEffect("volume", ChainSide::left, 3);
      LiveScenario::pump(300);
      expect(waveId.empty() == false, "wave addEffect returned no id");
      expect(volumeId.empty() == false, "volume addEffect returned no id");
      if (waveId.empty() || volumeId.empty()) return;
      expect(toGallery(live));
      LiveScenario::pump(300);
      auto* waveTile = (EffectTile*)first(
          live.root(), [&](juce::Component& c) {
            auto* t = dynamic_cast<EffectTile*>(&c);
            return t != nullptr && t->block().blockId == waveId;
          });
      auto* volumeTile = (EffectTile*)first(
          live.root(), [&](juce::Component& c) {
            auto* t = dynamic_cast<EffectTile*>(&c);
            return t != nullptr && t->block().blockId == volumeId;
          });
      expect(waveTile != nullptr, "wave EffectTile not constructed in the gallery");
      expect(volumeTile != nullptr, "volume EffectTile not constructed in the gallery");
      if (waveTile != nullptr)
        expect(waveTile->isShowing(), "wave tile not showing");
      if (volumeTile != nullptr)
        expect(volumeTile->isShowing(), "volume tile not showing");
    }
    {
      beginTest("studioChorus full tile positions all 10 face knobs + mix/in/out");
      // The studioChorus full (224px) tile declares 10 face params
      // (Rate/Depth/Offset/Width/Color/Tone/Input/Output/Delay/HPF) wired to
      // knobA_..knobE_, sig_, mod_, F_, G_ (Delay), H_ (HPF). The pre-fix
      // resized() had NO studioChorusFull case, so it fell to the generic
      // 3-column default that only positions a few knobs; the rest rendered at
      // 0,0,0,0 (invisible). This test drives the REAL add path, then asserts
      // every Knob child has non-zero bounds.
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string scId = svc.chain.addEffect("studioChorus", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!scId.empty(), "studioChorus addEffect returned no id");
      if (scId.empty()) return;
      expect(toGallery(live));
      LiveScenario::pump(300);
      auto* scTile = (EffectTile*)first(
          live.root(), [&](juce::Component& c) {
            auto* t = dynamic_cast<EffectTile*>(&c);
            return t != nullptr && t->block().blockId == scId;
          });
      expect(scTile != nullptr, "studioChorus EffectTile not constructed in the gallery");
      if (scTile == nullptr) return;
      // Count Knob children with non-zero bounds. The full tile has 13 knob
      // slots: mix_, in_, out_ + 10 face knobs (A/B/C/D/E/sig/mod/F/G/H). The
      // pre-fix layout left 5 of the 8 face knobs at 0x0.
      int nonZeroKnobs = 0;
      int totalKnobs = 0;
      for (auto* ch : scTile->getChildren()) {
        auto* k = dynamic_cast<Knob*>(ch);
        if (k == nullptr) continue;
        ++totalKnobs;
        if (k->getWidth() > 0 && k->getHeight() > 0) ++nonZeroKnobs;
      }
      expect(totalKnobs >= 13, "expected >= 13 knob children, got " + juce::String(totalKnobs));
      expect(nonZeroKnobs >= 13, "expected >= 13 non-zero-bounds knobs, got " + juce::String(nonZeroKnobs) + " / " + juce::String(totalKnobs) + " total");
    }
    {
      beginTest("studioChorus full tile mode combo is a 10-mode preset loader");
      // The studioChorus full tile now carries a real MODE SELECTOR (like
      // Studio Reverb's voice / Rack Reverb's preset loader): a 10-mode combo
      // in the top-left y=44 band whose onChange pushes a curated 9-param
      // preset into the block. Assert the combo is present/visible/populated
      // with non-zero bounds, and that selecting Deep (mode 2) raises
      // studioChorusDepth to ~0.85 (the preset loader works).
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      auto& svc = live.root().services();
      const std::string scId = svc.chain.addEffect("studioChorus", ChainSide::left, 2);
      LiveScenario::pump(300);
      expect(!scId.empty(), "studioChorus addEffect returned no id");
      if (scId.empty()) return;
      expect(toGallery(live));
      LiveScenario::pump(300);
      auto* scTile = (EffectTile*)first(
          live.root(), [&](juce::Component& c) {
            auto* t = dynamic_cast<EffectTile*>(&c);
            return t != nullptr && t->block().blockId == scId;
          });
      expect(scTile != nullptr, "studioChorus EffectTile not constructed in the gallery");
      if (scTile == nullptr) return;
      juce::ComboBox* modeCombo = nullptr;
      for (auto* ch : scTile->getChildren()) {
        if (auto* cb = dynamic_cast<juce::ComboBox*>(ch)) { modeCombo = cb; break; }
      }
      expect(modeCombo != nullptr, "studioChorus mode combo not found among tile children");
      if (modeCombo == nullptr) return;
      expect(modeCombo->isVisible(), "studioChorus mode combo is not visible");
      expect(modeCombo->getNumItems() == 10, "expected 10 modes, got " + juce::String(modeCombo->getNumItems()));
      expect(modeCombo->getWidth() > 0 && modeCombo->getHeight() > 0, "studioChorus mode combo has zero bounds");
      const double depthBefore = scTile->block().studioChorusDepth;
      modeCombo->setSelectedId(3);  // id 3 = mode 2 (Deep)
      LiveScenario::pump(120);
      const double depthAfter = scTile->block().studioChorusDepth;
      expect(scTile->block().studioChorusMode == 2,
             "studioChorusMode should be 2 after selecting Deep, got " + juce::String(scTile->block().studioChorusMode));
      expect(std::abs(depthAfter - 0.85) < 0.01,
             "studioChorusDepth should rise to ~0.85 for Deep, got " + juce::String(depthAfter));
      expect(depthAfter > depthBefore + 0.1,
             "preset loader did not raise studioChorusDepth");
    }
    {
      beginTest("the drag ghost starts at the source cell and the drop aims from its centre");
      // m04329: the ghost's top-left was the cell-LOCAL press point placed in
      // overlay coordinates, so it landed at the overlay's top-left for every
      // cell but the first (whose cell-local ~ overlay position coincides),
      // and the drop slot tracked the raw pointer (carrying the grab offset)
      // instead of the ghost centre. Pin both: the ghost sits on the source
      // cell in overlay space, and an off-centre press still lands the node
      // on the aimed slot.
      LiveScenario live(*this, "node-knob-change");
      if (!live.ok) return;
      auto* node = findNode(live.root());
      expect(node != nullptr);
      if (node == nullptr) return;
      juce::Component* convCell = nullptr;
      for (auto* ch : node->getChildren()) {
        if (ch != nullptr && ch->getHelpText().contains("Conv Rev")) convCell = ch;
      }
      expect(convCell != nullptr);
      if (convCell == nullptr) return;
      // [fx-delay, fx-chorus, tone, fx-conv]: the conv cell is index 3.
      const auto hostPos = node->getLocalPoint(node, convCell->getBounds().getTopLeft());
      drive::dragToPending(live.root(), *convCell, *convCell);  // press at the cell centre, no travel
      LiveScenario::pump(120);
      const auto gs = node->ghostStateForShot();  // "x=A y=B w=W h=H grab=(GX,GY)"
      jassert(gs.isNotEmpty() && !gs.startsWith("none"));
      if (gs.startsWith("none")) return;
      // Parse "x=A y=B w=W h=H grab=(GX,GY)": fields start at `start`;
      // the value ends at the next space / paren.
      auto fieldAt = [&gs](int start, const juce::String& key) -> int {
        const auto tail = gs.substring(start);
        const int rel = tail.indexOf(key);
        if (rel < 0) return -99999;
        const int a = start + rel;
        const int b = a + key.length();
        int e = gs.length();
        for (char c : {' ', ')', ','}) { // terminate at a field separator
          const int p = gs.indexOfChar(b, c);
          if (p >= 0 && p < e) e = p;
        }
        return e > b ? gs.substring(b, e).getIntValue() : gs.substring(b).getIntValue();
      };
      const int grabAt = gs.indexOf("grab=(");
      // The ghost sits at the source cell's overlay position (the pre-fix
      // value was the cell-local press, ~ (w/2, h/2), i.e. the overlay
      // top-left for every cell but the first).
      expect(fieldAt(0, "x=") == hostPos.x && fieldAt(0, " y=") == hostPos.y,
             "the ghost must start at the source cell: " + gs);
      expect(fieldAt(grabAt, "grab=(") == convCell->getWidth() / 2
           && fieldAt(grabAt + 7, "y=") == convCell->getHeight() / 2,  // grab == cell centre (the press point)
             "the grab offset must be the press point relative to the cell: " + gs);
      // The full cell snapshot (not a clipped quarter — the pre-fix ghost
      // inherited the cell-local press as its overlay top-left and the
      // visible region was a sliver).
      expect(fieldAt(0, " w=") == convCell->getWidth() && fieldAt(0, " h=") == convCell->getHeight(),
             "the ghost must carry the full cell snapshot: " + gs);
      // Aim the ghost centre at the FOURTH slot (cell 3) without releasing:
      // the slot math floors from the ghost centre, so an off-centre press
      // must not land a slot early.
      // Finish the travel to slot 1's centre WITHOUT releasing: pressing at
      // the source's centre means the pointer is a half-cell LEFT of the
      // ghost centre, so the pre-fix raw-pointer aim landed the node at
      // slot 0 (a cell early); the ghost-centre aim lands exactly on 1.
      auto dest = new juce::Component();
      const auto centre = node->cellCentreForShot(1);
      dest->setBounds(centre.x, centre.y, 1, 1);
      dest->setVisible(false);
      live.root().addAndMakeVisible(dest);
      drive::dragToPending(live.root(), *convCell, *dest);
      LiveScenario::pump(120);
      const auto ds = node->dragStateForShot();
      expect(ds.contains("target=1"), "the drop target must track the ghost centre (slot 1), got: " + ds);
      drive::releaseDrag(live.root(), *convCell, *dest);
      LiveScenario::pump(300);
      live.root().removeChildComponent(dest);
      delete dest;
      // The conv block lands at slot 1 (between delay and chorus): the
      // pre-fix raw-pointer aim landed it at slot 0.
      const auto lane = node->laneForShot();
      expectEquals(static_cast<int>(lane.size()), 4);
      juce::StringArray laneKinds;
      for (const auto& it : lane) laneKinds.add(it.effectKind);
      expect(lane.size() > 1 && lane[1].effectKind == "convolution",
             "the conv block must land at the aimed slot 1, lane=" + laneKinds.joinIntoString(","));
    }
    {
      beginTest("gallery wheel scroll is alive after a node-view cycle");
      LiveScenario live(*this, "node-main");
      if (!live.ok) return;
      expect(toGallery(live));
      auto* chain = findGallery(live.root());
      expect(chain != nullptr);
      if (chain == nullptr) return;
      auto& scroller = chain->scroller();
      auto* content = scroller.getViewedComponent();
      expect(content != nullptr);
      if (content == nullptr) return;
      // The fixture may fit the test window (no overflow to pan): the
      // input-reach regression is the tile-click test above; the pan is
      // asserted only when there is something to pan.
      const bool overflows = content->getWidth() > scroller.getMaximumVisibleWidth();
      if (overflows) {
        const int before = scroller.getViewPositionX();
        live.wheel(live.centre(*chain), 0.0f, -6.0f);  // a two-finger horizontal swipe, right
        LiveScenario::pump(200);
        expect(scroller.getViewPositionX() > before);
      }
    }
  }
};

// Conv-IR persist (E-2), UI layer: the processor-level fix (restoreConvIrs
// at the restore sites) has unit tests in DspTests; this is the user's
// save → switch → come-back repro through the preset path the UI drives.
struct ConvIrPresetTests : juce::UnitTest {
  ConvIrPresetTests() : juce::UnitTest("Conv IR preset persist", "ui") {}

  static juce::var withConv(const juce::var& chain, const juce::String& irName) {
    // var::clone is shallow: rebuild the inner chain array so the insert
    // below can't mutate the fixture chain the NoIR preset captured.
    // Element clones are shallow too — nothing mutates an element.
    auto c = chain.clone();
    juce::Array<juce::var> fresh;
    if (auto* oldArr = c["chain"].getArray())
      for (int i = 0; i < oldArr->size(); ++i) fresh.add((*oldArr)[i].clone());
    c.getDynamicObject()->setProperty("chain", juce::var(fresh));
    auto* blocks = c["chain"].getArray();
    juce::var item(new juce::DynamicObject());
    auto* o = item.getDynamicObject();
    o->setProperty("blockId", "fx-conv-test");
    o->setProperty("kind", "effect");
    o->setProperty("effectKind", "convolution");
    if (!irName.isEmpty()) {
      o->setProperty("convIrName", irName);
      o->setProperty("convIrLoaded", true);
    }
    blocks->insert(1, item);
    return c;
  }

  void runTest() override {
    beginTest("a preset remembers its convolver kernel across a switch");
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("chrome-preset-save");
    if (scenario == nullptr) {
      expect(false, "chrome-preset-save scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    // The fixture chain itself is the plain (IR-free) preset.
    auto plain = backend.savePreset("NoIR");
    const auto noIrId = plain["id"].toString();
    // Then the user's flow: add a convolver with a loaded kernel and save.
    backend.setChain(withConv(scenario->data["chain"].clone(), "t3k-ir-fixture.wav"));
    auto saved = backend.savePreset("WithIR");
    const auto irId = saved["id"].toString();
    expect(!irId.isEmpty());
    expect(backend.loadPreset(noIrId));
    auto away = backend.getChainState(-1);
    bool convAway = false;
    if (auto* arr = away["chain"].getArray())
      for (int i = 0; i < arr->size(); ++i)
        if ((*arr)[i]["kind"].toString() == "effect"
            && (*arr)[i]["effectKind"].toString() == "convolution")
          convAway = true;
    expect(!convAway, "switching to the plain preset must clear the convolver");

    // Come back: the kernel state must ride the preset's chain snapshot.
    expect(backend.loadPreset(irId));
    auto back = backend.getChainState(-1);
    bool loaded = false, named = false;
    if (auto* arr = back["chain"].getArray())
      for (int i = 0; i < arr->size(); ++i) {
        const auto& it = (*arr)[i];
        if (it["kind"].toString() == "effect" && it["effectKind"].toString() == "convolution") {
          loaded = (bool)it["convIrLoaded"];
          named = it["convIrName"].toString() == "t3k-ir-fixture.wav";
        }
      }
    expect(loaded, "restored preset must report a loaded conv kernel");
    expect(named, "restored preset must name the kernel");
  }
};

// Services::pointer: a desktop build follows the input, and the gallery's
// hover-revealed chrome pins while that input is a finger.
struct PointerTests : juce::UnitTest {
  PointerTests() : juce::UnitTest("Pointer", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  struct Counter : Pointer::Listener {
    int changes = 0;
    void pointerChanged() override { ++changes; }
  };

  // Each tone tile's action strip: the parent of its power button.
  static void collectStrips(juce::Component& c, std::vector<juce::Component*>& out) {
    if (c.getHelpText() == help::text(help::Key::blockPower) && c.findParentComponentOfClass<GalleryTile>() != nullptr)
      out.push_back(c.getParentComponent());
    for (auto* child : c.getChildren()) collectStrips(*child, out);
  }

  void runTest() override {
    Pointer pointer;
    Counter counter;
    pointer.addListener(&counter);
    if (design::kCoarsePointer) {
      beginTest("a touch platform is touch throughout");
      expect(pointer.coarse());
      pointer.sawInput(false);
      expect(pointer.coarse());
      expectEquals(counter.changes, 0);
      pointer.removeListener(&counter);
      return;
    }
    beginTest("a desktop build follows the last press or wheel turn");
    pointer.sawInput(true);
    expect(pointer.coarse());
    expectEquals(counter.changes, 1);
    pointer.sawInput(true);
    expectEquals(counter.changes, 1);  // no change, no call
    pointer.sawInput(false);
    expect(!pointer.coarse());
    expectEquals(counter.changes, 2);
    pointer.removeListener(&counter);

    beginTest("the tile chrome shows on every tile while the pointer is a finger");
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-stereo");
    if (scenario == nullptr) {
      expect(false, "main-stereo scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    ScaledHost host(backend, *scenario, fixtures.root);  // offscreen: no real pointer can hover it
    pump(300);
    auto& root = host.pluginRoot();
    std::vector<juce::Component*> strips;
    collectStrips(root, strips);
    expect(strips.size() >= 2, "expected the stereo lanes' tone tiles");
    auto allAt = [&](float alpha) {
      for (auto* s : strips)
        if (!juce::approximatelyEqual(s->getAlpha(), alpha)) return false;
      return true;
    };
    expect(allAt(0.0f), "hidden until hovered on a mouse");
    root.services().pointer.sawInput(true);
    expect(allAt(1.0f), "shown on touch");
    root.services().pointer.sawInput(false);
    expect(allAt(0.0f), "hidden again once a mouse clicks");

    // Through the peer: JUCE synthesises mouse-source moves (a relayout
    // under the pointer, the peers' pointer-leave handling), so a move must
    // not take the affordances away from a finger; a press does.
    beginTest("the tracker follows presses, not moves");
    juce::DocumentWindow window("pointer", juce::Colours::black, 0);
    window.setContentNonOwned(&host, true);
    showTestWindow(window);
    pump(300);
    auto* peer = host.getPeer();
    expect(peer != nullptr);
    if (peer != nullptr) {
      using Type = juce::MouseInputSource::InputSourceType;
      auto& tracked = root.services().pointer;
      tracked.sawInput(true);  // macOS has no touch source to drive, so seed the finger directly
      const auto at = peer->getComponent().getLocalBounds().getCentre().toFloat();
      juce::int64 now = juce::Time::currentTimeMillis();
      peer->handleMouseEvent(Type::mouse, at, juce::ModifierKeys(), 0.0f, 0.0f, ++now);
      peer->handleMouseEvent(Type::mouse, at.translated(8, 8), juce::ModifierKeys(), 0.0f, 0.0f, ++now);
      pump(50);
      expect(tracked.coarse(), "a mouse move leaves the finger in charge");
      peer->handleMouseEvent(Type::mouse, at.translated(8, 8), juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, ++now);
      peer->handleMouseEvent(Type::mouse, at.translated(8, 8), juce::ModifierKeys(), 0.0f, 0.0f, ++now);
      pump(50);
      expect(!tracked.coarse(), "a mouse press hands over");
    }
    window.setVisible(false);
  }
};

// Glow::compositeInto follows the rounded clip: a pixel in a corner square
// measures its distance to the arc, so it lights like a pixel that close to
// a straight edge; with no corner the straight-edge distance stands.
struct GlowCornerTests : juce::UnitTest {
  GlowCornerTests() : juce::UnitTest("Glow corners", "ui") {}

  static int red(const juce::Image& image, int x, int y) { return image.getPixelAt(x, y).getRed(); }

  void runTest() override {
    const Glow glow{juce::Colours::red, 8.0f, 0.75f};
    auto composite = [&](float corner) {
      juce::Image image(juce::Image::ARGB, 64, 64, true);
      image.clear(image.getBounds(), juce::Colours::black);
      glow.compositeInto(image, 1.0f, corner);
      return image;
    };

    beginTest("a square glow measures to the straight edges");
    const auto square = composite(0.0f);
    expect(red(square, 0, 32) > red(square, 2, 32) && red(square, 2, 32) > red(square, 6, 32), "fades inward");
    expectEquals(red(square, 6, 6), red(square, 6, 32));  // the corner is no closer than the edges
    expectEquals(red(square, 32, 32), 0);

    beginTest("a rounded glow hugs the arc");
    // Radius 16: (6, 6) is 6 px from either straight edge but only ~2.6 px
    // inside the arc, so it lights like the 2 px band.
    const auto rounded = composite(16.0f);
    expectEquals(red(rounded, 6, 6), red(rounded, 2, 32));
    expect(red(rounded, 6, 6) > red(square, 6, 6));
    // The straight runs and the interior match the square glow.
    expectEquals(red(rounded, 6, 32), red(square, 6, 32));
    expectEquals(red(rounded, 32, 6), red(square, 32, 6));
    expectEquals(red(rounded, 32, 32), 0);
    // The other three corners mirror.
    expectEquals(red(rounded, 57, 6), red(rounded, 6, 6));
    expectEquals(red(rounded, 6, 57), red(rounded, 6, 6));
    expectEquals(red(rounded, 57, 57), red(rounded, 6, 6));
    // Past the arc's reach the corner square is untouched: (14, 14) is
    // ~13.9 px inside the arc, beyond the 8 px blur.
    expectEquals(red(rounded, 14, 14), 0);
  }
};

// The CycleToggle selected-cell highlight (spec spc-1796670375151-72365):
// the selected label rides the toggle on-state chrome -- a brand-yellow fill
// (theme::kBrandYellow, the yellow ChromeTextButton/SegmentedText armed paint
// uses) with the dark theme::kBlack foreground -- while unselected cells keep
// their MUTED text on the bare track. Every cell renders at the SAME
// uniform width (the widest label + padding, spec
// spc-1796672335546-18002), so the highlight box never changes size as the
// selection cycles.
struct CycleTogglePaintTests : juce::UnitTest {
  CycleTogglePaintTests() : juce::UnitTest("CycleToggle paint", "ui") {}

  void runTest() override {
    beginTest("every cell in the strip renders at the same uniform width");
    // "Dark" is the widest label, so every cell (Mid / Brt included) must
    // match its box width: preferredWidth() == n * cellWidth() and the
    // per-cell width equals the widest label's mono width + both paddings.
    CycleToggle uniform({"Dark", "Mid", "Brt"}, 12, 4);
    const auto ufont = Fonts::mono(12);
    const float uWidest = static_cast<float>(juce::roundToInt(Fonts::width(ufont, "Dark"))) + 2 * 4;
    expectEquals(uniform.cellWidth(), uWidest, "cellWidth() must be the widest label + 2 * cellPadX");
    expectEquals(uniform.preferredWidth(), juce::roundToInt(3 * uWidest),
                 "preferredWidth() must be n uniform cells wide");

    beginTest("the selected cell paints the toggle yellow with dark text, the rest stay muted");
    CycleToggle cycle({"Dark", "Mid", "Brt"}, 12, 4);
    cycle.setSelected(1);
    juce::Image image(juce::Image::ARGB, cycle.getWidth(), cycle.getHeight(), true);
    image.clear(image.getBounds(), theme::kSurface);
    juce::Graphics g(image);
    cycle.paintEntireComponent(g, false);

    // Cell x-offsets: every cell sits at the UNIFORM width -- the
    // cellWidth()/preferredWidth() contract -- so "Dark"'s box is the same
    // size as "Mid"'s and "Brt"'s.
    const float cellW = cycle.cellWidth();
    const float xDark = 0.0f;
    const float xMid = cellW;
    const float xBright = 2 * cellW;

    // Probe points inside each cell but clear of the centred 12 px glyphs:
    // 2 px past the cell's left edge (inside the 4 px padding, outside the
    // rounded corner) near the bottom of the 26 px strip.
    const auto probe = [&](float cellX) {
      return image.getPixelAt(juce::roundToInt(cellX) + 2, cycle.getHeight() - 3);
    };
    const auto isYellow = [](const juce::Colour& c) {
      return c.getRed() > 0.95f && c.getGreen() > 0.95f && c.getBlue() < 0.05f;
    };

    expect(isYellow(probe(xMid)), "the selected cell must carry the toggle's brand-yellow fill, got " + probe(xMid).toString());
    expect(!isYellow(probe(xDark)), "an unselected cell stays on the bare track (no yellow fill)");
    expect(!isYellow(probe(xBright)), "the third cell is unselected too");

    // The selected label paints in the dark toggle foreground: scan its cell
    // for exact-black glyph pixels (the MUTED labels are translucent white).
    int blackPx = 0;
    for (int y = cycle.getHeight() / 2 - 5; y <= cycle.getHeight() / 2 + 5; ++y)
      for (int x = juce::roundToInt(xMid) + 1; x < juce::roundToInt(xMid + cellW) - 1; ++x)
        if (image.getPixelAt(x, y) == theme::kBlack) ++blackPx;
    expect(blackPx > 0, "the selected label must paint in the dark toggle foreground");
  }
};

// Drag-reordering a preset in the browser, through the peer. The drop
// rebuilds the row list (destroying the dragged Row) and then asks the store
// to move the preset: the move must carry the real id, not whatever is left
// in the freed row, and the browser must end up showing the store's order.
struct PresetReorderTests : juce::UnitTest {
  PresetReorderTests() : juce::UnitTest("Preset reorder", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  struct Pointer {
    juce::ComponentPeer& peer;
    juce::int64 time = juce::Time::currentTimeMillis();
    void at(juce::Point<float> pos, bool down) {
      peer.handleMouseEvent(juce::MouseInputSource::InputSourceType::mouse, pos,
                            down ? juce::ModifierKeys::leftButtonModifier : juce::ModifierKeys(), 0.0f, 0.0f, ++time);
      pump(10);
    }
  };

  // The browser row showing `name`, or null.
  static juce::Component* rowNamed(juce::Component& root, const juce::String& name) {
    auto* label = drive::find(root, [&](juce::Component& c) {
      auto* b = dynamic_cast<Clickable*>(&c);
      return b != nullptr && c.isShowing() && b->accessibleName() == name && c.getHelpText().isEmpty();
    });
    return label != nullptr ? label->getParentComponent() : nullptr;
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("chrome-preset-browse");  // two user presets, three factory
    if (scenario == nullptr) {
      expect(false, "chrome-preset-browse scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("preset reorder", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    showTestWindow(window);
    pump(400);
    auto* peer = host.getPeer();
    expect(peer != nullptr);
    if (peer == nullptr) return;
    auto& root = host.pluginRoot();

    beginTest("open the browser in reorder mode");
    drive::clickByHelp(root, "Presets:");
    pump(300);
    drive::clickByHelp(root, "Reorder:");
    pump(100);
    auto* first = rowNamed(root, "My Lead Tone");
    auto* second = rowNamed(root, "Church Sunday");
    auto* grip = first != nullptr ? drive::find(*first, [](juce::Component& c) {
      return c.getHelpText().startsWith("Drag:");
    }) : nullptr;
    expect(first != nullptr && second != nullptr && grip != nullptr);
    if (first == nullptr || second == nullptr || grip == nullptr) return;
    expect(first->getY() < second->getY());
    auto idOf = [&](const juce::String& name) {
      for (const auto& p : *backend.getPresetList()["presets"].getArray())
        if (p["name"].toString() == name) return p["id"].toString();
      return juce::String();
    };
    const auto firstId = idOf("My Lead Tone");
    expect(firstId.isNotEmpty());

    beginTest("dragging the first user preset below the second moves it by +1");
    Pointer pointer{*peer};
    const auto start = peer->getComponent().getLocalPoint(grip, grip->getLocalBounds().getCentre().toFloat());
    const float rowHeight = static_cast<float>(first->getHeight());
    pointer.at(start, true);
    for (int i = 1; i <= 6; ++i) pointer.at(start.translated(0, rowHeight * 1.5f * static_cast<float>(i) / 6), true);
    pointer.at(start.translated(0, rowHeight * 1.5f), false);
    pump(100);
    const auto& moves = backend.presetMoves();
    expectEquals(static_cast<int>(moves.size()), 1);
    if (!moves.empty()) {
      expectEquals(moves.back().id, firstId);
      expectEquals(moves.back().delta, 1);
    }

    beginTest("the browser shows the store's new order");
    first = rowNamed(root, "My Lead Tone");
    second = rowNamed(root, "Church Sunday");
    expect(first != nullptr && second != nullptr);
    if (first != nullptr && second != nullptr) expect(second->getY() < first->getY());
    // User section swapped; the factory section follows it untouched.
    const auto list = backend.getPresetList()["presets"];
    expectEquals(list[0]["name"].toString(), juce::String("Church Sunday"));
    expectEquals(list[1]["name"].toString(), juce::String("My Lead Tone"));
    expectEquals(list[2]["name"].toString(), juce::String("Crunch Rhythm"));
    window.setVisible(false);
  }
};

// Dragging a gallery tile across the stereo seam, through the peer. The tile
// under the pointer is the component JUCE delivers the drag to, and the live
// cross-lane reflow rebuilds both lanes: it must carry that tile over rather
// than destroy it, or the events stop and the ghost freezes where it
// crossed. The drop is one moveBlockToChain and the gallery ends up showing
// the store's new lanes.
struct ChainCrossLaneDragTests : juce::UnitTest {
  ChainCrossLaneDragTests() : juce::UnitTest("Chain cross-lane drag", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  struct Pointer {
    juce::ComponentPeer& peer;
    juce::int64 time = juce::Time::currentTimeMillis();
    void at(juce::Point<float> pos, bool down) {
      peer.handleMouseEvent(juce::MouseInputSource::InputSourceType::mouse, pos,
                            down ? juce::ModifierKeys::leftButtonModifier : juce::ModifierKeys(), 0.0f, 0.0f, ++time);
      pump(10);
    }
  };

  static GalleryTile* tile(juce::Component& root, const std::string& blockId) {
    return dynamic_cast<GalleryTile*>(drive::find(root, [&](juce::Component& c) {
      auto* t = dynamic_cast<GalleryTile*>(&c);
      return t != nullptr && t->blockId() == blockId;
    }));
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-stereo");  // L: l1 l2 ins / R: r1 r2 ins
    if (scenario == nullptr) {
      expect(false, "main-stereo scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("cross-lane drag", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    showTestWindow(window);
    pump(400);
    auto* peer = host.getPeer();
    expect(peer != nullptr);
    if (peer == nullptr) return;
    auto& root = host.pluginRoot();

    auto* l1 = tile(root, "blk-l1");
    auto* r1 = tile(root, "blk-r1");
    expect(l1 != nullptr && r1 != nullptr);
    if (l1 == nullptr || r1 == nullptr) return;
    auto* leftLane = l1->getParentComponent();
    auto* rightLane = r1->getParentComponent();
    expect(leftLane != nullptr && rightLane != nullptr && leftLane != rightLane);
    const int overlayIdle = root.overlayLayer().getNumChildComponents();
    juce::Component::SafePointer<GalleryTile> dragged(l1);

    beginTest("the dragged tile survives the crossing and keeps the gesture");
    Pointer pointer{*peer};
    const auto& top = peer->getComponent();
    const auto start = top.getLocalPoint(l1, l1->getLocalBounds().getCentre().toFloat());
    // Land one slot past r1 (the lane has parted to make room there).
    const auto end = top.getLocalPoint(r1, r1->getLocalBounds().getCentre().toFloat()
                                               .translated(r1->getWidth() + gallery::kTileGap, 0.0f));
    pointer.at(start, true);
    constexpr int kSteps = 12;
    for (int i = 1; i <= kSteps; ++i) {
      pointer.at(start + (end - start) * (static_cast<float>(i) / kSteps), true);
      expect(dragged != nullptr, "the tile was destroyed mid-drag at step " + juce::String(i));
      if (dragged == nullptr) break;
    }
    if (dragged != nullptr) {
      expect(dragged->getParentComponent() == rightLane, "the tile changed lanes with its slot");
      expectEquals(root.overlayLayer().getNumChildComponents(), overlayIdle + 1);  // the ghost
    }

    beginTest("the drop is one move to the other lane");
    pointer.at(end, false);
    pump(100);
    const auto& moves = backend.chainMoves();
    expectEquals(static_cast<int>(moves.size()), 1);
    if (!moves.empty()) {
      expectEquals(juce::String(moves.back().id), juce::String("blk-l1"));
      expectEquals(moves.back().side, juce::String("right"));
      expectEquals(moves.back().index, 1);
    }
    expectEquals(root.overlayLayer().getNumChildComponents(), overlayIdle);  // ghost gone

    beginTest("the gallery shows the store's new lanes");
    const auto& state = root.services().chain.state();
    // Each chain keeps its baseline of free slots, as the processor shapes them.
    expectEquals(static_cast<int>(state.chain.size()), 5);
    expect(!state.chain.empty() && state.chain.front().blockId == "blk-l2");
    expect(state.chainRight.has_value() && state.chainRight->size() == 5
           && (*state.chainRight)[1].blockId == "blk-l1");
    auto* moved = tile(root, "blk-l1");
    expect(moved != nullptr);
    if (moved != nullptr) {
      expect(moved->getParentComponent() == rightLane && moved->isShowing());
      expect(juce::exactlyEqual(moved->getAlpha(), 1.0f), "not left dimmed as travelling");
      expect(moved->getX() > r1->getX(), "sits after r1");
      expect(tile(root, "blk-l2") != nullptr && tile(root, "blk-l2")->getX() == 0, "left lane closed the gap");
    }
    window.setVisible(false);
  }
};

// The block card's LITE / FULL toggle, clicked through the peer with the
// per-block size setting on. The store refreshes synchronously inside the
// click, so the card re-syncs while the toggle's own click is still on the
// stack: the toggle must survive its own press.
struct BlockSizeToggleTests : juce::UnitTest {
  BlockSizeToggleTests() : juce::UnitTest("Block size toggle", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  static Clickable* cell(juce::Component& root, const juce::String& label) {
    return dynamic_cast<Clickable*>(drive::find(root, [&](juce::Component& c) {
      auto* b = dynamic_cast<Clickable*>(&c);
      return b != nullptr && b->accessibleName() == label && c.isShowing()
             && c.findParentComponentOfClass<SegmentedText>() != nullptr;
    }));
  }

  static void click(juce::ComponentPeer& peer, juce::Component& target) {
    const auto pos = peer.getComponent().getLocalPoint(&target, target.getLocalBounds().getCentre().toFloat());
    const auto now = juce::Time::currentTimeMillis();
    using Type = juce::MouseInputSource::InputSourceType;
    peer.handleMouseEvent(Type::mouse, pos, juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, now);
    peer.handleMouseEvent(Type::mouse, pos, juce::ModifierKeys(), 0.0f, 0.0f, now + 1);
    pump(30);
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-detail");
    if (scenario == nullptr) {
      expect(false, "main-detail scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("block size", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    showTestWindow(window);
    pump(400);
    auto* peer = host.getPeer();
    auto& root = host.pluginRoot();
    expect(peer != nullptr);
    if (peer == nullptr) return;
    auto slimSize = [&] {  // the block the detail card shows
      for (const auto& item : root.services().chain.state().chain)
        if (item.blockId == "blk-2") return item.params.slimSize;
      return -1.0;
    };

    beginTest("the toggle appears with the per-block setting");
    expect(cell(root, "FULL") == nullptr);
    root.services().prefs.setBool(UiPrefs::kShowBlockSizeControl, true);
    pump(30);
    auto* full = cell(root, "FULL");
    auto* lite = cell(root, "LITE");
    expect(full != nullptr && lite != nullptr);
    if (full == nullptr || lite == nullptr) return;
    juce::Component::SafePointer<SegmentedText> toggle(full->findParentComponentOfClass<SegmentedText>());
    expect(toggle->isOn(0) && !toggle->isOn(1));

    beginTest("a click on FULL selects it, reaches the backend and keeps the toggle alive");
    click(*peer, *full);
    expect(isSlimSizeFull(slimSize()));
    expect(toggle != nullptr);  // the click handler's owner was not rebuilt under it
    if (toggle == nullptr) return;
    expect(!toggle->isOn(0) && toggle->isOn(1));

    beginTest("and back to LITE");
    click(*peer, *lite);
    expect(!isSlimSizeFull(slimSize()));
    expect(toggle != nullptr);
    if (toggle == nullptr) return;
    expect(toggle->isOn(0) && !toggle->isOn(1));
    window.setVisible(false);
  }
};

// The block card's "=" button shows when the card opens with Per-Block
// Normalization on, and follows the setting while open (issue #269).
struct BlockNormalizeControlTests : juce::UnitTest {
  BlockNormalizeControlTests() : juce::UnitTest("Block normalize control", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  static Clickable* named(juce::Component& root, const juce::String& name) {
    return dynamic_cast<Clickable*>(drive::find(root, [&](juce::Component& c) {
      auto* b = dynamic_cast<Clickable*>(&c);
      return b != nullptr && b->accessibleName() == name && c.isShowing()
             && c.findParentComponentOfClass<BlockCard>() != nullptr;
    }));
  }
  static Clickable* button(juce::Component& root) { return named(root, "Normalize"); }

  // The scenario with the setting already saved.
  static Scenario withSetting(const Scenario& base, bool on) {
    Scenario copy{base.id, base.data.clone(), base.hasDrive};
    auto* storage = new juce::DynamicObject();
    storage->setProperty(UiPrefs::kShowBlockNormalizeControl, on ? "true" : "false");
    copy.data.getDynamicObject()->setProperty("localStorage", juce::var(storage));
    return copy;
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* detail = fixtures.find("main-detail");
    if (detail == nullptr) {
      expect(false, "main-detail scenario missing");
      return;
    }

    beginTest("a card opened with the setting on shows the button, beside the Out knob");
    {
      MockBackend backend(detail->data);
      juce::DocumentWindow window("block normalize", juce::Colours::black, 0);
      ScaledHost host(backend, withSetting(*detail, true), fixtures.root);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      pump(400);
      auto& root = host.pluginRoot();
      auto* card = dynamic_cast<BlockCard*>(
          drive::find(root, [](juce::Component& c) { return dynamic_cast<BlockCard*>(&c) != nullptr; }));
      expect(card != nullptr);
      if (card == nullptr) return;
      auto* normalize = button(root);
      expect(normalize != nullptr);
      if (normalize != nullptr) {
        // Laid out in the card's bottom-right corner.
        const auto inCard = card->getLocalArea(normalize, normalize->getLocalBounds());
        expect(!inCard.isEmpty() && card->getLocalBounds().contains(inCard));
        expect(inCard.getCentreX() > card->getWidth() / 2 && inCard.getCentreY() > card->getHeight() / 2);
      }

      beginTest("the button follows the setting while the card is open");
      root.services().prefs.setBool(UiPrefs::kShowBlockNormalizeControl, false);
      pump(30);
      expect(button(root) == nullptr);
      root.services().prefs.setBool(UiPrefs::kShowBlockNormalizeControl, true);
      pump(30);
      expect(button(root) != nullptr);

      beginTest("the EQ view hides it and the tone view brings it back");
      auto* eq = named(root, "EQ");
      expect(eq != nullptr);
      if (eq == nullptr) return;
      drive::click(root, *eq);
      pump(30);
      expect(button(root) == nullptr);
      // A setting change must not show it over the EQ.
      root.services().prefs.setBool(UiPrefs::kShowBlockNormalizeControl, false);
      root.services().prefs.setBool(UiPrefs::kShowBlockNormalizeControl, true);
      pump(30);
      expect(button(root) == nullptr);
      drive::click(root, *eq);
      pump(30);
      expect(button(root) != nullptr);
      window.setVisible(false);
    }

    beginTest("a card opened with the setting off has no button");
    {
      MockBackend backend(detail->data);
      juce::DocumentWindow window("block normalize", juce::Colours::black, 0);
      ScaledHost host(backend, withSetting(*detail, false), fixtures.root);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      pump(400);
      auto& root = host.pluginRoot();
      expect(named(root, "EQ") != nullptr);  // the card is up
      expect(button(root) == nullptr);
      window.setVisible(false);
    }
  }
};

// An IR block's card shows whether the IR runs stereo or mono, and why. The
// glyph is a button only where the choice is the user's, and the output
// meter splits while an IR runs stereo (issue #122).
struct IrImageTests : juce::UnitTest {
  IrImageTests() : juce::UnitTest("IR stereo indicator", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  static Clickable* button(juce::Component& root) {
    return dynamic_cast<Clickable*>(drive::find(root, [](juce::Component& c) {
      const auto help = c.getHelpText();
      return dynamic_cast<Clickable*>(&c) != nullptr && c.isShowing() &&
             (help.startsWith("Stereo IR") || help.startsWith("Mono IR")) &&
             c.findParentComponentOfClass<BlockCard>() != nullptr;
    }));
  }

  static bool meterSplit(juce::Component& root) {
    auto* out = dynamic_cast<DbMeter*>(
        drive::find(root, [](juce::Component& c) { return c.getName() == "output meter"; }));
    return out != nullptr && out->stereo();
  }

  // The ids of the Out meter columns the card shows, left to right.
  static juce::String outColumns(juce::Component& root) {
    juce::StringArray ids;
    drive::find(root, [&](juce::Component& c) {
      auto* m = dynamic_cast<LiveDotMeter*>(&c);
      if (m != nullptr && c.isShowing() && m->id().contains(":out")) ids.add(m->id());
      return false;
    });
    ids.sort(false);
    return ids.joinIntoString("|");
  }

  // What the processor would report for the scenario's IR block (blk-3).
  static void report(juce::var chain, const char* image) {
    for (auto& block : *chain["chain"].getArray())
      if (block["blockId"].toString() == "blk-3") block.getDynamicObject()->setProperty("irImage", image);
    chain.getDynamicObject()->setProperty("stereoIrActive", juce::String(image) == "stereo");
  }

  static juce::String reported(MockBackend& backend) {
    for (const auto& block : *backend.getChainState(-1)["chain"].getArray())
      if (block["blockId"].toString() == "blk-3") return block["irImage"].toString();
    return {};
  }

  // main-detail with the card open on `blockId` and the IR reporting `image`.
  static Scenario opened(const Scenario& base, const char* blockId, const char* image) {
    Scenario copy{base.id, base.data.clone(), base.hasDrive};
    copy.data["sessionStorage"].getDynamicObject()->setProperty("t3k.detailBlockId", blockId);
    report(copy.data["chain"], image);
    return copy;
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* detail = fixtures.find("main-detail");
    if (detail == nullptr) {
      expect(false, "main-detail scenario missing");
      return;
    }

    {
      const auto scenario = opened(*detail, "blk-3", "stereo");
      MockBackend backend(scenario.data);
      juce::DocumentWindow window("ir stereo", juce::Colours::black, 0);
      ScaledHost host(backend, scenario, fixtures.root);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      pump(400);
      auto& root = host.pluginRoot();

      beginTest("a stereo IR shows a lit button and splits the output meter");
      auto* stereo = button(root);
      expect(stereo != nullptr);
      if (stereo == nullptr) return;
      expectEquals(stereo->getHelpText(), help::text(help::Key::irStereo));
      expect(stereo->isEnabled());
      expect(meterSplit(root));
      expectEquals(outColumns(root), juce::String("block:blk-3:out:l|block:blk-3:out:r"));

      beginTest("a click picks mono, and the meters go back to one column");
      drive::click(root, *stereo);
      pump(30);
      expectEquals(reported(backend), juce::String("mono-user"));
      expectEquals(stereo->getHelpText(), help::text(help::Key::irMonoUser));
      expect(stereo->isEnabled());
      expect(!meterSplit(root));
      expectEquals(outColumns(root), juce::String("block:blk-3:out"));

      beginTest("a second click brings stereo back");
      drive::click(root, *stereo);
      pump(30);
      expectEquals(reported(backend), juce::String("stereo"));
      expectEquals(stereo->getHelpText(), help::text(help::Key::irStereo));
      expect(meterSplit(root));
      expectEquals(outColumns(root), juce::String("block:blk-3:out:l|block:blk-3:out:r"));

      beginTest("Spread on: the IR reads mono, names Spread, and has no choice to make");
      auto* spread = root.services().backend.parameter("spreadEnabled");
      spread->setValueNotifyingHost(1.0f);
      pump(30);
      expectEquals(stereo->getHelpText(), help::text(help::Key::irMonoSpread));
      expect(!stereo->isEnabled());
      expectEquals(outColumns(root), juce::String("block:blk-3:out"));
      drive::click(root, *stereo);
      pump(30);
      expectEquals(reported(backend), juce::String("stereo"));
      spread->setValueNotifyingHost(0.0f);
      pump(30);
      expectEquals(stereo->getHelpText(), help::text(help::Key::irStereo));
      expect(stereo->isEnabled());

      beginTest("a mono reason from the chain or the rig is display only");
      const std::pair<const char*, help::Key> reasons[] = {
          {"mono-file", help::Key::irMonoFile},
          {"mono-nam-after", help::Key::irMonoNamAfter},
          {"mono-stereo-chains", help::Key::irMonoStereoChains},
          {"mono-dual-mono", help::Key::irMonoDualMono},
          {"mono-output", help::Key::irMonoOutput},
      };
      for (const auto& [image, key] : reasons) {
        auto chain = backend.getChainState(-1);
        report(chain, image);
        backend.setChain(chain);
        // The store sees the chain on a clock tick, which a slow runner can hold past a fixed pump.
        LiveScenario::until([&] { return stereo->getHelpText() == help::text(key); });
        expectEquals(stereo->getHelpText(), help::text(key), image);
        expect(!stereo->isEnabled(), image);
        drive::click(root, *stereo);
        pump(30);
        expectEquals(reported(backend), juce::String(image));
        expect(!meterSplit(root), image);
      }
      window.setVisible(false);
    }

    beginTest("a block's output level parses per channel, or as one value for both");
    {
      const auto levels = MeterLevels::parse(juce::JSON::parse(
          R"({"blocks": {"a": {"in": -20, "out": -6, "outLR": [-6, -12]}, "b": {"in": -20, "out": -9}}})"));
      expectEquals(static_cast<int>(levels.blocks.size()), 2);
      if (levels.blocks.size() != 2) return;
      expectEquals(levels.blocks[0].outLR[0], -6.0f);
      expectEquals(levels.blocks[0].outLR[1], -12.0f);
      expectEquals(levels.blocks[1].outLR[0], -9.0f);
      expectEquals(levels.blocks[1].outLR[1], -9.0f);
    }

    beginTest("a NAM block has no stereo/mono button");
    {
      const auto scenario = opened(*detail, "blk-2", "stereo");
      MockBackend backend(scenario.data);
      juce::DocumentWindow window("ir stereo", juce::Colours::black, 0);
      ScaledHost host(backend, scenario, fixtures.root);
      window.setContentNonOwned(&host, true);
      window.setVisible(true);
      pump(400);
      auto& root = host.pluginRoot();
      expect(drive::find(root, [](juce::Component& c) { return dynamic_cast<BlockCard*>(&c) != nullptr; }) != nullptr);
      expect(button(root) == nullptr);
      window.setVisible(false);
    }
  }
};

// Committing a typed CC number swaps the listening row for a mapping row of
// the same height. The form host only re-flows on a height change, so the
// card has to place its new rows itself or they sit at 0×0 and the card
// paints as an empty box until Settings is reopened (issue #220).
struct MidiMapCommitTests : juce::UnitTest {
  MidiMapCommitTests() : juce::UnitTest("MIDI mapping commit", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  static juce::Component* named(juce::Component& root, const juce::String& name) {
    return drive::find(root, [&](juce::Component& c) { return c.getName() == name && c.isShowing(); });
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("settings-midi-empty");
    if (scenario == nullptr) {
      expect(false, "settings-midi-empty scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("midi commit", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    window.setVisible(true);
    pump(400);
    auto& root = host.pluginRoot();
    drive::openSettings(root);
    drive::scrollSettingsTo(root, "MIDI Mapping");
    pump(100);

    beginTest("choosing a control arms a listening row with a CC field");
    expect(named(root, "CC number") == nullptr);
    root.services().midiMap.startLearn("outputLevel");
    pump(50);
    juce::Component::SafePointer<juce::Component> cc(named(root, "CC number"));
    expect(cc != nullptr);
    if (cc == nullptr) return;
    expect(!cc->getParentComponent()->getBounds().isEmpty());

    beginTest("Return commits once the key event has unwound, not under the field's own callback");
    drive::submit(root, "CC #", "15");
    const auto& state = root.services().midiMap.state();
    expect(cc != nullptr, "the CC field was destroyed inside its Return handler");
    expect(state && state->learnTargetId == "outputLevel");  // still armed until the deferred commit
    pump(50);
    expect(cc == nullptr);
    expect(state && state->learnTargetId.isEmpty());
    const auto* mapping = state ? state->mappingFor("outputLevel") : nullptr;
    expect(mapping != nullptr && mapping->number == 15);

    beginTest("the mapping row shows in place");
    expect(named(root, "CC number") == nullptr);
    juce::Component::SafePointer<juce::Component> remove(named(root, "Remove"));
    expect(remove != nullptr, "no mapping row after commit");
    if (remove == nullptr) return;
    // The row was placed inside the card, not left at 0×0.
    auto* row = remove->getParentComponent();
    expect(row != nullptr && !row->getBounds().isEmpty(), "mapping row has no bounds");
    expect(row != nullptr && row->getBounds().contains(remove->getBounds()));
    expect(row != nullptr && row->getWidth() == row->getParentComponent()->getWidth() - 2);

    beginTest("Remove outlives its own click, then the list empties");
    auto* removeButton = dynamic_cast<juce::Button*>(remove.getComponent());
    expect(removeButton != nullptr && removeButton->onClick != nullptr);
    if (removeButton == nullptr || removeButton->onClick == nullptr) return;
    removeButton->onClick();  // the handler itself; triggerClick() and drive::click() both pump
    expect(remove != nullptr, "the Remove button was destroyed inside its click handler");
    expect(state && !state->mappings.empty());  // the change waits for the click to unwind
    pump(50);
    expect(remove == nullptr);
    expect(state && state->mappings.empty());
    expect(named(root, "Remove") == nullptr);
    window.setVisible(false);
  }
};

// The tuner's speaker toggle: each click flips the backend mute and swaps the
// button's name (its accessible title), and the choice is saved, so the
// tuner reopens the way it was left.
struct TunerMuteTests : juce::UnitTest {
  TunerMuteTests() : juce::UnitTest("Tuner mute", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  static juce::Button* named(juce::Component& root, const juce::String& name) {
    return dynamic_cast<juce::Button*>(
        drive::find(root, [&](juce::Component& c) { return c.getName() == name && c.isShowing(); }));
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-stereo");
    if (scenario == nullptr) {
      expect(false, "main-stereo scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("tuner mute", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    window.setVisible(true);
    pump(400);
    auto& root = host.pluginRoot();
    root.setTunerShown(true);
    pump(100);

    beginTest("the tuner opens unmuted");
    auto* mute = named(root, "Mute output");
    expect(mute != nullptr, "no mute toggle on the tuner");
    if (mute == nullptr) return;
    expect(!backend.tunerMuted());

    beginTest("a click mutes, and the toggle offers to unmute");
    mute->onClick();
    expect(backend.tunerMuted());
    expect(named(root, "Mute output") == nullptr);
    expect(named(root, "Unmute output") == mute);

    beginTest("a second click unmutes");
    mute->onClick();
    expect(!backend.tunerMuted());
    expect(named(root, "Mute output") == mute);

    beginTest("closing a muted tuner brings the output back");
    mute->onClick();
    root.setTunerShown(false);
    pump(50);
    expect(!backend.tunerMuted());

    beginTest("a reopened tuner is still muted");
    root.setTunerShown(true);
    pump(100);
    expect(backend.tunerMuted());
    auto* unmute = named(root, "Unmute output");
    expect(unmute != nullptr);
    if (unmute == nullptr) return;

    beginTest("unmuting is kept the same way");
    unmute->onClick();
    root.setTunerShown(false);
    pump(50);
    root.setTunerShown(true);
    pump(100);
    expect(!backend.tunerMuted());
    expect(named(root, "Mute output") != nullptr);
    window.setVisible(false);

    beginTest("a new editor opens the tuner muted too");
    Scenario saved{scenario->id, scenario->data.clone(), scenario->hasDrive};
    auto* storage = new juce::DynamicObject();
    storage->setProperty(UiPrefs::kTunerMuted, "true");
    saved.data.getDynamicObject()->setProperty("localStorage", juce::var(storage));
    MockBackend nextBackend(saved.data);
    ScaledHost nextHost(nextBackend, saved, fixtures.root);
    nextHost.pluginRoot().setTunerShown(true);
    pump(100);
    expect(nextBackend.tunerMuted());
  }
};

// The preset browser's "PC n" label gets a box at least as wide as its text;
// a narrower one draws as "PC..." (issue #257).
struct PresetPcLabelTests : juce::UnitTest {
  PresetPcLabelTests() : juce::UnitTest("Preset PC label", "ui") {}

  void runTest() override {
    beginTest("every program number fits its label");
    for (int pc = 0; pc < 128; ++pc) {
      const auto text = Fonts::width(Fonts::mono(PresetBar::kPcLabelPx), "PC " + juce::String(pc));
      expect(static_cast<float>(PresetBar::pcLabelWidth(pc)) >= text, "PC " + juce::String(pc));
    }
  }
};

// A MIDI control mapped to the tuner opens and closes the tuner screen, and
// leaves Settings to show it.
struct TunerMidiToggleTests : juce::UnitTest {
  TunerMidiToggleTests() : juce::UnitTest("Tuner MIDI toggle", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-mono");
    if (scenario == nullptr) {
      expect(false, "main-mono scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    ScaledHost host(backend, *scenario, fixtures.root);
    pump(100);
    auto& root = host.pluginRoot();

    beginTest("the tuner is a mappable toggle");
    const auto* target = midi::targetById("tuner");
    expect(target != nullptr && target->kind == midi::TargetKind::toggle);

    beginTest("each press opens or closes the tuner");
    expect(!root.tunerShown());
    backend.fireTunerToggle();
    expect(root.tunerShown());
    backend.fireTunerToggle();
    expect(!root.tunerShown());

    beginTest("opening it from Settings closes Settings");
    root.openSettings();
    pump(50);
    expect(root.settings() != nullptr);
    backend.fireTunerToggle();
    pump(50);
    expect(root.tunerShown());
    expect(root.settings() == nullptr);
  }
};

// A readout wider than its knob ("-100 dB" under the 36px gate, whose dim
// group is exactly the knob's width) shows whole: it floats in the overlay
// layer, past the column and the parents that clip the knob.
struct KnobReadoutTests : juce::UnitTest {
  KnobReadoutTests() : juce::UnitTest("Knob readout", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  static int whitePixels(const juce::Image& image, juce::Rectangle<int> area) {
    int n = 0;
    for (int y = area.getY(); y < area.getBottom(); ++y)
      for (int x = area.getX(); x < area.getRight(); ++x)
        if (image.getBounds().contains(x, y) && image.getPixelAt(x, y).getBrightness() > 0.85f)
          ++n;
    return n;
  }

  // The overlay child over the knob's column, if the readout is floating.
  static juce::Component* floatingReadout(PluginRoot& root, Knob& knob) {
    const auto column = root.getLocalArea(&knob, knob.getLocalBounds());
    for (auto* c : root.overlayLayer().getChildren())
      if (c->isVisible() && root.getLocalArea(c, c->getLocalBounds()).intersects(column))
        return c;
    return nullptr;
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-stereo");
    if (scenario == nullptr) {
      expect(false, "main-stereo scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("knob readout", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    showTestWindow(window);
    pump(400);
    auto* peer = host.getPeer();
    auto& root = host.pluginRoot();
    expect(peer != nullptr);
    if (peer == nullptr) return;
    auto* knob = dynamic_cast<Knob*>(drive::find(root, [](juce::Component& c) {
      return dynamic_cast<Knob*>(&c) != nullptr && c.getTitle() == "Gate" && c.isShowing();
    }));
    expect(knob != nullptr, "gate knob showing");
    if (knob == nullptr) return;

    // The strips either side of the column on the label row (host px), where
    // a readout that spills past the knob lands.
    const auto labelRow = host.getLocalArea(
        knob, knob->getLocalBounds().removeFromBottom(Knob::kLabelSlot + Knob::kEditorOverflow));
    const int reach = juce::roundToInt(labelRow.getHeight() * 1.5f);
    const auto sides = [&](const juce::Image& shot) {
      return whitePixels(shot, labelRow.withX(labelRow.getX() - reach).withWidth(reach))
             + whitePixels(shot, labelRow.withX(labelRow.getRight()).withWidth(reach));
    };
    const int idle = sides(host.createComponentSnapshot(host.getLocalBounds()));
    expect(floatingReadout(root, *knob) == nullptr);

    beginTest("a drag to the end of travel floats the readout past the column");
    auto time = juce::Time::currentTimeMillis();
    const auto at = [&](juce::Point<float> knobPos, bool down) {
      const auto pos = peer->getComponent().getLocalPoint(knob, knobPos);
      const auto mods = down ? juce::ModifierKeys::leftButtonModifier : juce::ModifierKeys();
      peer->handleMouseEvent(juce::MouseInputSource::InputSourceType::mouse, pos, mods, 0.0f, 0.0f,
                             ++time);
      pump(10);
    };
    const auto face = knob->faceBounds().getCentre().toFloat();
    at(face, true);
    for (int step = 1; step <= 20; ++step) at(face.translated(0.0f, 20.0f * step), true);
    pump(250);  // the readout swap is debounced on press
    expect(juce::exactlyEqual(knob->value(), 0.0f), "dragged to the minimum");
    auto* readout = floatingReadout(root, *knob);
    expect(readout != nullptr, "readout floats in the overlay");
    if (readout != nullptr) {
      const auto box = root.getLocalArea(readout, readout->getLocalBounds());
      const auto column = root.getLocalArea(knob, knob->getLocalBounds());
      expect(box.getWidth() > column.getWidth() && box.getCentreX() == column.getCentreX());
    }
    expect(sides(host.createComponentSnapshot(host.getLocalBounds())) > idle,
           "text reaches past the knob");

    beginTest("the release lets it go");
    at(face.translated(0.0f, 400.0f), false);
    pump(400);  // past the hold
    expect(floatingReadout(root, *knob) == nullptr);
    expectEquals(sides(host.createComponentSnapshot(host.getLocalBounds())), idle);
    window.setVisible(false);
  }
};

// The faceplate's effects cluster: gate shows and pitch hides by
// default, the Effects view settings flip either, a powered effect shows
// regardless, and the plate re-spreads around whatever is showing.
struct FaceplateEffectsTests : juce::UnitTest {
  FaceplateEffectsTests() : juce::UnitTest("Faceplate effects", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  static Knob* knob(PluginRoot& root, const juce::String& title) {
    return dynamic_cast<Knob*>(drive::find(root, [&](juce::Component& c) {
      return dynamic_cast<Knob*>(&c) != nullptr && c.getTitle() == title && c.isShowing();
    }));
  }

  // The Bass knob's left edge in root coordinates: where the tone stack landed.
  static int toneX(PluginRoot& root) {
    auto* bass = knob(root, "Bass");
    return bass == nullptr ? -1 : root.getLocalArea(bass, bass->getLocalBounds()).getX();
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* scenario = fixtures.find("main-mono");
    if (scenario == nullptr) {
      expect(false, "main-mono scenario missing");
      return;
    }
    MockBackend backend(scenario->data);
    juce::DocumentWindow window("faceplate effects", juce::Colours::black, 0);
    ScaledHost host(backend, *scenario, fixtures.root);
    window.setContentNonOwned(&host, true);
    showTestWindow(window);
    pump(400);
    auto& root = host.pluginRoot();
    auto& prefs = root.services().prefs;
    auto power = [&](const char* id, bool on) {
      if (auto* p = root.services().backend.parameter(id)) p->setValueNotifyingHost(on ? 1.0f : 0.0f);
      pump(30);
    };

    beginTest("gate shows and pitch hides by default");
    expect(knob(root, "Gate") != nullptr);
    expect(knob(root, "Pitch") == nullptr);
    const int gateOnly = toneX(root);

    beginTest("the Pitch Shift view setting brings its group out and the plate re-spreads");
    prefs.setBool(UiPrefs::kShowPitchControl, true);
    pump(30);
    auto* pitch = knob(root, "Pitch");
    auto* gate = knob(root, "Gate");
    expect(pitch != nullptr && gate != nullptr);
    const int both = toneX(root);
    expect(both > gateOnly, "the tone stack moves over for the wider cluster");
    if (pitch != nullptr && gate != nullptr) {
      // Grouped: the pair sits closer together than the cluster does to the
      // tone stack.
      const auto g = root.getLocalArea(gate, gate->getLocalBounds());
      const auto t = root.getLocalArea(pitch, pitch->getLocalBounds());
      const int between = t.getX() - g.getRight();
      expect(between > 0 && between < both - t.getRight(), "gate and pitch read as one cluster");
    }

    beginTest("off again hides it, unless the effect is powered");
    prefs.setBool(UiPrefs::kShowPitchControl, false);
    pump(30);
    expect(knob(root, "Pitch") == nullptr);
    power("pitchEnabled", true);
    expect(knob(root, "Pitch") != nullptr, "a powered effect shows regardless of the view setting");
    expectEquals(toneX(root), both);
    power("pitchEnabled", false);
    expect(knob(root, "Pitch") == nullptr, "switching it off lets the setting hide it again");
    expectEquals(toneX(root), gateOnly);

    beginTest("with no effects showing, four peers spread");
    prefs.setBool(UiPrefs::kShowGateControl, false);
    pump(30);
    expect(knob(root, "Gate") != nullptr, "the mock's gate is powered, so it stays");
    power("gateEnabled", false);
    expect(knob(root, "Gate") == nullptr);
    expect(toneX(root) < gateOnly, "the tone stack moves back toward the input");
    expect(knob(root, "Input") != nullptr && knob(root, "Output") != nullptr);

    beginTest("the settings restore the defaults");
    prefs.remove(UiPrefs::kShowGateControl);
    pump(30);
    expect(knob(root, "Gate") != nullptr);
    expectEquals(toneX(root), gateOnly);
    window.setVisible(false);
  }
};

// The input-mode menu and the chrome that follows Dual Mono: on a mono
// chain with a stereo source the menu offers Stereo SUM / Stereo Dual Mono / Left / Right,
// picking Dual Mono brings out Bal and Auto Balance, dims Spread with its own
// reason and splits the output meter; with stereo chains the row is gone and
// the stereo feed is labelled Stereo.
struct FaceplateDualMonoTests : juce::UnitTest {
  FaceplateDualMonoTests() : juce::UnitTest("Faceplate dual mono", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  static Knob* knob(PluginRoot& root, const juce::String& title) {
    return dynamic_cast<Knob*>(drive::find(root, [&](juce::Component& c) {
      return dynamic_cast<Knob*>(&c) != nullptr && c.getTitle() == title && c.isShowing();
    }));
  }

  static juce::Component* shownWithHelp(PluginRoot& root, const juce::String& prefix) {
    return drive::find(root, [&](juce::Component& c) {
      return c.isShowing() && c.getHelpText().startsWith(prefix);
    });
  }

  static DimGroup* spreadGroup(PluginRoot& root) {
    return dynamic_cast<DimGroup*>(drive::find(root, [](juce::Component& c) {
      return dynamic_cast<DimGroup*>(&c) != nullptr && c.getHelpText().startsWith("Spread");
    }));
  }

  static DbMeter* meter(PluginRoot& root, const char* name) {
    return dynamic_cast<DbMeter*>(
        drive::find(root, [name](juce::Component& c) { return c.getName() == name; }));
  }

  // The open popover's rows, top to bottom: the Clickables inside the one
  // showing Popover (the input-mode menu is the only popover these tests open).
  static std::vector<Clickable*> menuRowButtons(PluginRoot& root) {
    std::vector<Clickable*> rows;
    auto* menu = drive::find(root, [](juce::Component& c) {
      return dynamic_cast<Popover*>(&c) != nullptr && c.isShowing();
    });
    if (menu == nullptr) return rows;
    for (auto* child : menu->getChildren())
      if (auto* row = dynamic_cast<Clickable*>(child); row != nullptr && row->isShowing()) rows.push_back(row);
    std::sort(rows.begin(), rows.end(), [](Clickable* a, Clickable* b) { return a->getY() < b->getY(); });
    return rows;
  }

  static juce::StringArray menuRows(PluginRoot& root) {
    juce::StringArray labels;
    for (auto* r : menuRowButtons(root)) labels.add(r->getName());
    return labels;
  }

  // The row's help is the table entry for its key, whatever the copy says.
  void expectRowHelp(PluginRoot& root, const juce::String& label, help::Key key) {
    for (auto* r : menuRowButtons(root))
      if (r->getName() == label) {
        expectEquals(r->getHelpText(), help::text(key), "help for " + label);
        return;
      }
    expect(false, "no menu row named " + label);
  }

  void pick(PluginRoot& root, const juce::String& row) {
    drive::clickByHelp(root, "Input Mode:");
    pump(50);
    auto* target = drive::buttonNamed(root, row);
    expect(target != nullptr, "menu row present: " + row);
    if (target == nullptr) {
      drive::clickByHelp(root, "Input Mode:");
      pump(30);
      return;
    }
    drive::click(root, *target);
    pump(50);
  }

  void runTest() override {
    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    {
      const auto* scenario = fixtures.find("chrome-input-mode");  // mono chain, stereo source
      if (scenario == nullptr) {
        expect(false, "chrome-input-mode scenario missing");
        return;
      }
      MockBackend backend(scenario->data);
      juce::DocumentWindow window("faceplate dual mono", juce::Colours::black, 0);
      ScaledHost host(backend, *scenario, fixtures.root);
      window.setContentNonOwned(&host, true);
      showTestWindow(window);
      pump(400);
      auto& root = host.pluginRoot();

      beginTest("a mono chain on a stereo source offers Stereo SUM, Stereo Dual Mono, Left and Right");
      drive::clickByHelp(root, "Input Mode:");
      pump(50);
      expectEquals(menuRows(root).joinIntoString("|"),
                   juce::String("Stereo SUM (L+R)|Stereo Dual Mono (L&R)|Left|Right"));
      expectRowHelp(root, "Stereo SUM (L+R)", help::Key::inputModeSum);
      expectRowHelp(root, "Stereo Dual Mono (L&R)", help::Key::inputModeDualMono);
      drive::clickByHelp(root, "Input Mode:");  // toggles the menu closed
      pump(50);
      expect(knob(root, "Bal") == nullptr, "no balance to trim with one voice");
      expect(shownWithHelp(root, "Auto Balance") == nullptr);
      auto* spread = spreadGroup(root);
      expect(spread != nullptr && !spread->isOff(), "a stereo rig keeps Spread available");
      auto* out = meter(root, "output meter");
      expect(out != nullptr && !out->stereo(), "a mono chain without spread meters one channel");

      beginTest("Dual Mono brings out Bal and Auto Balance, dims Spread and splits the meter");
      pick(root, "Stereo Dual Mono (L&R)");
      expectEquals(backend.getChainState(-1)["inputMode"].toString(), juce::String("dual"));
      expect(static_cast<bool>(backend.getChainState(-1)["dualMonoActive"]));
      expect(knob(root, "Bal") != nullptr);
      expect(shownWithHelp(root, "Auto Balance") != nullptr);
      spread = spreadGroup(root);
      expect(spread != nullptr && spread->isOff());
      if (spread != nullptr)
        expect(spread->getHelpText().startsWith("Spread off in Dual Mono"), "the dim reason names Dual Mono");
      out = meter(root, "output meter");
      expect(out != nullptr && out->stereo(), "two real channels leave the chain");
      auto* in = meter(root, "input meter");
      expect(in != nullptr && in->stereo(), "both source channels are in play");

      beginTest("Left is one voice again");
      pick(root, "Left");
      expectEquals(backend.getChainState(-1)["inputMode"].toString(), juce::String("left"));
      expect(knob(root, "Bal") == nullptr);
      expect(shownWithHelp(root, "Auto Balance") == nullptr);
      spread = spreadGroup(root);
      expect(spread != nullptr && !spread->isOff());
      out = meter(root, "output meter");
      expect(out != nullptr && !out->stereo());
      in = meter(root, "input meter");
      expect(in != nullptr && !in->stereo(), "a one-channel feed meters one channel");

      beginTest("Stereo SUM (L+R) restores the default");
      pick(root, "Stereo SUM (L+R)");
      expectEquals(backend.getChainState(-1)["inputMode"].toString(), juce::String("stereo"));
      expect(!static_cast<bool>(backend.getChainState(-1)["dualMonoActive"]));
      in = meter(root, "input meter");
      expect(in != nullptr && in->stereo());
      window.setVisible(false);
    }

    {
      const auto* scenario = fixtures.find("main-stereo");  // stereo chains, stereo source
      if (scenario == nullptr) {
        expect(false, "main-stereo scenario missing");
        return;
      }
      MockBackend backend(scenario->data);
      backend.setInputMode("dual");  // a stale session value: stereo chains have no dual mono
      juce::DocumentWindow window("faceplate dual mono (stereo chains)", juce::Colours::black, 0);
      ScaledHost host(backend, *scenario, fixtures.root);
      window.setContentNonOwned(&host, true);
      showTestWindow(window);
      pump(400);
      auto& root = host.pluginRoot();

      beginTest("stereo chains offer Stereo, Left and Right, and never Dual Mono");
      expect(!static_cast<bool>(backend.getChainState(-1)["dualMonoActive"]));
      drive::clickByHelp(root, "Input Mode:");
      pump(50);
      expectEquals(menuRows(root).joinIntoString("|"), juce::String("Stereo|Left|Right"));
      expectRowHelp(root, "Stereo", help::Key::inputModeStereo);
      drive::clickByHelp(root, "Input Mode:");
      pump(50);
      expect(knob(root, "Bal") != nullptr, "two chains always have a balance");
      auto* spread = spreadGroup(root);
      expect(spread != nullptr && !spread->isOff(), "Spread stays live for stereo chains");
      window.setVisible(false);
    }
  }
};

// core/WindowFit: the width picks the scale, a taller box stretches the
// column, a shorter one letterboxes; the constrainer's minimum height follows
// the width. Then the screens' response to a stretched column, through the
// same ScaledHost the captures use: header, faceplate and hint bar hold their
// heights, the titles stay put and the lanes / block card centre in the room.
struct WindowFitTests : juce::UnitTest {
  WindowFitTests() : juce::UnitTest("Window fit", "ui") {}

  static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

  template <typename T>
  static T* findView(juce::Component& root) {
    return dynamic_cast<T*>(drive::find(root, [](juce::Component& c) { return dynamic_cast<T*>(&c) != nullptr; }));
  }

  // The scenario with the column stretched by `stretch` design px.
  static Scenario stretched(const Scenario& base, int stretch) {
    Scenario copy{base.id, base.data.clone(), base.hasDrive};
    copy.data.getDynamicObject()->setProperty("stretch", stretch);
    return copy;
  }

  void runTest() override {
    using design::fit;
    constexpr int kMinH = design::kHeight + design::kHintHeight;  // 614: the design box with the hint bar

    beginTest("the design box at any scale fits exactly");
    expectWithinAbsoluteError(fit(1024, kMinH, kMinH).scale, 1.0, 1e-9);
    expectEquals(fit(1024, kMinH, kMinH).stretch, 0);
    expectWithinAbsoluteError(fit(2048, 2 * kMinH, kMinH).scale, 2.0, 1e-9);
    expectEquals(fit(2048, 2 * kMinH, kMinH).stretch, 0);

    beginTest("a taller box keeps the width's scale and stretches by the surplus");
    const auto ipad = fit(1024, 768, kMinH);  // a 4:3 screen at 1x
    expectWithinAbsoluteError(ipad.scale, 1.0, 1e-9);
    expectEquals(ipad.stretch, 768 - kMinH);
    const auto scaled = fit(1536, 1152, kMinH);  // the same shape at 1.5x
    expectWithinAbsoluteError(scaled.scale, 1.5, 1e-9);
    expectEquals(scaled.stretch, 768 - kMinH);
    expectEquals(fit(1024, 614 + 7, kMinH).stretch, 7);

    beginTest("the stretch is capped");
    expectEquals(fit(1024, kMinH + design::kMaxStretch + 300, kMinH).stretch, design::kMaxStretch);

    beginTest("a box too short for its width scales by height and letterboxes, with no stretch");
    const auto squat = fit(1024, 500, kMinH);
    expectWithinAbsoluteError(squat.scale, 500.0 / kMinH, 1e-9);
    expectEquals(squat.stretch, 0);
    expect(fit(0, 0, kMinH).scale > 0.0, "an unsized box still fits at a positive scale");

    beginTest("the constrainer's height range follows the width");
    design::FitConstrainer c;
    c.setMinDesignHeight(kMinH);
    expectEquals(c.minHeightFor(1024), kMinH);
    expectEquals(c.minHeightFor(2048), 2 * kMinH);
    expectEquals(c.maxHeightFor(1024), kMinH + design::kMaxStretch);
    const juce::Rectangle<int> limits(0, 0, 10000, 10000);
    auto check = [&](juce::Rectangle<int> b, bool top = false) {
      const auto previous = b;
      c.checkBounds(b, previous, limits, top, false, !top, true);
      return b;
    };
    expectEquals(check({0, 0, 1024, 500}).getHeight(), kMinH);                     // under the minimum: raised
    expectEquals(check({0, 0, 1536, 700}).getHeight(), c.minHeightFor(1536));      // wider: the minimum rises with it
    expectEquals(check({0, 0, 1024, 700}).getHeight(), 700);                       // taller is allowed
    expectEquals(check({0, 0, 1024, 5000}).getHeight(), c.maxHeightFor(1024));     // up to the cap
    expectEquals(check({0, 0, 800, 400}).getWidth(), design::kWidth);              // the width floors at 1x
    expectEquals(check({0, 0, 800, 400}).getHeight(), kMinH);
    expectEquals(check({0, 0, 3000, 3000}).getWidth(), juce::roundToInt(design::kWidth * design::kMaxScale));
    expectEquals(check({0, 100, 1024, 500}, /*top=*/true).getBottom(), 600);        // a top drag keeps the bottom
    expectEquals(check({0, 100, 1024, 500}, /*top=*/true).getHeight(), kMinH);

    const auto fixtures = Fixtures::load(fixturesDir().getChildFile("scenarios.json"));
    const auto* mono = fixtures.find("main-mono");
    const auto* detail = fixtures.find("main-detail");
    if (mono == nullptr || detail == nullptr) {
      expect(false, "main-mono / main-detail scenarios missing");
      return;
    }
    constexpr int kStretch = 160;

    beginTest("the root takes the stretch into its column; header, faceplate and hint bar hold");
    {
      MockBackend backend(mono->data);
      ScaledHost host(backend, stretched(*mono, kStretch), fixtures.root);
      pump(100);
      auto& root = host.pluginRoot();
      expectEquals(host.getHeight(), kMinH + kStretch);
      expectEquals(root.stretch(), kStretch);
      expectEquals(root.designHeight(), kMinH + kStretch);
      expectWithinAbsoluteError(root.services().zoom.factor(), 1.0, 1e-9);
      auto* header = findView<PluginHeader>(root);
      auto* plate = findView<Faceplate>(root);
      auto* hints = findView<HintBar>(root);
      auto* chain = findView<ChainView>(root);
      expect(header != nullptr && plate != nullptr && hints != nullptr && chain != nullptr);
      if (header == nullptr || plate == nullptr || hints == nullptr || chain == nullptr) return;
      expectEquals(header->getHeight(), design::kHeaderHeight);
      expectEquals(root.getLocalArea(header, header->getLocalBounds()).getY(), 0);
      expectEquals(plate->getHeight(), design::kPlateHeight);
      const auto plateInRoot = root.getLocalArea(plate, plate->getLocalBounds());
      expectEquals(plateInRoot.getBottom(), design::kHeight + kStretch);
      const auto hintsInRoot = root.getLocalArea(hints, hints->getLocalBounds());
      expectEquals(hintsInRoot.getY(), design::kHeight + kStretch);
      expectEquals(hintsInRoot.getBottom(), root.getHeight());
      expectEquals(chain->getHeight(), design::kColumnHeight + kStretch);

      beginTest("the gallery keeps its title in place and centres the lanes in the room");
      const auto scroller = chain->scroller().getBounds();
      expectEquals(scroller.getY(), ChainView::kPadY);  // the title's row stays under the header
      expectEquals(scroller.getHeight(), design::kColumnHeight + kStretch - 2 * ChainView::kPadY);
      // The chain's own lane (the shared lanes are hidden on an unrouted rig).
      auto* lane = dynamic_cast<GalleryLane*>(drive::find(root, [](juce::Component& c) {
        auto* l = dynamic_cast<GalleryLane*>(&c);
        return l != nullptr && l->side() == ChainSide::left;
      }));
      expect(lane != nullptr);
      if (lane == nullptr) return;
      const auto laneInChain = chain->getLocalArea(lane, lane->getLocalBounds());
      // Within a pixel of centre (integer halves on both sides).
      expectWithinAbsoluteError(laneInChain.getCentreY(), chain->getHeight() / 2, 1);
    }

    beginTest("without stretch nothing moves");
    {
      MockBackend backend(mono->data);
      ScaledHost host(backend, *mono, fixtures.root);
      pump(100);
      auto& root = host.pluginRoot();
      expectEquals(root.stretch(), 0);
      expectEquals(host.getHeight(), kMinH);
      auto* chain = findView<ChainView>(root);
      expect(chain != nullptr);
      if (chain == nullptr) return;
      expectEquals(chain->getHeight(), design::kColumnHeight);
      expectEquals(chain->scroller().getY(), ChainView::kPadY);
    }

    beginTest("the block detail keeps its back link in place and centres the card below it");
    {
      MockBackend backend(detail->data);
      ScaledHost host(backend, stretched(*detail, kStretch), fixtures.root);
      pump(400);
      auto& root = host.pluginRoot();
      auto* view = findView<BlockDetail>(root);
      auto* back = findView<BackLink>(root);
      auto* card = findView<BlockCard>(root);
      expect(view != nullptr && back != nullptr && card != nullptr);
      if (view == nullptr || back == nullptr || card == nullptr) return;
      expectEquals(view->getHeight(), design::kColumnHeight + kStretch);
      expectEquals(view->getLocalArea(back, back->getLocalBounds()).getY(), BlockDetail::kPadY);
      const auto cardInView = view->getLocalArea(card, card->getLocalBounds());
      expectEquals(cardInView.getY(), kStretch / 2 + BlockDetail::kPadY + BackLink::kHeight + BlockDetail::kBackGap);
      expectEquals(view->getHeight() - cardInView.getBottom(), kStretch / 2 + BlockDetail::kPadY);
    }

    beginTest("a stretched window gives the strip its chrome from the stretch, not the scale");
    {
      MockBackend backend(mono->data);
      // Hints off: the window opens at the core height plus the stretch.
      auto scenario = stretched(*mono, kStretch);
      scenario.data.getDynamicObject()->setProperty("hints", false);
      ScaledHost host(backend, scenario, fixtures.root);
      pump(100);
      auto& root = host.pluginRoot();
      expectEquals(root.stretch(), kStretch);
      expectEquals(host.getHeight(), design::kHeight + kStretch);
      // A host that refuses the grow: the column gives up the strip's height.
      const int before = host.getHeight();
      root.services().hints.setEnabled(true);
      pump(50);
      expectEquals(host.getHeight(), before + design::kHintHeight);  // the grow was asked for
      host.setSize(host.getWidth(), before);  // the refusal
      pump(50);
      expectWithinAbsoluteError(root.services().zoom.factor(), 1.0, 1e-9);
      expectEquals(root.stretch(), kStretch - design::kHintHeight);
      expectEquals(root.designHeight(), before);
    }
  }
};

// AuthFlow::deviceOnly (the iOS AUv3): Login opens the sign-in screen on
// the device page itself, with no Copy Link (the app line under the cards
// is in the scenario capture); the expired code offers New code alone.
// Drives the `load-oauth-app-device*` scenarios.
struct DeviceOnlySignInTests : juce::UnitTest {
  DeviceOnlySignInTests() : juce::UnitTest("Sign-in: device only", "ui") {}

  void runTest() override {
    using Phase = ToneSession::AuthFlow::Phase;
    {
      beginTest("Login lands on the device page: code shown, nothing to copy");
      LiveScenario live(*this, "load-oauth-app-device");
      if (live.backend == nullptr || live.peer == nullptr) return;
      auto& root = live.root();
      live.drive();  // Account: → Login
      const auto& flow = root.services().session.authFlow();
      expect(flow.phase == Phase::leaving && flow.deviceOnly && flow.device.has_value());
      expect(root.signInShown());
      auto* screen = drive::find(root, [](juce::Component& c) { return c.getName() == "sign in"; });
      expect(screen != nullptr);
      if (screen == nullptr) return;
      const auto shown = [&](const juce::String& name) {
        auto* b = drive::buttonNamed(*screen, name);
        return b != nullptr && b->isShowing();
      };
      expect(!shown("Copy Link"), "Copy Link has no URL to copy in an extension");
      expect(!shown("Sign in on a different device"), "the device page is the page");
      expect(drive::find(*screen, [](juce::Component& c) { return dynamic_cast<QrCode*>(&c) != nullptr && c.isShowing(); }) !=
             nullptr);

      beginTest("the back arrow abandons the flow and takes the screen down");
      if (auto* back = drive::find(*screen, [](juce::Component& c) { return dynamic_cast<BackLink*>(&c) != nullptr; }))
        drive::click(root, *back);
      expect(LiveScenario::until([&] { return !root.signInShown(); }));
      expect(flow.phase == Phase::idle);
    }
    {
      beginTest("an expired code offers New code alone");
      LiveScenario live(*this, "load-oauth-app-device-expired");
      if (live.backend == nullptr || live.peer == nullptr) return;
      auto& root = live.root();
      live.drive();
      auto* screen = drive::find(root, [](juce::Component& c) { return c.getName() == "sign in"; });
      expect(screen != nullptr);
      if (screen == nullptr) return;
      auto* newCode = drive::buttonNamed(*screen, "New code");
      expect(newCode != nullptr && newCode->isShowing());
      auto* copy = drive::buttonNamed(*screen, "Copy Link");
      expect(copy == nullptr || !copy->isShowing(), "no authorize URL to copy in an extension");
    }
  }
};


HtmlTests htmlTests;
FontTests fontTests;
RichFlowTests richFlowTests;
WindowFitTests windowFitTests;
AccessibilityTests accessibilityTests;
BrowserAccessibilityTests browserAccessibilityTests;
ToggleContextAccessibilityTests toggleContextAccessibilityTests;
PresetAccessibilityTests presetAccessibilityTests;
AudioSettingsAccessibilityTests audioSettingsAccessibilityTests;
ChainAccessibilityTests chainAccessibilityTests;
DialogAccessibilityTests dialogAccessibilityTests;
FocusPolicyTests focusPolicyTests;
SettingsKeyboardTests settingsKeyboardTests;
ScrollSurfacesTests scrollSurfacesTests;
TouchScrollTests touchScrollTests;
PopoverFollowTests popoverFollowTests;
ConvIrPresetTests convIrPresetTests;
PointerTests pointerTests;
GalleryViewTests galleryViewTests;
GlowCornerTests glowCornerTests;
CycleTogglePaintTests cycleTogglePaintTests;
PresetReorderTests presetReorderTests;
ChainCrossLaneDragTests chainCrossLaneDragTests;
BlockSizeToggleTests blockSizeToggleTests;
BlockNormalizeControlTests blockNormalizeControlTests;
IrImageTests irImageTests;
MidiMapCommitTests midiMapCommitTests;
TunerMuteTests tunerMuteTests;
TunerMidiToggleTests tunerMidiToggleTests;
PresetPcLabelTests presetPcLabelTests;
KnobReadoutTests knobReadoutTests;
FaceplateEffectsTests faceplateEffectsTests;
FaceplateDualMonoTests faceplateDualMonoTests;
UpdateCheckTests updateCheckTests;
ConnectionGateTests connectionGateTests;
PitchTests pitchTests;
OAuthTests oauthTests;
LoopbackServerTests loopbackServerTests;
PaginatorTests paginatorTests;
DragScrollerTests dragScrollerTests;
KnobWheelTests knobWheelTests;
UiPrefsTests uiPrefsTests;
Tone3000ClientTests tone3000ClientTests;
Tone3000SessionTests tone3000SessionTests;
DeviceOnlySignInTests deviceOnlySignInTests;
ToneModelTests toneModelTests;
ToneQueryTests toneQueryTests;
AudioClipTests audioClipTests;
ReadoutTests readoutTests;

// ---------------------------------------------------------------------------
// What a screen reader says. Each Tab stop is read the way NVDA and
// VoiceOver read it by default: name, role, value, state, then the help
// text. The rules below catch speech that is missing, garbled or wordy; they
// cannot judge the voice itself (accessibility.md covers the manual pass).

// Every help::announce() of the run (installed by runSelfTests before any
// suite starts), for the speech checks.
juce::StringArray& announcementLog() {
  static juce::StringArray log;
  return log;
}

namespace speech {

// Longest name a control should have (tone and preset titles excepted: they
// are the user's content, read in full), and the longest status message.
constexpr int kMaxNameWords = 6;
constexpr int kMaxAnnouncementWords = 20;
constexpr int kMaxValueChars = 40;
// Settings toggles read the line under the switch, which can run long;
// that copy is the app's own and stays as it is. Elsewhere, 20 words.
constexpr int kMaxDescriptionWords = 20;

juce::String roleWords(juce::AccessibilityRole role) {
  using R = juce::AccessibilityRole;
  switch (role) {
    case R::button: return "button";
    case R::toggleButton: return "toggle button";
    case R::radioButton: return "radio button";
    case R::comboBox: return "combo box";
    case R::slider: return "slider";
    case R::editableText: return "edit";
    case R::group: return "grouping";
    case R::list: return "list";
    case R::listItem: return "list item";
    case R::menuItem: return "menu item";
    case R::hyperlink: return "link";
    case R::progressBar: return "progress bar";
    default: return {};
  }
}

int wordCount(const juce::String& text) { return juce::StringArray::fromTokens(text, " \t\n", "").size(); }

// Text meant for developers, not listeners: identifiers, placeholders and
// numbers that failed to format.
bool soundsLikeCode(const juce::String& text) {
  if (text.containsChar('_') || text.containsChar('{') || text.containsChar('}')) return true;
  if (text.containsIgnoreCase("t3k.") || text.contains("%s") || text.contains("%d")) return true;
  for (auto word : juce::StringArray::fromTokens(text, " ,.:;()/", "")) {
    if (word == "nan" || word == "NaN" || word == "inf" || word == "null" || word == "undefined") return true;
    // camelCase inside a lower-case word ("osFactor"); "iPad", "McIntosh"
    // and all-caps words like "TONE3000" pass.
    for (int i = 2; i + 1 < word.length(); ++i)
      if (juce::CharacterFunctions::isLowerCase(word[0]) && juce::CharacterFunctions::isLowerCase(word[i - 1]) &&
          juce::CharacterFunctions::isUpperCase(word[i]) && juce::CharacterFunctions::isLowerCase(word[i + 1]))
        return true;
  }
  return false;
}

// "Input Input" or "the the": a doubled word reads as a stutter.
bool repeatsWord(const juce::String& text) {
  const auto words = juce::StringArray::fromTokens(text.toLowerCase(), " ,.:;", "");
  for (int i = 1; i < words.size(); ++i)
    if (words[i] == words[i - 1] && words[i].containsOnly("abcdefghijklmnopqrstuvwxyz")) return true;
  return false;
}

// More than two decimal places reads as noise ("minus six point zero four
// one seven decibels").
bool overlyPrecise(const juce::String& value) {
  for (int i = 1; i < value.length(); ++i) {
    if (value[i] != '.' || !juce::CharacterFunctions::isDigit(value[i - 1])) continue;
    int digits = 0;
    for (int j = i + 1; j < value.length() && juce::CharacterFunctions::isDigit(value[j]); ++j) ++digits;
    if (digits > 2) return true;
  }
  return false;
}

struct Stop {
  juce::Component* component = nullptr;
  juce::String name, role, value, state, help, description;
  bool content = false;  // names the user's content (a tone or preset title)
  // The name with any tone title in it taken out: what the word limit
  // applies to ("Routing after <title>" is two words of ours).
  juce::String ownWords;
  // The description is copy printed beside the control (a settings
  // switch's line): reading it out matches the screen.
  bool descriptionOnScreen = false;

  juce::String line() const {
    juce::StringArray parts;
    for (const auto& p : {name, role, value, state})
      if (p.isNotEmpty()) parts.add(p);
    return parts.joinIntoString(", ");
  }
  // Help that opens by repeating the name ("Undo: step back" after "Undo").
  bool helpRepeatsName() const {
    return name.isNotEmpty() && (help.equalsIgnoreCase(name) || help.startsWithIgnoreCase(name + ":") ||
                                 help.startsWithIgnoreCase(name + "."));
  }
};

Stop describe(juce::Component& c) {
  Stop s;
  s.component = &c;
  auto* h = c.getAccessibilityHandler();
  if (h == nullptr) return s;
  s.name = h->getTitle().trim();
  s.role = roleWords(h->getRole());
  if (auto* v = h->getValueInterface()) s.value = v->getCurrentValueAsString().trim();
  const auto state = h->getCurrentState();
  if (state.isCheckable()) s.state = state.isChecked() ? "checked" : "not checked";
  else if (state.isExpandable()) s.state = state.isExpanded() ? "expanded" : "collapsed";
  s.help = h->getHelp().trim();
  s.description = h->getDescription().trim();
  s.ownWords = s.name;
  for (auto* p = &c; p != nullptr && !s.content; p = p->getParentComponent())
    s.content = dynamic_cast<ToneCard*>(p) != nullptr || dynamic_cast<GalleryTile*>(p) != nullptr;
  // Readable paragraphs and list rows (presets, menu rows) carry text the
  // user or a creator wrote; it is read in full.
  const auto role = h->getRole();
  if (role == juce::AccessibilityRole::staticText || role == juce::AccessibilityRole::listItem) s.content = true;
  s.descriptionOnScreen = dynamic_cast<PillToggle*>(&c) != nullptr;
  return s;
}

// What is wrong with one stop's speech; empty when it reads well.
juce::StringArray problems(const Stop& s) {
  juce::StringArray out;
  if (s.name.isEmpty()) out.add("has no name");
  if (!s.content && wordCount(s.ownWords) > kMaxNameWords)
    out.add("name is over " + juce::String(kMaxNameWords) + " words");
  if (s.role.isNotEmpty() && s.name.endsWithIgnoreCase(" " + s.role.fromLastOccurrenceOf(" ", false, false)))
    out.add("name repeats its role (" + s.role + ")");
  if (soundsLikeCode(s.name) || soundsLikeCode(s.value)) out.add("reads as code");
  if (repeatsWord(s.name)) out.add("name repeats a word");
  if (s.value.length() > kMaxValueChars) out.add("value is over " + juce::String(kMaxValueChars) + " characters");
  if (overlyPrecise(s.value)) out.add("value has more than two decimals");
  // Hint copy leads with the control's name; a reader that speaks help on
  // focus (NVDA does) would say the name twice.
  if (s.helpRepeatsName()) out.add("help repeats the name: " + s.help.substring(0, 50));
  // Read on every visit, so it stays short.
  if (wordCount(s.description) > kMaxDescriptionWords && !s.content && !s.descriptionOnScreen)
    out.add("description is over " + juce::String(kMaxDescriptionWords) + " words");
  return out;
}

// The Tab walk of whatever is in front, as the keyboard sees it: from
// nothing focused, Tab until the walk wraps or leaves the UI.
std::vector<Stop> tabWalk(LiveScenario& live) {
  std::vector<Stop> stops;
  juce::Component::unfocusAllComponents();
  juce::Component* first = nullptr;
  for (int i = 0; i < 400; ++i) {
    if (!live.key(juce::KeyPress::tabKey)) break;
    LiveScenario::pump(10);
    auto* f = LiveScenario::focused();
    if (f == nullptr || f == first) break;
    if (first == nullptr) first = f;
    stops.push_back(describe(*f));
  }
  juce::Component::unfocusAllComponents();
  // Tone titles on screen are the user's content wherever they appear.
  juce::StringArray titles;
  std::function<void(juce::Component&)> visit = [&](juce::Component& c) {
    if (auto* tile = dynamic_cast<GalleryTile*>(&c); tile != nullptr && tile->getTitle().isNotEmpty())
      titles.addIfNotAlreadyThere(tile->getTitle());
    for (auto* child : c.getChildren()) visit(*child);
  };
  visit(live.root());
  for (auto& stop : stops)
    for (const auto& title : titles) stop.ownWords = stop.ownWords.replace(title, "").trim();
  return stops;
}

juce::Component* titled(juce::Component& root, const juce::String& title) {
  return drive::find(root, [&](juce::Component& c) {
    auto* h = c.getAccessibilityHandler();
    return c.isShowing() && !a11y::isGroup(c) && h != nullptr && h->getTitle() == title;
  });
}

}  // namespace speech

struct SpeechTests : juce::UnitTest {
  SpeechTests() : juce::UnitTest("Speech", "ui") {}

  // One screen, opened the way its scenario opens it, then `open`.
  void auditScreen(const juce::String& scenarioId, const std::function<void(LiveScenario&)>& open = {}) {
    beginTest("every Tab stop reads clearly: " + scenarioId);
    LiveScenario live(*this, scenarioId);
    if (!live.ok) return;
    live.drive();
    if (open) open(live);
    LiveScenario::pump(100);
    const auto stops = speech::tabWalk(live);
    expect(!stops.empty(), scenarioId + ": Tab reached no control");
    for (const auto& stop : stops) {
      const auto issues = speech::problems(stop);
      expect(issues.isEmpty(), scenarioId + ": \"" + stop.line() + "\" " + issues.joinIntoString("; "));
    }
    // T3K_SPEECH_TRANSCRIPT=1 prints every stop, for reading by ear.
    if (juce::SystemStats::getEnvironmentVariable("T3K_SPEECH_TRANSCRIPT", "").isNotEmpty())
      for (const auto& stop : stops)
        logMessage("  " + stop.line() + (stop.description.isNotEmpty() ? ". " + stop.description : juce::String()) +
                   (stop.help.isNotEmpty() ? "  |  " + stop.help : juce::String()));
  }

  void runTest() override {
    auditScreen("main-stereo");
    auditScreen("main-mono");
    auditScreen("main-detail");
    auditScreen("main-detail-eq-sliders");
    auditScreen("main-detail-info");
    auditScreen("main-tuner-idle");
    auditScreen("browser-search");
    auditScreen("browser-signed-out");
    auditScreen("settings-plugin");  // its drive opens Settings from the account menu
    auditScreen("settings-system", [](LiveScenario& live) { live.root().openSettings(SettingsScreen::Tab::system); });

    beginTest("group names are short and do not say group");
    {
      LiveScenario live(*this, "main-stereo");
      if (live.ok) {
        live.root().openSettings(SettingsScreen::Tab::plugin);
        LiveScenario::pump(200);
        std::function<void(juce::Component&)> visit = [&](juce::Component& c) {
          if (a11y::isGroup(c) && c.isShowing()) {
            const auto title = c.getTitle();
            expect(title.isNotEmpty(), "a group has no name");
            expect(speech::wordCount(title) <= 3, "group name too long: " + title);
            expect(!title.containsIgnoreCase("group"), "the reader already says grouping: " + title);
          }
          for (auto* child : c.getChildren()) visit(*child);
        };
        visit(live.root());
        live.root().closeSettings();
      }
    }

    beginTest("choosing Mono or Stereo is spoken");
    {
      LiveScenario live(*this, "main-stereo");
      if (live.ok) {
        const int before = announcementLog().size();
        const auto said = [&] {
          juce::StringArray since;
          for (int i = before; i < announcementLog().size(); ++i) since.add(announcementLog()[i]);
          return since;
        };
        if (auto* mono = speech::titled(live.root(), "Mono")) {
          mono->getAccessibilityHandler()->getActions().invoke(juce::AccessibilityActionType::press);
          LiveScenario::pump(100);
        }
        expect(said().contains("Mono selected"), "heard: " + said().joinIntoString(" / "));
        if (auto* stereo = speech::titled(live.root(), "Stereo")) {
          stereo->getAccessibilityHandler()->getActions().invoke(juce::AccessibilityActionType::press);
          LiveScenario::pump(100);
        }
        expect(said().contains("Stereo selected"), "heard: " + said().joinIntoString(" / "));
      }
    }

    // Everything announced while the suites before this one ran (see
    // runSelfTests), plus the above.
    beginTest("status messages are short and plain");
    const auto& log = announcementLog();
    expect(!log.isEmpty(), "the run produced status messages to check");
    for (const auto& said : log) {
      // The device sign-in instructions carry the activation code and the
      // address to type it at: long, but all of it is needed at once.
      const bool instructions = said.startsWith("Sign in on your phone.");
      expect(instructions || speech::wordCount(said) <= speech::kMaxAnnouncementWords,
             "over " + juce::String(speech::kMaxAnnouncementWords) + " words: \"" + said + "\"");
      expect(!speech::soundsLikeCode(said), "reads as code: \"" + said + "\"");
      expect(!speech::repeatsWord(said), "repeats a word: \"" + said + "\"");
    }
    logMessage(juce::String(log.size()) + " status messages checked");
  }
};

// The settings that change how the plugin is used without sight or a mouse:
// Show Info Bar (the hint text), every Plugin
// Settings toggle from a screen reader, and the groups the period and comma
// keys stop at on both Settings pages.
struct AccessibilitySettingsTests : juce::UnitTest {
  AccessibilitySettingsTests() : juce::UnitTest("Accessibility settings", "ui") {}

  static bool checked(juce::Component& c) {
    auto* h = c.getAccessibilityHandler();
    return h != nullptr && h->getCurrentState().isChecked();
  }
  static void toggle(juce::Component& c) {
    auto& actions = c.getAccessibilityHandler()->getActions();
    if (!actions.invoke(juce::AccessibilityActionType::toggle)) actions.invoke(juce::AccessibilityActionType::press);
    LiveScenario::pump(50);
  }
  static bool press(LiveScenario& live, juce::juce_wchar c) {
    return live.peer->handleKeyPress(juce::KeyPress(c, {}, c));
  }
  static juce::String groupOfFocus(juce::Component& scope) {
    auto* group = a11y::enclosingGroup(LiveScenario::focused(), &scope);
    return group != nullptr ? group->getTitle() : juce::String("(none)");
  }
  // Nothing focused, without Escape: Escape is the screen's Back and
  // would close Settings.
  static void clearFocus() {
    juce::Component::unfocusAllComponents();
    LiveScenario::pump(20);
  }
  // Tab in from nothing focused (period and comma are the host's until
  // then), as a keyboard user enters the screen.
  static void tabIn(LiveScenario& live) {
    clearFocus();
    live.key(juce::KeyPress::tabKey);
    LiveScenario::pump(20);
  }
  // Tab in, then period until the walk comes round: the groups in order.
  juce::StringArray walkGroups(LiveScenario& live, juce::Component& scope) {
    tabIn(live);
    juce::StringArray visited;
    for (int i = 0; i < 30; ++i) {
      expect(press(live, '.'), "period moves to a group");
      LiveScenario::pump(20);
      const auto g = groupOfFocus(scope);
      if (visited.contains(g)) break;
      visited.add(g);
    }
    return visited;
  }

  void runTest() override {
    LiveScenario live(*this, "settings-system");  // standalone: both Settings tabs
    if (!live.ok) return;
    auto& root = live.root();
    const bool hintsWere = root.services().hints.enabled();
    root.services().hints.setEnabled(true);

    root.openSettings(SettingsScreen::Tab::plugin);
    LiveScenario::pump(300);
    auto* settings = root.settings();
    expect(settings != nullptr);
    if (settings == nullptr) return;

    beginTest("Show Info Bar is a named toggle that hides and shows the hint bar");
    if (auto* infoBar = speech::titled(*settings, "Show Info Bar"); infoBar != nullptr) {
      expect(infoBar->getAccessibilityHandler()->getRole() == juce::AccessibilityRole::toggleButton);
      expect(checked(*infoBar));
      toggle(*infoBar);
      expect(!root.services().hints.enabled() && !checked(*infoBar), "off");
      auto* bar = drive::find(root, [](juce::Component& c) { return dynamic_cast<HintBar*>(&c) != nullptr; });
      expect(bar != nullptr && !bar->isVisible(), "the hint bar hides");
      toggle(*infoBar);
      expect(root.services().hints.enabled() && checked(*infoBar), "back on");
      expect(bar != nullptr && bar->isVisible(), "the hint bar returns");
    } else {
      expect(false, "no Show Info Bar toggle");
    }

    beginTest("period walks the Plugin Settings sections in reading order");
    {
      const auto groups = walkGroups(live, *settings);
      int last = -1;
      for (auto name : {"Settings pages", "Display", "NAM models", "Audio processing", "MIDI Mapping", "Diagnostics"}) {
        const int at = groups.indexOf(name);
        expect(at > last, juce::String(name) + " in order: " + groups.joinIntoString(", "));
        last = juce::jmax(last, at);
      }
      expect(!groups.contains("(none)"), "every stop is in a group: " + groups.joinIntoString(", "));
    }

    beginTest("comma walks back");
    {
      tabIn(live);
      expect(press(live, '.'));
      const auto firstGroup = groupOfFocus(*settings);
      expect(press(live, '.'));
      expect(groupOfFocus(*settings) != firstGroup);
      expect(press(live, ','));
      expectEquals(groupOfFocus(*settings), firstGroup);
    }

    beginTest("every Plugin Settings toggle flips from the screen reader and reads back");
    {
      std::vector<juce::Component::SafePointer<juce::Component>> toggles;
      std::function<void(juce::Component&)> visit = [&](juce::Component& c) {
        if (dynamic_cast<PillToggle*>(&c) != nullptr && c.isShowing() && c.isEnabled()) toggles.emplace_back(&c);
        for (auto* child : c.getChildren()) visit(*child);
      };
      visit(*settings);
      expect(toggles.size() >= 6, "found " + juce::String((int)toggles.size()) + " toggles");
      for (auto& t : toggles) {
        if (t == nullptr) continue;
        const auto name = t->getAccessibilityHandler()->getTitle();
        expect(name.isNotEmpty(), "a settings toggle has no name");
        const bool was = checked(*t);
        toggle(*t);
        if (t == nullptr) continue;
        expect(checked(*t) != was, name + " flips");
        toggle(*t);
        if (t == nullptr) continue;
        expect(checked(*t) == was, name + " flips back");
      }
    }

    beginTest("opening Settings over a focused control moves focus in; closing hands it back");
    {
      root.closeSettings();
      LiveScenario::pump(100);
      auto* account = drive::byHelpPrefix(root, "Account:");
      expect(account != nullptr);
      if (account != nullptr) {
        LiveScenario::focus(*account);
        expect(LiveScenario::focused() == account);
        root.openSettings(SettingsScreen::Tab::plugin);
        LiveScenario::pump(100);
        expect(root.settings() != nullptr && root.settings()->isParentOf(LiveScenario::focused()),
               "focus is on the Settings page, not behind it");
        expect(live.key(juce::KeyPress::tabKey), "Tab moves within the page");
        expect(root.settings() != nullptr && root.settings()->isParentOf(LiveScenario::focused()));
        root.closeSettings();
        LiveScenario::until([&] { return root.settings() == nullptr; });
        LiveScenario::pump(50);
        expect(LiveScenario::focused() == account, "focus is back on the account button");
      }
      clearFocus();
    }

    beginTest("period walks the System Settings sections");
    root.openSettings(SettingsScreen::Tab::system);
    LiveScenario::pump(300);
    if (auto* system = root.settings()) {
      const auto groups = walkGroups(live, *system);
      for (auto name : {"Monitoring", "Audio Interface", "MIDI Inputs"})
        expect(groups.contains(name), juce::String(name) + ": " + groups.joinIntoString(", "));
      expect(groups.indexOf("Monitoring") < groups.indexOf("Audio Interface"));
    }

    root.closeSettings();
    root.services().hints.setEnabled(hintsWere);
    clearFocus();
  }
};

// Every toggle on the faceplate and the chain, clicked with the mouse the
// way a sighted user would: the state a screen reader reports follows the
// click, and the click takes no keyboard focus (as upstream).
struct ToggleClickTests : juce::UnitTest {
  ToggleClickTests() : juce::UnitTest("Toggle clicks", "ui") {}

  static bool inGroup(juce::Component& c, juce::Component& scope, const juce::StringArray& names) {
    for (auto* g = a11y::enclosingGroup(&c, &scope); g != nullptr;
         g = a11y::enclosingGroup(g->getParentComponent(), &scope))
      if (names.contains(g->getTitle())) return true;
    return false;
  }

  void runTest() override {
    beginTest("clicks flip each toggle and the reported state follows");
    LiveScenario live(*this, "main-stereo");
    if (!live.ok) return;
    auto& root = live.root();
    const juce::StringArray scopes{"Global controls", "Chain", "Left chain", "Right chain"};
    std::vector<juce::Component::SafePointer<juce::Component>> toggles;
    std::function<void(juce::Component&)> visit = [&](juce::Component& c) {
      auto* h = c.getAccessibilityHandler();
      if (c.isShowing() && c.isEnabled() && h != nullptr && h->getCurrentState().isCheckable() &&
          inGroup(c, root, scopes))
        toggles.emplace_back(&c);
      for (auto* child : c.getChildren()) visit(*child);
    };
    visit(root);
    expect(toggles.size() >= 4, "found " + juce::String((int)toggles.size()) + " toggles");
    auto mouse = live.mouse();
    int flipped = 0;
    for (auto& t : toggles) {
      if (t == nullptr || !t->isShowing()) continue;  // an earlier click changed the layout
      drive::scrollIntoView(*t);
      const auto name = t->getAccessibilityHandler()->getTitle();
      const bool was = t->getAccessibilityHandler()->getCurrentState().isChecked();
      // The selected option of a one-of-many choice (Mono / Stereo) stays
      // selected when clicked again: nothing to flip.
      const bool radioLike = was && dynamic_cast<SegmentedText*>(t->getParentComponent()) != nullptr;
      // Point first, as a hand does: tile chrome shows on hover.
      mouse.at(live.centre(*t), false);
      LiveScenario::pump(300);
      auto* group = a11y::enclosingGroup(t.getComponent(), &root);
      mouse.click(live.centre(*t));
      LiveScenario::pump(50);
      if (t == nullptr || radioLike) continue;
      expect(t->getAccessibilityHandler()->getCurrentState().isChecked() != was, name + " flips on click");
      // A click never takes keyboard focus (upstream): nothing in the
      // toggle's group is focused by it.
      if (t->getWantsKeyboardFocus()) {
        auto* f = LiveScenario::focused();
        expect(f != t.getComponent() && (f == nullptr || group == nullptr || !group->isParentOf(f)),
               name + " does not take focus on click");
      }
      ++flipped;
      if (!t->isShowing()) continue;
      mouse.at(live.centre(*t), false);
      LiveScenario::pump(300);
      mouse.click(live.centre(*t));
      LiveScenario::pump(50);
      if (t != nullptr && t->isShowing())
        expect(t->getAccessibilityHandler()->getCurrentState().isChecked() == was, name + " flips back");
    }
    expect(flipped >= 4, juce::String(flipped) + " toggles clicked");
    live.key(juce::KeyPress::escapeKey);
  }
};

// The keyboard and screen-reader paths added on top of upstream, and the
// upstream rules they must not change for the mouse.
struct KeyboardPathsTests : juce::UnitTest {
  KeyboardPathsTests() : juce::UnitTest("Keyboard paths", "ui") {}

  static juce::Component* titledStartingWith(juce::Component& root, const juce::String& prefix) {
    return drive::find(root, [&](juce::Component& c) {
      auto* h = c.getAccessibilityHandler();
      return c.isShowing() && !a11y::isGroup(c) && h != nullptr && h->getTitle().startsWith(prefix);
    });
  }
  static juce::StringArray spokenSince(int before) {
    juce::StringArray since;
    for (int i = before; i < announcementLog().size(); ++i) since.add(announcementLog()[i]);
    return since;
  }

  void runTest() override {
    beginTest("Escape closes Settings and returns focus to its opener");
    {
      LiveScenario live(*this, "settings-plugin");
      if (live.ok) {
        auto& root = live.root();
        auto* account = drive::byHelpPrefix(root, "Account:");
        expect(account != nullptr);
        if (account != nullptr) {
          LiveScenario::focus(*account);
          root.openSettings(SettingsScreen::Tab::plugin);
          LiveScenario::pump(200);
          expect(root.settings() != nullptr && root.settings()->isParentOf(LiveScenario::focused()),
                 "focus is on the Settings page");
          expect(live.key(juce::KeyPress::escapeKey));
          expect(LiveScenario::until([&] { return root.settings() == nullptr; }), "Escape closes Settings");
          expect(LiveScenario::until([&] { return LiveScenario::focused() == account; }),
                 "focus is back on the account button");
        }
      }
    }

    beginTest("A2-Lite / A2-Full: Tab reaches the radio group; arrows select and the default follows");
    {
      LiveScenario live(*this, "settings-plugin");
      if (live.ok) {
        auto& root = live.root();
        root.openSettings(SettingsScreen::Tab::plugin);
        LiveScenario::pump(300);
        juce::Component::unfocusAllComponents();
        RadioOption* reached = nullptr;
        for (int i = 0; i < 200 && reached == nullptr; ++i) {
          if (!live.key(juce::KeyPress::tabKey)) break;
          LiveScenario::pump(10);
          reached = dynamic_cast<RadioOption*>(LiveScenario::focused());
        }
        expect(reached != nullptr, "Tab reaches an A2 size option");
        if (reached != nullptr) {
          auto handler = reached->createAccessibilityHandler();
          expect(handler->getRole() == juce::AccessibilityRole::radioButton);
          expect(reached->getTitle() == "A2-Lite" || reached->getTitle() == "A2-Full");
          // Make the reached option the selected one first.
          if (!reached->selected()) {
            expect(live.key(juce::KeyPress::spaceKey));
            LiveScenario::pump(100);
          }
          expect(LiveScenario::until([&] { return reached->selected(); }));
          const bool fullBefore = isSlimSizeFull(root.services().chain.state().namSlimSizeDefault);
          expect(live.key(juce::KeyPress::downKey));
          auto* other = dynamic_cast<RadioOption*>(LiveScenario::focused());
          expect(other != nullptr && other != reached, "Down moves focus to the other option");
          expect(LiveScenario::until([&] {
            return isSlimSizeFull(root.services().chain.state().namSlimSizeDefault) != fullBefore;
          }), "the default model size follows");
          if (other != nullptr) {
            expect(LiveScenario::until([&] { return other->selected() && !reached->selected(); }));
            expect(other->getAccessibilityHandler()->getCurrentState().isChecked());
          }
          expect(live.key(juce::KeyPress::upKey));
          expect(LiveScenario::until([&] {
            return isSlimSizeFull(root.services().chain.state().namSlimSizeDefault) == fullBefore;
          }), "Up selects it back");
          expect(LiveScenario::focused() == reached);
        }
        juce::Component::unfocusAllComponents();
      }
    }

    beginTest("EQ graph: arrows choose a band; a Frequency arrow steps the band's frequency");
    {
      LiveScenario live(*this, "main-detail-eq-curve");
      if (live.ok) {
        live.drive();
        auto& root = live.root();
        auto* graph = titledStartingWith(root, "Band");
        expect(graph != nullptr, "the EQ graph is a named Tab stop");
        auto* editor = graph != nullptr ? graph->findParentComponentOfClass<BlockEqView>() : nullptr;
        expect(editor != nullptr);
        if (graph != nullptr && editor != nullptr && editor->bands().size() > 1) {
          expect(graph->getAccessibilityHandler()->getRole() == juce::AccessibilityRole::slider);
          LiveScenario::focus(*graph);
          expect(live.key(juce::KeyPress::homeKey));
          expect(graph->getAccessibilityHandler()->getTitle().startsWith("Band 1"));
          expect(live.key(juce::KeyPress::rightKey));
          expect(graph->getAccessibilityHandler()->getTitle().startsWith("Band 2"), "Right selects band 2");
          expectWithinAbsoluteError(graph->getAccessibilityHandler()->getValueInterface()->getCurrentValue(), 2.0, 1e-9);
          auto* freq = speech::titled(root, "Frequency");
          expect(freq != nullptr, "the Frequency chip is a named Tab stop");
          if (freq != nullptr) {
            expect(freq->getAccessibilityHandler()->getRole() == juce::AccessibilityRole::slider);
            const double before = editor->bands()[1].freqHz;
            LiveScenario::focus(*freq);
            expect(live.key(juce::KeyPress::upKey));
            expect(LiveScenario::until([&] { return editor->bands()[1].freqHz > before; }), "Up raises the frequency");
            expect(live.key(juce::KeyPress::downKey));
            expect(LiveScenario::until([&] { return std::abs(editor->bands()[1].freqHz - before) < before * 0.01; }),
                   "Down brings it back");
          }
        }
        juce::Component::unfocusAllComponents();
      }
    }

    beginTest("Delete resets a focused knob to its default");
    {
      LiveScenario live(*this, "main-mono");
      if (live.ok) {
        Knob::Options options;
        options.label = "Test";
        options.scale = &scales::gainDb();
        options.defaultValue = 0.5f;
        Knob knob(options);
        knob.setBounds(0, 0, 60, 60);
        live.root().addAndMakeVisible(knob);
        knob.setValue(0.9f);
        std::vector<float> emitted;
        knob.onChange = [&](float v) { emitted.push_back(v); };
        expect(knob.createAccessibilityHandler()->getHelp().contains("Delete resets"));
        // Without keyboard focus Delete is not the knob's.
        expect(!knob.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)));
        LiveScenario::focus(knob);
        expect(live.key(juce::KeyPress::deleteKey));
        expectWithinAbsoluteError(knob.value(), 0.5f, 1e-6f);
        expect(!emitted.empty() && std::abs(emitted.back() - 0.5f) < 1e-6f, "the reset is reported");
        live.root().removeChildComponent(&knob);
      }
    }

    beginTest("ModelSelect: Next announces the model and its position");
    {
      ModelSelect select;
      select.setOptions({{"a", "Clean"}, {"b", "Crunch"}, {"c", "Lead"}});
      select.setValue("a");
      select.onChange = [&](const juce::String& id) { select.setValue(id); };
      auto* trigger = drive::find(select, [](juce::Component& c) { return c.getName() == "model select"; });
      expect(trigger != nullptr);
      if (trigger != nullptr) {
        auto handler = trigger->createAccessibilityHandler();
        expect(handler->getRole() == juce::AccessibilityRole::comboBox);
        expectEquals(handler->getTitle(), juce::String("Model"));
        expectEquals(handler->getValueInterface()->getCurrentValueAsString(), juce::String("Clean, 1 of 3"));
      }
      auto* next = dynamic_cast<Clickable*>(drive::find(select, [](juce::Component& c) {
        auto* b = dynamic_cast<Clickable*>(&c);
        return b != nullptr && b->accessibleName() == "Next model";
      }));
      expect(next != nullptr);
      if (next != nullptr && next->onClick) {
        const int before = announcementLog().size();
        next->onClick();
        expect(spokenSince(before).contains("Crunch, 2 of 3"), "said: " + spokenSince(before).joinIntoString(" | "));
        if (trigger != nullptr)
          expectEquals(trigger->createAccessibilityHandler()->getValueInterface()->getCurrentValueAsString(),
                       juce::String("Crunch, 2 of 3"));
      }
    }

    beginTest("ModelSelect filters captures and keeps their IDs");
    {
      LiveScenario live(*this, "main-mono");
      if (live.ok) {
        auto& root = live.root();
        ModelSelect select;
        select.setBounds(100, 200, 300, ModelSelect::kHeight);
        auto searchField = [&] { return drive::inputTitled(root, "Search captures"); };
        auto search = [&](const juce::String& text) {
          if (auto* field = searchField()) field->setText(text, true);
          drive::wait(50);
        };
        // The named captures, filled out to `count`.
        auto options = [](std::vector<ModelSelect::Option> named, size_t count) {
          for (int i = 1; named.size() < count; ++i) named.push_back({"f" + juce::String(i), "Fuzz " + juce::String(i)});
          return named;
        };
        const std::vector<ModelSelect::Option> crunches{{"a", "Clean"}, {"b", "Crunch G7"}, {"c", "CRUNCH G8"}};
        select.setOptions(options({{"a", "Clean"}}, 1));
        select.setValue("a");
        juce::String picked;
        select.onChange = [&](const juce::String& id) { picked = id; };
        root.addAndMakeVisible(select);
        auto* trigger = drive::find(select, [](juce::Component& c) { return c.getName() == "model select"; });
        if (trigger != nullptr) drive::click(root, *trigger);
        expect(searchField() == nullptr, "a single capture: no search field");
        select.setOptions(options(crunches, 10));
        auto* input = searchField();
        expect(input != nullptr, "more than one capture: the search field shows");
        if (input != nullptr) {
          expect(!input->hasKeyboardFocus(true), "opening the list leaves the field unfocused");
          search("crunch");
          auto row = [&](const juce::String& name) {
            return dynamic_cast<Clickable*>(drive::find(root, [&](juce::Component& c) {
              auto* button = dynamic_cast<Clickable*>(&c);
              return button != nullptr && button->accessibleName() == name;
            }));
          };
          expect(row("Clean") == nullptr);
          expect(row("Crunch G7") != nullptr);
          expect(row("CRUNCH G8") != nullptr);
          auto grown = crunches;
          grown.push_back({"d", "Crunch G9"});
          select.setOptions(options(grown, 11));
          expect(row("Crunch G9") != nullptr, "new catalog results respect the query");
          expect(row("Fuzz 1") == nullptr, "and the rest stay filtered out");
          search("no match");
          expect(row("Crunch G7") == nullptr);
          select.setOptions(options({{"a", "Clean"}}, 1));
          expect(searchField() == nullptr, "down to one capture: the field goes");
          expect(row("Clean") != nullptr, "and takes its query with it");
          select.setOptions(options(crunches, 10));
          // From the field: the first match is highlighted, Down moves on,
          // Enter loads the highlighted capture.
          if (auto* field = searchField()) {
            LiveScenario::focus(*field);
            search("crunch");
            live.key(juce::KeyPress::downKey);
            live.key(juce::KeyPress::returnKey);
            drive::wait(50);  // the editor posts Return to itself
          }
          expectEquals(picked, juce::String("c"), "Down then Enter loads the second match");
          expect(searchField() == nullptr, "and the list closes");
        }
        root.removeChildComponent(&select);
      }
    }

    beginTest("presets move by keyboard: Space, Down, Space reorders and is spoken");
    {
      LiveScenario live(*this, "chrome-preset-browse");
      if (live.ok) {
        auto& root = live.root();
        drive::clickByHelp(root, "Presets:");
        drive::wait(300);
        drive::clickByHelp(root, "Reorder:");  // grips show in reorder mode
        drive::wait(200);
        // The topmost grip on screen.
        juce::Component* grip = nullptr;
        drive::find(root, [&](juce::Component& c) {
          auto* h = c.getAccessibilityHandler();
          if (c.isShowing() && h != nullptr && h->getTitle().startsWith("Move ") &&
              (grip == nullptr || c.getScreenY() < grip->getScreenY()))
            grip = &c;
          return false;
        });
        expect(grip != nullptr, "a preset row has a Move grip");
        if (grip != nullptr) {
          const auto name = grip->getTitle().fromFirstOccurrenceOf("Move ", false, false);
          // The order within the grip's own section (factory or user): moves
          // never cross it, and the store may list the sections either way.
          bool factory = false;
          for (const auto& p : root.services().presets.presets())
            if (p.name == name) factory = p.factory;
          const auto order = [&] {
            juce::StringArray names;
            for (const auto& p : root.services().presets.presets())
              if (p.factory == factory) names.add(p.name);
            return names;
          };
          const auto before = order();
          const int at = before.indexOf(name);
          expect(at >= 0, name + " is in the preset list");
          const int spoken = announcementLog().size();
          LiveScenario::focus(*grip);
          expect(live.key(juce::KeyPress::spaceKey));
          expect(live.key(juce::KeyPress::downKey));
          expect(live.key(juce::KeyPress::spaceKey));
          expect(LiveScenario::until([&] { return order().indexOf(name) == at + 1; }),
                 name + " moved down one: " + before.joinIntoString(", ") + " -> " + order().joinIntoString(", "));
          const auto said = spokenSince(spoken);
          expect(said.size() > 0 && said[0].startsWith("Moving " + name), "said: " + said.joinIntoString(" | "));
          expect(said.joinIntoString("|").contains(name + ", position "),
                 "the new position is spoken: " + said.joinIntoString(" | "));
          expect(said.contains("Move complete"), "said: " + said.joinIntoString(" | "));
          expect(LiveScenario::until([&] {
            auto* f = LiveScenario::focused();
            return f != nullptr && f->getTitle() == "Move " + name;
          }), "focus stays on the moved row's grip");
        }
        juce::Component::unfocusAllComponents();
      }
    }

    beginTest("a mouse click on a button or a knob takes no keyboard focus (upstream)");
    {
      LiveScenario live(*this, "main-mono");
      if (live.ok) {
        auto& root = live.root();
        juce::Component::unfocusAllComponents();
        LiveScenario::pump(20);
        auto* undo = drive::byHelpPrefix(root, "Undo:");
        auto* input = drive::find(root, [](juce::Component& c) {
          return dynamic_cast<Knob*>(&c) != nullptr && c.isShowing() && c.getTitle() == "Input";
        });
        expect(undo != nullptr && input != nullptr);
        auto mouse = live.mouse();
        if (undo != nullptr) {
          mouse.click(live.centre(*undo));
          LiveScenario::pump(30);
          expect(LiveScenario::focused() == nullptr, "a button click leaves nothing focused");
        }
        if (input != nullptr) {
          mouse.click(live.centre(*input));
          LiveScenario::pump(30);
          expect(LiveScenario::focused() == nullptr, "a knob click leaves nothing focused");
        }

        beginTest("the hint bar shows upstream's text for a knob and a button");
        if (undo != nullptr) {
          mouse.at(live.centre(*undo), false);
          LiveScenario::pump(50);
          expectEquals(root.services().hints.current(), juce::String("Undo: revert last chain edit."));
          expectEquals(undo->getHelpText(), juce::String("Undo: revert last chain edit."));
        }
        if (input != nullptr) {
          mouse.at(live.centre(*input), false);
          LiveScenario::pump(50);
#if JUCE_WINDOWS
          const auto upstream = juce::String::fromUTF8(
              "Input: chain input level, \xc2\xb1" "24 dB. Shift+drag: fine \xc2\xb7 double-click: type \xc2\xb7 Alt+click: reset");
          expectEquals(root.services().hints.current(), upstream);
#endif
          expectEquals(root.services().hints.current(), help::text(help::Key::inputLevel));
          // The keyboard instructions are spoken only.
          expect(!root.services().hints.current().contains("Delete"));
        }
        mouse.at(live.centre(root).translated(0, -2000.0f), false);
      }
    }
  }
};

// Last, so the speech checks see every status message the suites above spoke.
AccessibilitySettingsTests accessibilitySettingsTests;
ToggleClickTests toggleClickTests;
KeyboardPathsTests keyboardPathsTests;
SpeechTests speechTests;

}  // namespace

// The NAM Amp DSP core (the amphead control chain). Pure math: no UI, no
// message loop, small buffers - so it runs in milliseconds. Proves each
// control actually moves the audio: the tone stack (noon ~flat, knobs
// deviate, styles differ), the graphic EQ (boosting a band raises it),
// presence/depth (highs / lows), and pre/post (order vs the graphic EQ).
struct NamAmpDspTests : juce::UnitTest {
  NamAmpDspTests() : juce::UnitTest("NAM Amp DSP", "ui") {}

  static constexpr double sr = 44100.0;
  static constexpr int N = 2048;

  // Single-bin DFT amplitude at `hz` (channel 0), skipping the first 512
  // samples so the filter has settled - a cheap band-gain probe.
  static double mag(juce::AudioBuffer<float>& b, double hz) {
    const int skip = 512;
    double re = 0.0, im = 0.0;
    const double w0 = 2.0 * juce::MathConstants<double>::pi * hz / sr;
    for (int i = skip; i < b.getNumSamples(); ++i) {
      const double w = w0 * (i - skip);
      re += b.getSample(0, i) * std::cos(w);
      im -= b.getSample(0, i) * std::sin(w);
    }
    return std::sqrt(re * re + im * im) / (b.getNumSamples() - skip);
  }

  // Deterministic broadband test tone (content at 87/211/523/1201/3109/7919/15000 Hz).
  static void fill(juce::AudioBuffer<float>& b) {
    b.clear();
    const double k[7] = {87.0, 211.0, 523.0, 1201.0, 3109.0, 7919.0, 15000.0};
    for (int i = 0; i < b.getNumSamples(); ++i) {
      const double t = i / sr;
      float v = 0.0f;
      for (const double f : k) v += 0.05f * (float)std::sin(2.0 * juce::MathConstants<double>::pi * f * t);
      for (int ch = 0; ch < b.getNumChannels(); ++ch) b.setSample(ch, i, v);
    }
  }

  void runTest() override {
    // Fresh-instance helpers: each call builds a clean module (no carried
    // biquad state) so every measurement is independent. LTI filters in series
    // commute, so a pre/post order test is meaningless here and is omitted.
    auto stackGain = [&](int style, float bass, float mid, float treb, double hz) {
      AmpHeadToneStack ts;
      ts.prepare(sr);
      ts.setStyle(style);
      ts.setBandGain(0, bass); ts.setBandGain(1, mid); ts.setBandGain(2, treb);
      juce::AudioBuffer<float> in(2, N), out(2, N);
      fill(in);
      out = in; ts.process(out);
      return mag(out, hz) / std::max(mag(in, hz), 1e-9);
    };
    auto powerGain = [&](const char* id, float pres, float dens, double hz) {
      AmpHeadPowerTone pt;
      // Set the circuit + knobs BEFORE prepare(): prepare() SNAPS the live
      // coefficients to their targets (the ~5 ms anti-pop lerp in process()
      // only ramps LIVE moves), mirroring the real load path
      // (restoreFromValueTree snaps too). Preparing first left the live
      // coefficients at the noon-flat defaults while the lerp crawled toward
      // the targets -- it never converged inside this test's ~35 ms window
      // (N=2048, first 512 skipped), smearing every band gain toward flat.
      pt.setCircuit(id);
      pt.setPresence(pres); pt.setDensity(dens);
      pt.prepare(sr);
      juce::AudioBuffer<float> in(2, N), out(2, N);
      fill(in);
      out = in; pt.process(out);
      return mag(out, hz) / std::max(mag(in, hz), 1e-9);
    };
    auto eqGain = [&](float band0, double hz) {
      AmpHeadGraphicEq eq;
      eq.prepare(sr);
      eq.setBandGain(0, band0);
      juce::AudioBuffer<float> in(2, N), out(2, N);
      fill(in);
      out = in; eq.process(out);
      return mag(out, hz) / std::max(mag(in, hz), 1e-9);
    };
    // Look a circuit up by id (not a hardcoded index) so these behavioural
    // tests survive menu reordering.
    auto idxOf = [](const char* id) {
      for (int i = 0; i < AmpHeadToneStack::numToneStacks(); ++i)
        if (juce::String(AmpHeadToneStack::toneStack(i).id) == id) return i;
      return -1;
    };
    const int ukStack = idxOf("mars");  // "Brit 800" style
    const int tmbStack = idxOf("ftmb");  // TMB style

    {
      beginTest("tone stack: noon ~flat, knobs deviate, styles differ");
      // A real circuit (UK stack) at noon (all gains 5) is ~flat after the
      // relative-to-noon normalization. ukStack/tmbStack are id lookups (above).
      for (const double hz : {87.0, 523.0, 1201.0, 3109.0}) {
        const double g = stackGain(ukStack, 5, 5, 5, hz);
        expect(g > 0.7 && g < 1.4, "noon ~flat at " + juce::String(hz) + "Hz (gain " + juce::String(g, 3) + ")");
      }
      const double bassUp = stackGain(ukStack, 10, 5, 5, 87.0);
      const double bassDn = stackGain(ukStack, 0, 5, 5, 87.0);
      expect(bassUp > bassDn + 0.2, "bass up > bass down at 87Hz (up=" + juce::String(bassUp, 3) + " dn=" + juce::String(bassDn, 3) + ")");
      const double trebUp = stackGain(ukStack, 5, 5, 10, 7919.0);
      const double trebDn = stackGain(ukStack, 5, 5, 0, 7919.0);
      // The UK stack FMV treble control's net swing at 7.9 kHz (above its ~5 kHz
      // peak) is modest (~0.25 dB); the bar just needs to separate a live knob
      // (real swing) from a dead one (0).
      expect(trebUp > trebDn + 0.01, "treb up > treb down at 7.9k (up=" + juce::String(trebUp, 3) + " dn=" + juce::String(trebDn, 3) + ")");
      // Different circuits deviate differently from noon (bass up, at 87Hz).
      const double g13 = stackGain(ukStack, 10, 5, 5, 87.0);
      const double g1 = stackGain(tmbStack, 10, 5, 5, 87.0);
      expect(std::abs(g13 - g1) > 0.02, "UK stack vs TMB differ at 87Hz (" + juce::String(g13, 3) + " vs " + juce::String(g1, 3) + ")");
    }
    {
      beginTest("graphic EQ: boosting a band raises that band");
      const double base = eqGain(0.0f, 100.0);
      const double up = eqGain(10.0f, 100.0);
      expect(up > base + 0.5, "100Hz +10dB raises 100Hz (base=" + juce::String(base, 3) + " up=" + juce::String(up, 3) + ")");
    }
    {
      beginTest("presence/depth: presence boosts highs, depth boosts lows");
      // BIPOLAR law (spec spc-1796756051529-13710): both knobs at noon (5,5)
      // are FLAT (identity biquads); below 5 cuts, above 5 boosts. The flat
      // baseline is therefore (5,5) -- the old (0,0) "baseline" is a FULL
      // CUT, not flat -- so each case moves ONE knob off noon against it.
      const double hi = powerGain("mars", 10.0f, 5.0f, 7919.0);
      const double h0 = powerGain("mars", 5.0f, 5.0f, 7919.0);
      expect(hi > h0 + 0.2, "presence boost (5->10) lifts 7.9k (boost=" + juce::String(hi, 3) + " flat=" + juce::String(h0, 3) + ")");
      const double lo = powerGain("mars", 5.0f, 10.0f, 87.0);
      const double l0 = powerGain("mars", 5.0f, 5.0f, 87.0);
      expect(lo > l0 + 0.1, "depth boost (5->10) lifts 87Hz (boost=" + juce::String(lo, 3) + " flat=" + juce::String(l0, 3) + ")");
    }
    {
      beginTest("tone stack switch: crossfade keeps the output continuous (no click)");
      // A sustained mid tone so the IIR accumulates real state, then switch the
      // style mid-stream. The crossfade must keep the sample-to-sample delta
      // small (no click) - an instant coefficient swap + state reset would jump
      // the output. A 1201Hz 0.5 tone has a natural per-sample delta of ~0.085;
      // a click would exceed 0.25.
      AmpHeadToneStack ts;
      ts.prepare(sr);
      ts.setStyle(ukStack);  // UK stack (Brit 800)
      ts.setBandGain(0, 8.0f);  // bass up (off-noon) so the gain change is real
      const int n1 = 4096;
      auto tone = [](int i) {
        const double t = (double)i / sr;
        return 0.5f * (float)std::sin(2.0 * juce::MathConstants<double>::pi * 1201.0 * t);
      };
      juce::AudioBuffer<float> inA(1, n1), outA(1, n1);
      for (int i = 0; i < n1; ++i) inA.setSample(0, i, tone(i));
      outA = inA;
      ts.process(outA);  // settle (UK stack)
      ts.setStyle(tmbStack);  // switch to TMB -> the crossfade starts here
      juce::AudioBuffer<float> inB(1, 4096), outB(1, 4096);
      for (int i = 0; i < 4096; ++i) inB.setSample(0, i, tone(n1 + i));
      outB = inB;
      ts.process(outB);  // the crossfade runs through the first ~20 ms
      const double switchDelta = std::abs((double)outB.getSample(0, 0) - (double)outA.getSample(0, n1 - 1));
      double peak = 0.0;
      for (int i = 1; i < 1200; ++i)
        peak = std::max(peak, std::abs((double)outB.getSample(0, i) - (double)outB.getSample(0, i - 1)));
      expect(switchDelta < 0.25, "switch point is continuous (delta " + juce::String(switchDelta, 4) + ")");
      expect(peak < 0.25, "crossfade window is click-free (peak delta " + juce::String(peak, 4) + ")");
    }
    {
      beginTest("every tonestack is stable at every knob position");
      // The user's demand: test EACH tonestack to make sure it ACTUALLY works. An
      // unstable filter (a pole outside the unit circle from the relative-to-noon
      // ratio) blows up to ~1e18 on any input with energy; a stable one stays
      // bounded (peak well under 100 on the 7-sine test tone). The module's stability
      // gate (pole-location pre-check + long impulse test, with a raw-voice fallback)
      // must keep every circuit bounded at every knob position.
      int checked = 0;
      for (int style = 1; style < AmpHeadToneStack::kNumStyles; ++style) {  // skip Generic (0)
        for (const float g : {0.0f, 2.5f, 5.0f, 7.5f, 10.0f}) {
          for (int band = 0; band < 3; ++band) {
            AmpHeadToneStack ts;
            ts.prepare(sr);
            ts.setStyle(style);
            ts.setBandGain(0, band == 0 ? g : 5.0f);
            ts.setBandGain(1, band == 1 ? g : 5.0f);
            ts.setBandGain(2, band == 2 ? g : 5.0f);
            juce::AudioBuffer<float> in(1, N), out(1, N);
            fill(in);
            out = in;
            ts.process(out);
            double peak = 0.0;
            for (int i = 0; i < N; ++i)
              peak = std::max(peak, std::abs((double)out.getSample(0, i)));
            expect(std::isfinite(peak) && peak < 100.0,
                   "style " + juce::String(style) + " band " + juce::String(band) + " gain " +
                       juce::String(g) + " peak=" + juce::String(peak, 1));
            ++checked;
          }
        }
      }
      expect(checked == (AmpHeadToneStack::kNumStyles - 1) * 15,
             "checked all " + juce::String(checked) + " circuit/knob combinations");
    }
    {
      beginTest("activeBands() masks match empirical knob sweep");
      // For each circuit, sweep each knob 0->1 and check if the 1kHz response
      // changes >0.1%. The resulting mask must match activeBands().
      auto magAt = [](AmpHeadToneStack& ts, double hz) {
        juce::AudioBuffer<float> in(1, N), out(1, N);
        fill(in);
        out = in; ts.process(out);
        return mag(out, hz);
      };
      int maskFailures = 0;
      for (int style = 1; style < AmpHeadToneStack::kNumStyles; ++style) {
        const int expected = AmpHeadToneStack::activeBands(style);
        int empirical = 0;
        for (int k = 0; k < 3; ++k) {
          AmpHeadToneStack ts0, ts1;
          ts0.prepare(sr); ts1.prepare(sr);
          ts0.setStyle(style); ts1.setStyle(style);
          for (int b = 0; b < 3; ++b) {
            ts0.setBandGain(b, b == k ? 0.0f : 5.0f);
            ts1.setBandGain(b, b == k ? 10.0f : 5.0f);
          }
          // Measure at multiple frequencies — bass affects low Hz, treb affects high Hz.
          bool changed = false;
          for (const double hz : {87.0, 523.0, 2000.0, 7919.0}) {
            const double m0 = magAt(ts0, hz);
            const double m1 = magAt(ts1, hz);
            const double rel = std::abs(m0 - m1) / (std::abs(m0) + 1e-12);
            if (rel > 0.0001) { changed = true; break; }
          }
          if (changed) empirical |= (1 << k);
        }
        if (empirical != expected) {
          ++maskFailures;
          expect(false, "style " + juce::String(style) + " (" +
                         juce::String(AmpHeadToneStack::toneStack(style).id) +
                         ") activeBands=" + juce::String(expected) +
                         " but empirical=" + juce::String(empirical));
        }
      }
      expect(maskFailures == 0, "all " + juce::String(AmpHeadToneStack::kNumStyles - 1) +
                                     " activeBands masks match the knob sweep");
    }
  }
};

NamAmpDspTests namAmpDspTests;  // registers the test at startup (constructor auto-adds it)

int runSelfTests() {
  // Preserve the last test reached if a native assertion or crash prevents
  // the final report (GUI applications otherwise only write debugger output).
  struct ReportingRunner : juce::UnitTestRunner {
    void logMessage(const juce::String& message) override { std::cout << message << std::endl; }
  } runner;
  runner.setAssertOnFailure(false);
  help::observeAnnouncements([](const juce::String& text) { announcementLog().add(text); });
  const auto filter = juce::SystemStats::getEnvironmentVariable("T3K_UI_TEST_FILTER", "");
  if (filter.isEmpty()) runner.runTestsInCategory("ui");
  else {
    juce::Array<juce::UnitTest*> selected;
    for (auto* test : juce::UnitTest::getAllTests())
      if (test->getCategory() == "ui" && test->getName().containsIgnoreCase(filter)) selected.add(test);
    if (selected.isEmpty()) { std::cout << "No UI tests match the filter" << std::endl; return 1; }
    runner.runTests(selected);
  }
  int failures = 0;
  for (int i = 0; i < runner.getNumResults(); ++i) {
    const auto* r = runner.getResult(i);
    failures += r->failures;
    std::cout << r->unitTestName << " / " << r->subcategoryName << ": " << r->passes << " passed, " << r->failures
              << " failed" << std::endl;
    for (const auto& m : r->messages) std::cout << "  " << m << std::endl;
  }
  return failures == 0 ? 0 : 1;
}

}  // namespace t3k::ui::testbed
