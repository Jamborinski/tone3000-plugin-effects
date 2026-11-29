#include "AddTile.h"

#include "GalleryGeometry.h"
#include "core/Help.h"
#include "core/Icons.h"
#include "core/CustomIcons.h"
#include "core/Paint.h"
#include "core/Theme.h"

namespace t3k::ui {

namespace {
// The add-menu rows show the family artwork (single-tone tint of the label
// colour); wave keeps its Lucide dot. Icons are referenced by fully-qualified
// audio_icons::k* / custom_icons::kFx* names.
}  // namespace

AddTile::Routing AddTile::routingFor(int index, int count) {
  if (count <= 1) return Routing::none;
  if (index == 0) return Routing::right;
  if (index == count - 1) return Routing::left;
  return Routing::both;
}

AddTile::AddTile(Services& services, std::string blockId, int size)
    : GalleryTile(services, std::move(blockId), size) {
  setHelpText(help::text(help::Key::addTile));
  setTitle("Add Tone");
}

void AddTile::setRouting(Routing routing) {
  if (routing_ == routing) return;
  routing_ = routing;
  repaint();
}

void AddTile::setCanPaste(bool canPaste) { canPaste_ = canPaste; }

void AddTile::open() {
  if (onAdd) onAdd(blockId());
}

std::vector<ContextMenu::Item> AddTile::menuItems() {
  std::vector<ContextMenu::Item> items{
      {"Paste", Icon::ClipboardPaste, help::Key::pasteBlock,
       [this] { if (onPaste) onPaste(blockId()); }, /*disabled=*/!canPaste_},
  };
  if (onAddEffect) {
    // Categorized add menu (user-approved order): the 19 effect kinds sit in
    // SEVEN top-level submenus. New effects land in one of these categories
    // (keep the order: Utility, Delays, Reverb, Modulation, Dynamics, Drive,
    // Amp); a kind missing from every submenu is not addable.
    auto leaf = [this](const char* label, help::Key hk, const char* kind,
                       const char* svg = nullptr) {
      ContextMenu::Item it;
      it.label = label;
      it.help = hk;
      it.svg = svg;
      it.onSelect = [this, kind] { if (onAddEffect) onAddEffect(blockId(), kind); };
      return it;
    };

    ContextMenu::Item utility;
    utility.label = "Utility";
    utility.help = help::Key::addEffectsCatUtility;
    utility.submenu = {
        leaf("Wave", help::Key::addEffectWaveGen, "wave"),
        leaf("Volume", help::Key::addEffectVolume, "volume", audio_icons::kVolume),
    };
    items.push_back(std::move(utility));

    ContextMenu::Item delays;
    delays.label = "Delays";
    delays.help = help::Key::addEffectsCatDelays;
    delays.submenu = {
        leaf("Delay", help::Key::addEffectDelay, "delay", audio_icons::kDelay),
        // Studio Delay reuses the delay icon + help key (no dedicated icon
        // art); it is a delay block, just with a 17-mode modelled engine.
        leaf("Studio Delay", help::Key::addEffectDelay, "studioDelay",
             audio_icons::kDigitalDelay),
        // BBD Delay: the analog bucket-brigade delay (dedicated kBbd art).
        leaf("BBD Delay", help::Key::addEffectBbdDelay, "bbdDelay", audio_icons::kBbd),
    };
    items.push_back(std::move(delays));

    ContextMenu::Item reverb;
    reverb.label = "Reverb";
    reverb.help = help::Key::addEffectsCatReverb;
    reverb.submenu = {
        leaf("Reverb", help::Key::addEffectReverb, "reverb", audio_icons::kReverb),
        // Spring Reverb reuses the reverb icon + help key; dedicated ocean-wave
        // art for Ocean, no dedicated art yet for Spring/Retro.
        leaf("Spring Reverb", help::Key::addEffectReverb, "springReverb",
             custom_icons::kFxSpringReverb),
        leaf("Ocean Reverb", help::Key::addEffectReverb, "oceanReverb",
             custom_icons::kFxOceanReverb),
        leaf("Convolver", help::Key::addEffectConvolution, "convolution",
             audio_icons::kConvolution),
        // Retro Reverb reuses the reverb icon + its own help key.
        leaf("Retro Reverb", help::Key::addEffectRetroReverb, "retroreverb",
             audio_icons::kReverb),
        // Studio Reverb reuses the reverb icon + its own help key.
        leaf("Studio Reverb", help::Key::addEffectStudioReverb, "studioreverb",
             audio_icons::kReverb),
    };
    items.push_back(std::move(reverb));

    ContextMenu::Item modulation;
    modulation.label = "Modulation";
    modulation.help = help::Key::addEffectsCatModulation;
    modulation.submenu = {
        leaf("Chorus", help::Key::addEffectChorus, "chorus", audio_icons::kChorus),
        leaf("Tremolo", help::Key::addEffectTremolo, "tremolo", audio_icons::kTremolo),
    };
    items.push_back(std::move(modulation));

    ContextMenu::Item dynamics;
    dynamics.label = "Dynamics";
    dynamics.help = help::Key::addEffectsCatDynamics;
    dynamics.submenu = {
        leaf("Compressor", help::Key::addEffectCompressor, "compressor",
             audio_icons::kCompressor),
        // FET Compressor: the FET-style FET feedback comp (reuses the
        // FET-compressor icon from the COMP's FET mode).
        leaf("FET Compressor", help::Key::addEffectFetCompressor, "fetCompressor",
             audio_icons::kFetCompressor),
        // Studio Compressor reuses the compressor icon + its own help key.
        leaf("Studio Compressor", help::Key::addEffectStudioCompressor,
             "studioCompressor", audio_icons::kCompressor),
    };
    items.push_back(std::move(dynamics));

    ContextMenu::Item drive;
    drive.label = "Drive";
    drive.help = help::Key::addEffectsCatDrive;
    // Overdrive reuses the distortion icon + its own help key (the 12-pedal
    // drive multimeter; no dedicated icon art yet).
    drive.submenu = {
        leaf("Overdrive", help::Key::addEffectOverdrive, "overdrive",
             custom_icons::kFxOverdrive),
    };
    items.push_back(std::move(drive));

    ContextMenu::Item amp;
    amp.label = "Amp";
    amp.help = help::Key::addEffectsCatAmp;
    amp.submenu = {
        {"NAM Amp", Icon::Circle, help::Key::addEffectNamAmp,
         [this] { if (onAddEffect) onAddEffect(blockId(), "namamp"); }},
        leaf("Cabinet", help::Key::addEffectCabinet, "cabinet",
             audio_icons::kConvolution),
    };
    items.push_back(std::move(amp));
  }
  for (auto& item : localLoadItems()) items.push_back(std::move(item));
  return items;
}

void AddTile::paint(juce::Graphics& g) {
  const auto box = getLocalBounds().toFloat();
  const bool armed = dropArmed();
  paint::fill(g, box, gallery::kTileCorner, theme::kSurfaceRaised);
  paint::dashedBorder(g, box, gallery::kTileCorner,
                      armed ? gallery::kFileDropBorder : gallery::kAddTileBorder,
                      gallery::kAddTileBorderWidth);

  if (armed) {
    const float s = gallery::kFileDropGlyphSize;
    Icons::draw(g, Icon::Upload, box.withSizeKeepingCentre(s, s), theme::kGray);
    return;
  }

  const int size = tileSize();
  const int icon = gallery::plusIconSize(size);
  // Routing lines are anchored inside the border (absolute children position
  // against the padding box), so the run to the plus ring is a border-width
  // shorter than measured from the tile's outer edge.
  if (!travelling() && routing_ != Routing::none) {
    const float run = size / 2.0f - icon / 2.0f + gallery::plusCircleInset(icon) -
                      gallery::kAddTileBorderWidth;
    const float y = box.getCentreY() - gallery::kLineWidth / 2;
    g.setColour(theme::kWhite);
    if (routing_ == Routing::left || routing_ == Routing::both)
      g.fillRect(juce::Rectangle<float>(gallery::kAddTileBorderWidth, y, run, gallery::kLineWidth));
    if (routing_ == Routing::right || routing_ == Routing::both)
      g.fillRect(juce::Rectangle<float>(box.getRight() - gallery::kAddTileBorderWidth - run, y, run,
                                        gallery::kLineWidth));
  }
  Icons::draw(g, Icon::PlusCircle, box.withSizeKeepingCentre(icon, icon), theme::kWhite,
              /*strokeWidth=*/1.0f);
}

}  // namespace t3k::ui
