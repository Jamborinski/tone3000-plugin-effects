#include "ContextMenu.h"

#include "core/Paint.h"
#include "core/Theme.h"

namespace t3k::ui {

ContextMenu::ContextMenu(std::vector<Item> items, int columns, int colWidth) {
  columns_ = columns > 1 ? columns : 1;
  colWidth_ = colWidth > 0 ? colWidth : kWidth;
  for (auto& item : items) {
    auto row = item.svg != nullptr
                   ? std::make_unique<MenuRow>(item.label, item.svg, MenuRow::kContext)
                   : std::make_unique<MenuRow>(item.label, item.icon, MenuRow::kContext);
    row->setHelpText(item.helpText.isNotEmpty() ? item.helpText
                               : help::text(item.help));
    if (item.disabled) {
      row->setLabelColour(theme::kMuted);
      row->setDisabledLook(true);
      row->setEnabled(false);
      row->setMouseCursor(juce::MouseCursor::NormalCursor);
    }
    row->onClick = [this, onSelect = std::move(item.onSelect)] {
      dismiss();
      if (onSelect) onSelect();
    };
    addAndMakeVisible(*row);
    rows_.push_back(std::move(row));
  }
  rowsPerCol_ = (static_cast<int>(rows_.size()) + columns_ - 1) / columns_;
  const int inner = MenuRow::kContext.height * rowsPerCol_;
  const int wide = columns_ * colWidth_ + (columns_ - 1) * kColGap;
  setSize(wide, kBorder * 2 + kPad * 2 + inner);
}

ContextMenu::~ContextMenu() = default;

void ContextMenu::openAtPoint(juce::Component& context, juce::Point<int> point) {
  openAt(context, point.translated(kCursorOffset, kCursorOffset));
}

void ContextMenu::paint(juce::Graphics& g) {
  const auto box = getLocalBounds().toFloat();
  paint::fill(g, box, theme::kPanelCorner, theme::kPanelBg);
  paint::border(g, box, theme::kPanelCorner, theme::kBorder);
}

void ContextMenu::resized() {
  auto area = contentBounds().reduced(kPad);
  const int rowH = MenuRow::kContext.height;
  for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
    const int col = i / rowsPerCol_;
    const int r = i % rowsPerCol_;
    rows_[static_cast<size_t>(i)]->setBounds(
        area.getX() + col * (colWidth_ + kColGap), area.getY() + r * rowH,
        colWidth_, rowH);
  }
}

}  // namespace t3k::ui
