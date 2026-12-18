// Studio Compressor + FET Compressor gain-reduction meter: a horizontal
// amount bar (0..kMaxAmountDb, idle = dark) with a decaying peak-hold tick,
// fed by the MeterStore id from MeterStore::blockGrId (the reduction AMOUNT
// in dB, 0 = idle — see ChainBlock::studioCompGrMeterDb /
// ChainBlock::fetGrMeterDb). Colours come from the
// level-meter family's ramp (core/MeterScale.h) so it reads as part of the
// DbMeter/DotMeter family.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "services/MeterStore.h"

namespace t3k::ui {

class GrMeter : public juce::Component,
                private MeterStore::Listener,
                private juce::Timer {
 public:
  // Full scale of the bar: the engine's published gain-reduction clamp
  // (MultiCompDSP.hpp kMinPublishedGainReductionDb = -60 dB).
  static constexpr float kMaxAmountDb = 60.0f;

  explicit GrMeter(MeterStore& meters, juce::String id);
  ~GrMeter() override;

  // Current / held reduction amount in dB (0 = idle).
  float amountDb() const { return amount_; }
  float peakDb() const { return peak_; }

  // Repoint the widget at another block's store id without a rebuild (the
  // node strip reuses ONE GrMeter across selections; the tile constructs
  // its own per block). Resets the needle + peak: a held peak from the
  // previous block is not this block's history.
  void setId(const juce::String& newId) {
    if (newId == id_)
      return;
    id_ = newId;
    amount_ = 0.0f;
    peak_ = 0.0f;
    sync();
  }

  // Peak-scale mode (the C-1 Chorus output peak): the store id carries a
  // dBFS LEVEL (-60 floor = silence, 0 = full scale) instead of a
  // gain-reduction AMOUNT (0 = idle, positive). The bar maps
  // (raw + 60) / 60 and the tag reads "PK" instead of "GR". Callers that
  // share ONE widget across kinds must set this on EVERY reveal (the node
  // strip's studioCompressor / fetCompressor branches reset it to false).
  void setPeakScale(bool peak) {
    if (peak == peakScale_)
      return;
    peakScale_ = peak;
    amount_ = 0.0f;
    peak_ = 0.0f;
    sync();
  }

  void paint(juce::Graphics& g) override;

 private:
  void meterChanged(const juce::String& id) override;
  void sync();
  void timerCallback() override;

  MeterStore& meters_;
  juce::String id_;
  float amount_ = 0.0f;
  float peak_ = 0.0f;
  bool peakScale_ = false;  // false = the GR amount domain (default)
};

}  // namespace t3k::ui