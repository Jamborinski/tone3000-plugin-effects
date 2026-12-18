#include "GrMeter.h"

#include <algorithm>

#include "core/MeterScale.h"
#include "core/Paint.h"
#include "core/Theme.h"

namespace t3k::ui {

namespace {
// Peak-hold decay: 0.5 dB per 50 ms tick = 10 dB/s, the classic GR-meter
// recovery pace (fast enough to clear a transient, slow enough to read).
constexpr float kPeakDecayPerTick = 0.5f;
constexpr int kPeakTickMs = 50;
constexpr float kLabelWidth = 20.0f;  // the "GR" tag left of the bar
constexpr float kBarHeight = 8.0f;
}  // namespace

GrMeter::GrMeter(MeterStore& meters, juce::String id)
    : meters_(meters), id_(std::move(id)) {
  setAccessible(false);  // a passive readout: no interaction, no focus stop
  meters_.addListener(this);
  sync();
  // The peak-decay tick is a no-op while the needle is at its own peak, so
  // it can simply run for the component's life (50 ms, one compare idle).
  startTimer(kPeakTickMs);
}

GrMeter::~GrMeter() {
  stopTimer();
  meters_.removeListener(this);
}

void GrMeter::meterChanged(const juce::String& id) {
  if (id == id_)
    sync();
}

void GrMeter::sync() {
  // An id the backend never shipped reads the store's -60 floor; the amount
  // domain is >= 0, so that collapses to idle.
  const float raw = meters_.level(id_);
  float next;
  if (peakScale_) {
    // dBFS level (the C-1 peak id): the -60 floor IS silence; map it onto the
    // 0..kMaxAmountDb amount domain the bar + peak tick already render.
    next = raw <= MeterStore::kFloorDb
               ? 0.0f
               : std::clamp(raw + kMaxAmountDb, 0.0f, kMaxAmountDb);
  } else {
    next = raw > MeterStore::kFloorDb ? std::clamp(raw, 0.0f, kMaxAmountDb) : 0.0f;
  }
  if (juce::exactlyEqual(next, amount_) && juce::exactlyEqual(peak_, std::max(next, peak_)))
    return;
  amount_ = next;
  peak_ = std::max(amount_, peak_);
  repaint();
}

void GrMeter::timerCallback() {
  if (peak_ <= amount_ + 0.001f)
    return;
  peak_ = std::max(amount_, peak_ - kPeakDecayPerTick);
  repaint();
}

void GrMeter::paint(juce::Graphics& g) {
  const float W = static_cast<float>(getWidth());
  const float H = static_cast<float>(getHeight());

  paint::text(g, peakScale_ ? "PK" : "GR", juce::Rectangle<int>(0, 0, (int)kLabelWidth, (int)H),
              juce::Font(9.0f, juce::Font::bold), theme::kMuted,
              juce::Justification::centredLeft);

  const float barX = kLabelWidth + 2.0f;
  const float barW = std::max(0.0f, W - barX);
  const float barY = (H - kBarHeight) / 2.0f;
  auto track = juce::Rectangle<float>(barX, barY, barW, kBarHeight);

  // Track: the segmented-control recess the tile family already uses.
  paint::fill(g, track, kBarHeight / 2.0f, theme::kSegmentedTrack);

  const float unit = std::clamp(amount_ / kMaxAmountDb, 0.0f, 1.0f);
  if (unit > 0.0f) {
    auto fillBox = track.withWidth(std::max(kBarHeight, track.getWidth() * unit));
    paint::fill(g, fillBox, kBarHeight / 2.0f, meter::gradientColour(unit));
  }

  // Peak-hold tick: a hairline white mark at the held peak, only while it
  // stands above the live needle.
  if (peak_ > amount_ + 0.25f) {
    const float px = barX + std::clamp(peak_ / kMaxAmountDb, 0.0f, 1.0f) * track.getWidth();
    g.setColour(theme::kWhite.withAlpha(0.9f));
    g.fillRect(juce::Rectangle<float>(std::clamp(px - 0.75f, barX, barX + barW - 1.5f),
                                      barY - 2.0f, 1.5f, kBarHeight + 4.0f));
  }
}

}  // namespace t3k::ui