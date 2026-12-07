#include "CycleToggle.h"

#include "core/Fonts.h"
#include "core/Paint.h"
#include "core/Theme.h"

#include <algorithm>

namespace t3k::ui {

CycleToggle::CycleToggle(std::vector<juce::String> labels, float fontPx, int cellPadX)
    : Clickable(),
      labels_(std::move(labels)),
      fontPx_(fontPx),
      cellPadX_(cellPadX),
      cellW_([](const std::vector<juce::String>& labels, float fontPx, int padX) {
        const auto font = Fonts::mono(fontPx);
        int widest = 0;
        for (const auto& label : labels)
          widest = std::max(widest, juce::roundToInt(Fonts::width(font, label)));
        return static_cast<float>(widest) + 2 * padX;
      }(labels_, fontPx_, cellPadX_)) {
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

int CycleToggle::preferredWidth() const {
  return juce::roundToInt(labels_.size() * cellW_);
}

void CycleToggle::setSelected(int index) {
  if (index < 0 || index >= static_cast<int>(labels_.size())) return;
  if (selected_ == index) return;
  selected_ = index;
  repaint();
}

// The track clips its labels to the rounded corners (the SegmentedText
// language); every cell renders at the SAME uniform width (the widest
// label + padding), each label CENTERED in its cell, so the highlight box
// never changes size as the selection cycles. The SELECTED cell gets a
// brand-yellow highlight fill behind its label (the toggle on-state chrome:
// ChromeTextButton armed / SegmentedText armed style), with the dark
// foreground the toggles use on that fill, and the rest stay MUTED with no
// background.
void CycleToggle::paintButton(juce::Graphics& g, bool, bool) {
  const auto box = getLocalBounds().toFloat();
  paint::fill(g, box, theme::kIconBoxRadius, theme::kSegmentedTrack);
  juce::Path clip;
  clip.addRoundedRectangle(box, theme::kIconBoxRadius);
  g.reduceClipRegion(clip);
  const auto font = Fonts::mono(fontPx_);
  float x = box.getX();
  for (int i = 0; i < static_cast<int>(labels_.size()); ++i) {
    const bool selected = i == selected_;
    const auto cell = juce::Rectangle<float>(x, box.getY(), cellW_, box.getHeight());
    if (selected) paint::fill(g, cell, theme::kIconBoxRadius, theme::kBrandYellow);
    paint::capText(g, labels_[static_cast<size_t>(i)], cell, font, fontPx_,
                   selected ? theme::kBlack : theme::kMuted);
    x += cellW_;
  }
}

}  // namespace t3k::ui