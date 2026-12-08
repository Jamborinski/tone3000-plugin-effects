#include "MenuRow.h"

#include "core/Fonts.h"
#include "core/Paint.h"
#include "core/Theme.h"

namespace t3k::ui {

MenuRow::MenuRow(const juce::String& label, std::optional<Icon> icon, Metrics metrics)
    : Clickable(label),
      label_(label),
      icon_(icon),
      metrics_(metrics),
      labelColour_(theme::kWhite) {
  setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

MenuRow::MenuRow(const juce::String& label, const char* svg, Metrics metrics)
    : Clickable(label),
      label_(label),
      svg_(svg),
      metrics_(metrics),
      labelColour_(theme::kWhite) {
  setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void MenuRow::setLabelColour(juce::Colour colour) {
  labelColour_ = colour;
  repaint();
}

void MenuRow::setGlyph(const char* svg) {
  glyph_ = svg;
  repaint();
}

void MenuRow::setDisabledLook(bool disabled) {
  disabledLook_ = disabled;
  repaint();
}

void MenuRow::setHasSubmenu(bool on) {
  if (hasSubmenu_ == on) return;
  hasSubmenu_ = on;
  repaint();
}

void MenuRow::setSelected(bool on) {
  if (selected_ == on) return;
  selected_ = on;
  repaint();
}

void MenuRow::mouseEnter(const juce::MouseEvent& e) {
  (void)e;
  if (hovered_) return;
  hovered_ = true;
  repaint();
  if (onHover) onHover(true);
}

void MenuRow::mouseExit(const juce::MouseEvent& e) {
  (void)e;
  if (!hovered_) return;
  hovered_ = false;
  repaint();
  if (onHover) onHover(false);
}

int MenuRow::preferredWidth() const {
  const int text = juce::roundToInt(Fonts::width(Fonts::sans(metrics_.fontPx), label_));
  return metrics_.padX * 2 + (icon_ || svg_ ? metrics_.icon + metrics_.gap : 0) + text;
}

void MenuRow::paintButton(juce::Graphics& g, bool, bool) {
  auto box = getLocalBounds();
  if (selected_ && isEnabled() && !disabledLook_)
    // The click-to-pin highlight: persistent (pointer-independent) and
    // slightly stronger than the hover fill below.
    paint::fill(g, box.toFloat(), 8.0f, juce::Colours::white.withAlpha(0.12f));
  else if (hovered_ && isEnabled() && !disabledLook_)
    // The hover fill is driven from the explicit hovered_ flag (set in
    // mouseEnter/mouseExit), NEVER from the `highlighted`/down parameters
    // (juce::Button's internal over/down state, which sticks after a click
    // because this class's enter/exit overrides swallow the base handlers
    // — painting from it left a residual fill on a row the pointer had left).
    paint::fill(g, box.toFloat(), 8.0f, juce::Colours::white.withAlpha(0.08f));

  const float alpha = disabledLook_ ? theme::kDisabledOpacity : 1.0f;
  if (glyph_ != nullptr) {
    const int size = metrics_.icon + 4;
    Icons::draw(g, glyph_, box.withSizeKeepingCentre(size, size).toFloat(), labelColour_.withMultipliedAlpha(alpha));
    return;
  }
  auto content = box.reduced(metrics_.padX, 0);
  if (icon_ || svg_) {
    const auto iconBox =
        content.removeFromLeft(metrics_.icon).withSizeKeepingCentre(metrics_.icon, metrics_.icon);
    if (svg_ != nullptr)
      Icons::drawTinted(g, svg_, iconBox.toFloat(), labelColour_.withMultipliedAlpha(alpha));
    else
      Icons::draw(g, *icon_, iconBox.toFloat(), labelColour_.withMultipliedAlpha(alpha));
    content.removeFromLeft(metrics_.gap);
  }
  paint::text(g, label_, content, Fonts::sans(metrics_.fontPx),
              labelColour_.withMultipliedAlpha(alpha));
  if (hasSubmenu_) {
    // A ">" chevron in the row's right padding (the same inset as the text's
    // left padding, so it sits comfortably inside the panel edge):
    // this row opens a submenu.
    g.setColour(labelColour_.withMultipliedAlpha(alpha));
    juce::Path chevron;
    const auto c = box.withTrimmedRight(metrics_.padX).withTrimmedLeft(metrics_.padX);
    const float cx = c.getRight() - 5.0f;
    const float cy = c.getCentreY();
    chevron.startNewSubPath(cx - 3.0f, cy - 4.5f);
    chevron.lineTo(cx + 1.5f, cy);
    chevron.lineTo(cx - 3.0f, cy + 4.5f);
    g.strokePath(chevron, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved,
                                               juce::PathStrokeType::rounded));
  }
}

}  // namespace t3k::ui
