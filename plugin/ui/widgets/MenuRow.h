// Dropdown row: optional icon + 14px label, rounded hover fill (AccountMenu.tsx
// and TileMenu.tsx share this look).
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <optional>

#include "core/Icons.h"
#include "widgets/Clickable.h"

namespace t3k::ui {

class MenuRow : public Clickable {
public:
  struct Metrics {
    int height;
    int padX;
    int gap;  // icon ↔ label
    int icon;
    float fontPx;
  };
  // Account dropdown: padding 10px 12px, gap 12px, icon 18, font 14 → 38px.
  static constexpr Metrics kDropdown{38, 12, 12, 18, 14};
  // Tile / lane context menus: padding 9px 12px, icon 16, font 13 → 34px.
  static constexpr Metrics kContext{34, 12, 12, 16, 13};
  static constexpr int kHeight = kDropdown.height;

  MenuRow(const juce::String& label, std::optional<Icon> icon, Metrics metrics = kDropdown);
  // Raw single-tone custom SVG (CustomIcons.h / AudioIcons.h) instead of a
  // Lucide icon; tinted with the label colour like the icon path.
  MenuRow(const juce::String& label, const char* svg, Metrics metrics = kDropdown);

  void setLabelColour(juce::Colour colour);
  void setDisabledLook(bool disabled);
  // A submenu marker (a ">" chevron at the row's right edge) for rows that
  // open a nested menu instead of acting (the add-tile's category headers).
  void setHasSubmenu(bool on);
  // A persistent selected highlight (the context menu's click-to-pin state):
  // painted independent of the pointer, slightly stronger than the hover
  // fill. JUCE's buttonState is hover-driven, so the pin carries its own
  // explicit flag.
  void setSelected(bool on);
  bool isSelected() const { return selected_; }
  // Pointer enter/exit on this row (the parent menu's hover-intent hook for
  // submenu rows).
  std::function<void(bool)> onHover;
  // Width the row wants for its content (icon + gap + label + padding).
  int preferredWidth() const;

  void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

protected:
  void mouseEnter(const juce::MouseEvent& e) override;
  void mouseExit(const juce::MouseEvent& e) override;

private:
  juce::String label_;
  std::optional<Icon> icon_;
  const char* svg_ = nullptr;
  Metrics metrics_;
  juce::Colour labelColour_;
  bool disabledLook_ = false;
  bool hasSubmenu_ = false;
  bool selected_ = false;
};

}  // namespace t3k::ui
