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
    const int i = static_cast<int>(rows_.size());
    if (!item.submenu.empty()) {
      row->setHasSubmenu(true);
      auto* rowPtr = row.get();
      // A click opens the submenu (the primary path); a 400 ms hover on the
      // row does too (timerCallback -> openSubmenu, same entry point).
      row->onClick = [this, rowPtr, i] { openSubmenu(*rowPtr, i); };
      row->onHover = [this, i](bool inside) { rowHovered(i, inside); };
      submenus_.push_back(std::move(item.submenu));
    } else {
      row->onClick = [this, onSelect = std::move(item.onSelect)] {
        dismiss();
        if (onSelect) onSelect();
      };
      submenus_.push_back({});
    }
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

void ContextMenu::openSubmenu(MenuRow& row, int index) {
  auto* overlay = getParentComponent();
  if (overlay == nullptr) return;
  // The pointer may have already opened this row's submenu (click after
  // hover intent, or the intent firing under a click): keep the open one.
  if (index == openRow_ && submenu_ != nullptr) return;
  submenu_.reset();  // a different category row: the old menu goes
  auto menu = std::make_unique<ContextMenu>(submenus_[index]);
  // The row's box in the overlay's own space (both panels are sized in
  // overlay px before the adopted scale transform).
  const auto rowBox = overlay->getLocalArea(this, row.getLocalBounds());
  const int w = menu->getWidth();
  const int x = rowBox.getRight() + w + 2 > overlay->getWidth()
                    ? rowBox.getX() - w - 2
                    : rowBox.getRight() + 2;
  // Centered vertically on the trigger row: the submenu's midpoint sits on
  // the row's centre (not top-aligned); openAt->placeAt keeps it inside the
  // overlay, so it clamps at the top/bottom edges.
  const int y = rowBox.getCentreY() - menu->getHeight() / 2;
  // Inside the submenu: stay open; leaving it starts the close grace.
  menu->onHoverState = [this](bool inside) { submenuHovered(inside); };
  menu->openAt(*overlay, {x, y});
  submenu_ = std::move(menu);
  openRow_ = index;
}

void ContextMenu::closeSubmenu() {
  if (submenu_) {
    submenu_->onHoverState = nullptr;
    submenu_.reset();
  }
  openRow_ = -1;
  submenuHovered_ = false;
}

void ContextMenu::rowHovered(int index, bool inside) {
  if (inside) {
    if (submenus_[index].empty()) return;
    // A category row under the pointer keeps the panel family open: cancel
    // a close grace armed by the exit from an open submenu (a switch), then
    // arm this row's own intent. The old submenu is replaced by openSubmenu.
    if (timerMode_ == TimerMode::closeGrace) {
      timerMode_ = TimerMode::none;
      stopTimer();
    }
    intentRow_ = index;
    timerMode_ = TimerMode::openIntent;
    startTimer(kHoverIntentMs);
  } else if (intentRow_ == index) {
    intentRow_ = -1;
    if (timerMode_ == TimerMode::openIntent) {
      timerMode_ = TimerMode::none;
      stopTimer();
    }
  }
}

void ContextMenu::submenuHovered(bool inside) {
  if (inside) {
    submenuHovered_ = true;
    if (timerMode_ == TimerMode::closeGrace) {
      timerMode_ = TimerMode::none;
      stopTimer();
    }
  } else {
    submenuHovered_ = false;
    if (openRow_ >= 0) {
      timerMode_ = TimerMode::closeGrace;
      startTimer(kCloseGraceMs);
    }
  }
}

void ContextMenu::mouseEnter(const juce::MouseEvent& e) {
  (void)e;
  if (onHoverState) onHoverState(true);
}

void ContextMenu::mouseExit(const juce::MouseEvent& e) {
  (void)e;
  if (onHoverState) onHoverState(false);
}

void ContextMenu::timerCallback() {
  switch (timerMode_) {
    case TimerMode::openIntent: {
      const int i = intentRow_;
      timerMode_ = TimerMode::none;
      stopTimer();
      if (i >= 0 && i < static_cast<int>(rows_.size()) && !submenus_[i].empty())
        openSubmenu(*rows_[i], i);
      break;
    }
    case TimerMode::closeGrace:
      timerMode_ = TimerMode::none;
      stopTimer();
      if (!submenuHovered_) closeSubmenu();
      break;
    default:
      break;
  }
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
