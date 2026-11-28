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
    items.push_back({.label = "Delay", .icon = std::nullopt, .help = help::Key::addEffectDelay, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "delay"); }, .svg = audio_icons::kDelay});
    items.push_back({.label = "Chorus", .icon = std::nullopt, .help = help::Key::addEffectChorus, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "chorus"); }, .svg = audio_icons::kChorus});
    items.push_back({.label = "Tremolo", .icon = std::nullopt, .help = help::Key::addEffectTremolo, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "tremolo"); }, .svg = audio_icons::kTremolo});
    items.push_back({.label = "Compressor", .icon = std::nullopt, .help = help::Key::addEffectCompressor, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "compressor"); }, .svg = audio_icons::kCompressor});
    // FET Compressor: the FET-style FET feedback comp (reuses the FET-compressor
    // icon from the COMP's FET mode).
    items.push_back({.label = "FET Compressor", .icon = std::nullopt, .help = help::Key::addEffectFetCompressor, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "fetCompressor"); }, .svg = audio_icons::kFetCompressor});
    items.push_back({.label = "Reverb", .icon = std::nullopt, .help = help::Key::addEffectReverb, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "reverb"); }, .svg = audio_icons::kReverb});
    items.push_back({.label = "Convolver", .icon = std::nullopt, .help = help::Key::addEffectConvolution, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "convolution"); }, .svg = audio_icons::kConvolution});
    items.push_back({.label = "Cabinet", .icon = std::nullopt, .help = help::Key::addEffectCabinet, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "cabinet"); }, .svg = audio_icons::kConvolution});
    items.push_back({"NAM Amp", Icon::Circle, help::Key::addEffectNamAmp,
                     [this] { if (onAddEffect) onAddEffect(blockId(), "namamp"); }});
    items.push_back({"Wave", Icon::Circle, help::Key::addEffectWaveGen,
                     [this] { if (onAddEffect) onAddEffect(blockId(), "wave"); }});
    items.push_back({.label = "Volume", .icon = std::nullopt, .help = help::Key::addEffectVolume, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "volume"); }, .svg = audio_icons::kVolume});
    // Studio Delay reuses the delay icon + help key (no dedicated icon art);
    // it is a delay block, just with a 17-mode modelled engine.
    items.push_back({.label = "Studio Delay", .icon = std::nullopt, .help = help::Key::addEffectDelay, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "studioDelay"); }, .svg = audio_icons::kDigitalDelay});
    // BBD Delay: the analog bucket-brigade delay (dedicated kBbd art + its own
    // help key).
    items.push_back({.label = "BBD Delay", .icon = std::nullopt, .help = help::Key::addEffectBbdDelay, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "bbdDelay"); }, .svg = audio_icons::kBbd});
    // Overdrive reuses the distortion icon + its own help key (the 12-pedal
    // drive multimeter; no dedicated icon art yet).
    items.push_back({.label = "Overdrive", .icon = std::nullopt, .help = help::Key::addEffectOverdrive, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "overdrive"); }, .svg = custom_icons::kFxOverdrive});
    // Retro Reverb reuses the reverb icon + its own help key (the 6-program
    // modelled retro reverb; no dedicated icon art yet).
    items.push_back({.label = "Retro Reverb", .icon = std::nullopt, .help = help::Key::addEffectRetroReverb, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "retroreverb"); }, .svg = audio_icons::kReverb});
    // Studio Compressor reuses the compressor icon + its own help key (the
    // 8-character studio compressor; no dedicated icon art yet).
    items.push_back({.label = "Studio Compressor", .icon = std::nullopt, .help = help::Key::addEffectStudioCompressor, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "studioCompressor"); }, .svg = audio_icons::kCompressor});
    // Studio Reverb reuses the reverb icon + its own help key (the 24-voice
    // modelled studio reverb; no dedicated icon art yet).
    items.push_back({.label = "Studio Reverb", .icon = std::nullopt, .help = help::Key::addEffectStudioReverb, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "studioreverb"); }, .svg = audio_icons::kReverb});
    // Spring Reverb reuses the reverb icon + help key (the mechanical
    // spring-tank reverb; no dedicated icon art yet).
    items.push_back({.label = "Spring Reverb", .icon = std::nullopt, .help = help::Key::addEffectReverb, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "springReverb"); }, .svg = custom_icons::kFxSpringReverb});
    // Ocean Reverb reuses the reverb icon + help key (the 32-line FDN reverb;
    // dedicated ocean-wave art).
    items.push_back({.label = "Ocean Reverb", .icon = std::nullopt, .help = help::Key::addEffectReverb, .onSelect = [this] { if (onAddEffect) onAddEffect(blockId(), "oceanReverb"); }, .svg = custom_icons::kFxOceanReverb});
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
