// Right-click action sheet (TileMenu.tsx): a #141416 panel of icon + label
// rows in the shared dropdown style, opened at the click point (nudged 6px
// so the panel sits clearly past the cursor tip). Dismissed on outside
// press, Escape, or picking a row.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "MenuRow.h"
#include "Popover.h"
#include "core/Help.h"

namespace t3k::ui {

class ContextMenu : public Popover, private juce::Timer {
public:
  struct Item {
    juce::String label;
    std::optional<Icon> icon;  // none: a text-only row
    help::Key help;
    std::function<void()> onSelect;
    bool disabled = false;
    // A CustomIcons.h glyph shown alone: the row has no visible words (its
    // hint carries them) and `label` is only its accessible name. A menu
    // whose rows all have one is as narrow as the glyphs. POSITIONAL order
    // matters: GalleryLane's routing rows initialise
    // {label, icon, help, onSelect, disabled, glyph} positionally — keep
    // glyph sixth.
    const char* glyph = nullptr;
    // Per-row hover text override; empty = the shared help::text(help).
    // Trailing with an empty default so aggregate call sites keep compiling.
    juce::String helpText;
    // Raw single-tone SVG (AudioIcons.h) in place of a Lucide icon; when set,
    // `icon` is ignored. Trailing so positional aggregate call sites keep
    // compiling -- set it via designated initialiser.
    const char* svg = nullptr;
    // Non-empty = a SUBMENU: clicking the row opens a nested ContextMenu of
    // these items instead of running `onSelect` (the add-tile's category
    // headers: Utility / Delays / Reverb / Modulation / Dynamics / Drive / Amp).
    std::vector<Item> submenu;
  };

  // A column in the family (multi-column with headers) layout: an optional
  // section header row + its items. The header renders as a muted,
  // non-interactive row above the column's items.
  struct Column {
    juce::String header;
    std::vector<Item> items;
  };

  static constexpr int kWidth = 148;
  static constexpr int kGlyphRowWidth = 44;
  static constexpr int kPad = 6;
  // Visual-px nudge past the cursor tip.
  static constexpr int kCursorOffset = 6;
  // Gap between columns in the multi-column layout.
  static constexpr int kColGap = 4;
  // A submenu opens on its category row after this much uninterrupted hover
  // (hover intent — a passing pointer doesn't flicker the panel open).
  static constexpr int kHoverIntentMs = 400;

  // `columns` > 1 renders the rows in a grid (left column first, then the
  // next); `colWidth` is each column's width (default kWidth).
  explicit ContextMenu(std::vector<Item> items, int columns = 1,
                       int colWidth = kWidth);
  // The family layout: one column per `Column`, each with an optional section
  // header row above its items (side by side). `colWidth` is each column's
  // width (default kWidth); `metrics` is the row metrics (default kContext --
  // the mode menu passes kContextTight to fit 8 columns in the 7-column width).
  explicit ContextMenu(std::vector<Column> columns, int colWidth = kWidth,
                       MenuRow::Metrics metrics = MenuRow::kContext);
  ~ContextMenu() override;

  // Open with the top-left just past `point` (in `context` coordinates).
  void openAtPoint(juce::Component& context, juce::Point<int> point);

  void paint(juce::Graphics& g) override;
  void resized() override;

protected:
  void timerCallback() override;

private:
  // Open this item's nested menu to the right of its row (flipping left when
  // it would run past the overlay's edge).
  void openSubmenu(MenuRow& row, int index);
  void closeSubmenu();
  // Drop the click-to-pin state (idempotent): clears the row's persistent
  // selected highlight. A leaf pick, an outside press, or Escape on the
  // submenu closes it AND unpins.
  void unpin();
  // A submenu row's pointer enter/exit: the hover-intent open + the re-arm
  // bookkeeping (a click stays the primary open path).
  void rowHovered(int index, bool inside);
  void submenuHovered(bool inside);

  std::vector<std::unique_ptr<MenuRow>> rows_;
  // Parallel to rows_: each row's submenu items (empty = no submenu).
  std::vector<std::vector<Item>> submenus_;
  int columns_ = 1;
  int colWidth_ = kWidth;
  int rowsPerCol_ = 0;
  // Per-row box for the family (Column) layout; empty = the legacy grid
  // (resized() computes it from rowsPerCol_). Parallel to rows_.
  struct RowBox { int x = 0; int y = 0; int w = 0; int h = 0; };
  std::vector<RowBox> rowBoxes_;
  // Shared row-building for both constructors (returns the new row's index).
  int addRow(Item item, MenuRow::Metrics metrics);
  int addHeaderRow(const juce::String& header, MenuRow::Metrics metrics);
  // The row's open submenu (one at a time); kept alive by the parent.
  std::unique_ptr<ContextMenu> submenu_;
  // Hover-intent / close-grace timer state (one timer, two modes).
  enum class TimerMode { none, openIntent };
  TimerMode timerMode_ = TimerMode::none;
  int intentRow_ = -1;
  int openRow_ = -1;
  // Click-to-pin: the category row whose submenu is locked open by a click
  // (-1 = nothing pinned; plain hover-intent behaviour applies). While
  // pinned, hovering other rows is inert — only a click moves the pin.
  int pinnedRow_ = -1;
};

}  // namespace t3k::ui
