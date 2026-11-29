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

class ContextMenu : public Popover {
public:
  struct Item {
    juce::String label;
    std::optional<Icon> icon;
    help::Key help;
    std::function<void()> onSelect;
    bool disabled = false;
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

  static constexpr int kWidth = 148;
  static constexpr int kPad = 6;
  // Visual-px nudge past the cursor tip.
  static constexpr int kCursorOffset = 6;
  // Gap between columns in the multi-column layout.
  static constexpr int kColGap = 4;

  // `columns` > 1 renders the rows in a grid (left column first, then the
  // next); `colWidth` is each column's width (default kWidth).
  explicit ContextMenu(std::vector<Item> items, int columns = 1,
                       int colWidth = kWidth);
  ~ContextMenu() override;

  // Open with the top-left just past `point` (in `context` coordinates).
  void openAtPoint(juce::Component& context, juce::Point<int> point);

  void paint(juce::Graphics& g) override;
  void resized() override;

private:
  // Open this item's nested menu to the right of its row (flipping left when
  // it would run past the overlay's edge).
  void openSubmenu(MenuRow& row, std::vector<Item> subs);

  std::vector<std::unique_ptr<MenuRow>> rows_;
  int columns_ = 1;
  int colWidth_ = kWidth;
  int rowsPerCol_ = 0;
  // The row's open submenu (one at a time); kept alive by the parent.
  std::unique_ptr<ContextMenu> submenu_;
};

}  // namespace t3k::ui
