#include "ContextMenu.h"

#include "core/Paint.h"
#include "core/Theme.h"

namespace t3k::ui {

ContextMenu::ContextMenu(std::vector<Item> items, int columns, int colWidth) {
  columns_ = columns > 1 ? columns : 1;
  colWidth_ = colWidth > 0 ? colWidth : kWidth;
  // Upstream glyph-only menus (the gallery routing menu's rows are pictures):
  // the panel — and so every row, which resized() lays out at colWidth_ — is
  // as narrow as the glyphs.
  bool glyphsOnly = !items.empty();
  for (const auto& item : items)
    if (item.glyph == nullptr)
      glyphsOnly = false;
  if (glyphsOnly)
    colWidth_ = kGlyphRowWidth;
  for (auto& item : items)
    addRow(std::move(item), MenuRow::kContext);
  rowsPerCol_ = (static_cast<int>(rows_.size()) + columns_ - 1) / columns_;
  const int inner = MenuRow::kContext.height * rowsPerCol_;
  const int wide = columns_ * colWidth_ + (columns_ - 1) * kColGap;
  setSize(wide, kBorder * 2 + kPad * 2 + inner);
}

ContextMenu::ContextMenu(std::vector<Column> columns, int colWidth,
                         MenuRow::Metrics metrics) {
  colWidth_ = colWidth > 0 ? colWidth : kWidth;
  const int rowH = metrics.height;
  int x = 0;
  int maxH = 0;
  for (auto& col : columns) {
    int y = 0;
    if (col.header.isNotEmpty()) {
      addHeaderRow(col.header, metrics);
      rowBoxes_.push_back({x, 0, colWidth_, rowH});
      y = rowH;
    }
    for (auto& item : col.items) {
      addRow(std::move(item), metrics);
      rowBoxes_.push_back({x, y, colWidth_, rowH});
      y += rowH;
    }
    if (y > maxH) maxH = y;
    x += colWidth_ + kColGap;
  }
  const int n = static_cast<int>(columns.size());
  const int wide = n > 0 ? n * colWidth_ + (n - 1) * kColGap : 0;
  setSize(wide, kBorder * 2 + kPad * 2 + maxH);
}

int ContextMenu::addRow(Item item, MenuRow::Metrics metrics) {
  auto row = item.svg != nullptr
                 ? std::make_unique<MenuRow>(item.label, item.svg, metrics)
                 : std::make_unique<MenuRow>(item.label, item.icon, metrics);
  if (item.glyph != nullptr)
    row->setGlyph(item.glyph);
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
    // A click PINS the row: the pinned row keeps its submenu open and its
    // persistent selected highlight no matter where the pointer goes, and
    // hovering other categories no longer opens/replaces it — a click on a
    // different row is the only way to move the pin. A second click on the
    // pinned row UNPINS (closes the submenu, clears the highlight) and
    // drops the armed open intent, so a lingering pointer does not
    // re-open it. A 400 ms hover on an UNPINNED row opens it too
    // (timerCallback -> openSubmenu, same entry point) -- the hover path
    // never closes, it only opens or replaces.
    row->onClick = [this, rowPtr, i] {
      if (pinnedRow_ == i) {
        closeSubmenu();  // unpins (clears the highlight) too
        rowHovered(i, false);  // drop the armed open intent for this row
        return;
      }
      unpin();  // the old row (if any) is unpinned; its submenu closes
      pinnedRow_ = i;
      rowPtr->setSelected(true);
      openSubmenu(*rowPtr, i);
    };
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
  return i;
}

int ContextMenu::addHeaderRow(const juce::String& header, MenuRow::Metrics metrics) {
  auto row = std::make_unique<MenuRow>(header, std::optional<Icon>{}, metrics);
  row->setLabelColour(theme::kMuted);
  row->setDisabledLook(true);
  row->setEnabled(false);
  row->setMouseCursor(juce::MouseCursor::NormalCursor);
  // No onClick / onHover: a header is a non-interactive section label (no
  // submenu, so submenus_ stays parallel to rows_ with an empty slot).
  submenus_.push_back({});
  addAndMakeVisible(*row);
  rows_.push_back(std::move(row));
  return static_cast<int>(rows_.size()) - 1;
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
  // A leaf pick, an outside press, or Escape on the SUBMENU closes it AND
  // drops the parent's pin (the row's selected highlight goes with it):
  // back to the plain hover-intent state.
  menu->onDismiss = [this, index] {
    if (openRow_ == index) {
      openRow_ = -1;
      unpin();
    }
  };
  // The row's box in the overlay's own space: the source is the ROW itself
  // (not the menu), so the row's offset WITHIN the menu is included. Using
  // the menu here treated row.getLocalBounds() (0,0-origin, row-local) as if
  // it were already menu-local, anchoring every submenu on the menu's
  // top-left instead of the hovered row (the real-app top-alignment bug).
  const auto rowBox = overlay->getLocalArea(&row, row.getLocalBounds());
  const int w = menu->getWidth();
  const int x = rowBox.getRight() + w + 2 > overlay->getWidth()
                    ? rowBox.getX() - w - 2
                    : rowBox.getRight() + 2;
  // Centered vertically on the trigger row: the submenu's midpoint sits on
  // the row's centre (not top-aligned); openAt->placeAt keeps it inside the
  // overlay, so it clamps at the top/bottom edges.
  const int y = rowBox.getCentreY() - menu->getHeight() / 2;
  menu->openAt(*overlay, {x, y});
  submenu_ = std::move(menu);
  openRow_ = index;
}

void ContextMenu::closeSubmenu() {
  if (submenu_)
    submenu_.reset();
  openRow_ = -1;
  unpin();
}

void ContextMenu::unpin() {
  if (pinnedRow_ < 0) return;
  if (rows_[static_cast<size_t>(pinnedRow_)])
    rows_[static_cast<size_t>(pinnedRow_)]->setSelected(false);
  pinnedRow_ = -1;
}

void ContextMenu::rowHovered(int index, bool inside) {
  if (inside) {
    if (submenus_[index].empty()) return;
    // The pinned row owns the open submenu: hovering a DIFFERENT row does
    // nothing (no open, no replace, no close) — only a click moves the pin.
    if (pinnedRow_ >= 0 && index != pinnedRow_) return;
    // Arm this row's open intent; the old submenu (any category) is replaced
    // by openSubmenu when it fires. A submenu itself never closes on mouse-
    // exit: it stays up until a leaf pick, an outside press, Escape, or a
    // switch to a different category.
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

void ContextMenu::timerCallback() {
  if (timerMode_ != TimerMode::openIntent) return;
  const int i = intentRow_;
  timerMode_ = TimerMode::none;
  stopTimer();
  if (i >= 0 && i < static_cast<int>(rows_.size()) && !submenus_[i].empty())
    openSubmenu(*rows_[i], i);
}

void ContextMenu::paint(juce::Graphics& g) {
  const auto box = getLocalBounds().toFloat();
  paint::fill(g, box, theme::kPanelCorner, theme::kPanelBg);
  paint::border(g, box, theme::kPanelCorner, theme::kBorder);
}

void ContextMenu::resized() {
  auto area = contentBounds().reduced(kPad);
  const int rowH = MenuRow::kContext.height;
  if (!rowBoxes_.empty()) {
    // Family (Column) layout: each row carries its own precomputed box.
    for (size_t i = 0; i < rows_.size() && i < rowBoxes_.size(); ++i) {
      const RowBox& b = rowBoxes_[i];
      rows_[i]->setBounds(area.getX() + b.x, area.getY() + b.y, b.w, b.h);
    }
    return;
  }
  for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
    const int col = i / rowsPerCol_;
    const int r = i % rowsPerCol_;
    rows_[static_cast<size_t>(i)]->setBounds(
        area.getX() + col * (colWidth_ + kColGap), area.getY() + r * rowH,
        colWidth_, rowH);
  }
}

}  // namespace t3k::ui
