#include "AddTile.h"

#include "GalleryGeometry.h"
#include "core/AddMenuCategories.h"
#include "core/AudioIcon.h"
#include "core/Help.h"
#include "core/Icons.h"
#include "core/Paint.h"
#include "core/Theme.h"

namespace t3k::ui {

namespace {
// The add-menu leaf's row copy: the full effect name (the node view's
// submenu uses the kind table's short labels instead). Icons render through
// nodeKindIcon (core/AudioIcon.h) — the same artwork the node square shows.
const char* addLeafLabel(const char* kind) {
  if (kind == "wave") return "Wave";
  if (kind == "volume") return "Volume";
  if (kind == "delay") return "Delay";
  if (kind == "studioDelay") return "Studio Delay";
  if (kind == "bbdDelay") return "BBD Delay";
  if (kind == "eptape") return "EP Tape";
  if (kind == "reverb") return "Reverb";
  if (kind == "springReverb") return "Spring Reverb";
  if (kind == "ampspring") return "Vintage Spring";
  if (kind == "oceanReverb") return "Ocean Reverb";
  if (kind == "convolution") return "Convolver";
  if (kind == "retroreverb") return "Retro Reverb";
  if (kind == "rackreverb") return "Rack Reverb";
  if (kind == "studioreverb") return "Studio Reverb";
  if (kind == "chorus") return "Chorus";
  if (kind == "tremolo") return "Tremolo";
  if (kind == "ampTremolo") return "Amp Tremolo";
  if (kind == "studioChorus") return "Studio Chorus";
  if (kind == "uniMod") return "Uni-Mod";
  if (kind == "vibrato") return "Vibrato";
  if (kind == "phaser") return "Phaser";
  if (kind == "autowah") return "Auto Wah";
  if (kind == "c1Chorus") return "C-1 Chorus";
  if (kind == "compressor") return "Compressor";
  if (kind == "fetCompressor") return "FET Compressor";
  if (kind == "studioCompressor") return "Studio Compressor";
  if (kind == "stress8") return "Stress-8";
  if (kind == "overdrive") return "Overdrive";
  if (kind == "imperator") return "Imperator";
  if (kind == "timotheos") return "Timotheos";
  if (kind == "echoBoost") return "Echo Boost";
  if (kind == "namamp") return "NAM Amp";
  return "Cabinet";
}
}  // namespace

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
    // Categorized add menu: the SEVEN top-level submenus come from the shared
    // table (core/AddMenuCategories.h) — the same tree the node view's
    // empty-slot menu builds. Keep the order: Utility, Delays, Reverb,
    // Modulation, Dynamics, Drive, Amp; a kind missing from every submenu is
    // not addable from either menu.
    for (const auto& cat : effectMenuCategories()) {
      ContextMenu::Item c;
      c.label = cat.label;
      c.help = cat.help;
      for (const auto& spec : cat.kinds) {
        ContextMenu::Item it;
        it.label = addLeafLabel(spec.kind);
        it.help = spec.help;
        it.svg = nodeKindIcon(spec.kind);
        it.onSelect = [this, kind = spec.kind] {
          if (onAddEffect) onAddEffect(blockId(), kind);
        };
        c.submenu.push_back(std::move(it));
      }
      items.push_back(std::move(c));
    }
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
