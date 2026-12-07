#include "CycleToggle.h"

#include "core/Fonts.h"
#include "core/Paint.h"
#include "core/Theme.h"

namespace t3k::ui {

CycleToggle::CycleToggle(std::vector<juce::String> labels, float fontPx, int cellPadX)
    : Clickable(), labels_(std::move(labels)), fontPx_(fontPx), cellPadX_(cellPadX) {
  // A momentary cycle button, not a toggle: every click fires onClick, which
  // advances the highlight (the studioReverb spaceToggle_ cycle pattern, but
  // with the whole strip as one painted target instead of a text label).
  setClickingTogglesState(false);
  setMouseCursor(juce::MouseCursor::PointingHandCursor);
  setSize(preferredWidth(), 26);
  onClick = [this] {
    if (labels_.empty()) return;
    selected_ = (selected_ + 1) % static_cast<int>(labels_.size());
    repaint();
    if (onCycle) onCycle(selected_);
  };
}

float CycleToggle::cellWidth(int i) const {
  const auto font = Fonts::mono(fontPx_);
  return juce::roundToInt(Fonts::width(font, labels_[static_cast<size_t>(i)])) + 2 * cellPadX_;
}

int CycleToggle::preferredWidth() const {
  int w = 0;
  for (int i = 0; i < static_cast<int>(labels_.size()); ++i) w += juce::roundToInt(cellWidth(i));
  return w;
}

void CycleToggle::setSelected(int index) {
  if (index < 0 || index >= static_cast<int>(labels_.size())) return;
  if (selected_ == index) return;
  selected_ = index;
  repaint();
}

// The track clips its labels to the rounded corners (the SegmentedText
// language); the selected cell's label is white, the rest MUTED.
void CycleToggle::paintButton(juce::Graphics& g, bool, bool) {
  const auto box = getLocalBounds().toFloat();
  paint::fill(g, box, theme::kIconBoxRadius, theme::kSegmentedTrack);
  juce::Path clip;
  clip.addRoundedRectangle(box, theme::kIconBoxRadius);
  g.reduceClipRegion(clip);
  const auto font = Fonts::mono(fontPx_);
  float x = box.getX();
  for (int i = 0; i < static_cast<int>(labels_.size()); ++i) {
    const auto colour = i == selected_ ? theme::kWhite : theme::kMuted;
    const auto cell = juce::Rectangle<float>(x, box.getY(), cellWidth(i), box.getHeight());
    paint::capText(g, labels_[static_cast<size_t>(i)], cell, font, fontPx_, colour);
    x += cell.getWidth();
  }
}

}  // namespace t3k::ui