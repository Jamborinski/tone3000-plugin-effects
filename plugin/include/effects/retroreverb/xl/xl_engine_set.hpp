#pragma once
#include "concert48.hpp"
#include "bank.hpp"
namespace retroreverb::xl {
// One prepared native engine per extended character (22 graphs). prepareAll()
// arms every engine from the bank; resetAll() clears state and re-arms; process()
// dispatches by index (0..21), wet-only (the block's Mix adds the dry).
// The fader values the block drives on an extended program. Mapped onto the
// program's 48 raw fader slots + the separate dirt/diffusion/mod paths.
struct XlParams {
  float decay=0.5f, treble=0.5f, pre=0.2f, diffusion=0.15f, dirt=0.0f;
};
// The program's factory fader state, rebuilt from its UI pages (cell -> raw).
static std::array<uint8_t,48> factoryRaw(const ProgramData& prog) noexcept {
  std::array<uint8_t,48> raw{};
  for (unsigned p=0; p<prog.page_count; ++p)
    for (unsigned s=0; s<6; ++s) {
      const unsigned cell=prog.pages[p].cells[s];
      if (cell<48) raw[cell]=prog.pages[p].raw[s];
    }
  return raw;
}
// Map the block's faders onto the program's raw slots. Decay is the consistent
// low/mid cells (0/1); pre-delay is the program's predelay slot(s); the tone
// slots stay at their factory values (the filter cell layout is per-program).
static void applyFaders(const ProgramData& prog, std::array<uint8_t,48>& raw,
                        const XlParams& p) noexcept {
  raw[0]=(uint8_t)(p.decay*254.0f);
  raw[1]=(uint8_t)(p.decay*254.0f);
  for (const auto& sl : prog.controls.slots)
    if (sl.kind==ControlKind::predelay && sl.cell<48)
      raw[sl.cell]=(uint8_t)(p.pre*254.0f);
  // treble -> cell 2 (a high-cut on the programs where cell 2 is a filter).
  // 0.5 = the program's default cut; up = brighter (less cut), down = darker.
  // Programs whose filters live in the 30..39 cells (chorus/delay) have no
  // cell-2 filter, so leave it untouched there.
  for (const auto& sl : prog.controls.slots)
    if (sl.kind==ControlKind::filter && sl.cell==2) {
      const float c2 = raw[2];
      raw[2] = (uint8_t)(std::min(254.0f, c2 * 2.0f * (1.0f - p.treble)));
      break;
    }
}

struct XLEngineSet {
  Native48<Graph::concert> e0;  Native48<Graph::bright_hall> e1;  Native48<Graph::dark_hall> e2;  Native48<Graph::plate> e3;  Native48<Graph::room> e4;  Native48<Graph::rich_chamber> e5;  Native48<Graph::small_room> e6;  Native48<Graph::chamber> e7;  Native48<Graph::dark_chamber> e8;  Native48<Graph::inverse_room> e9;  Native48<Graph::small_plate> e10;  Native48<Graph::cd_plate_a> e11;  Native48<Graph::cd_plate_b> e12;  Native48<Graph::rich_plate> e13;  Native48<Graph::chorus_echo> e14;  Native48<Graph::resonant_chords> e15;  Native48<Graph::multiband_delay> e16;  Native48<Graph::hall_hall> e17;  Native48<Graph::plate_plate> e18;  Native48<Graph::plate_hall> e19;  Native48<Graph::plate_chorus> e20;  Native48<Graph::rich_split> e21;
  bool prepareAll(const Bank& bank) noexcept {
    if (!e0.prepare(bank.programs[0].settings<Graph::concert>())) return false;
    if (!e1.prepare(bank.programs[1].settings<Graph::bright_hall>())) return false;
    if (!e2.prepare(bank.programs[2].settings<Graph::dark_hall>())) return false;
    if (!e3.prepare(bank.programs[3].settings<Graph::plate>())) return false;
    if (!e4.prepare(bank.programs[4].settings<Graph::room>())) return false;
    if (!e5.prepare(bank.programs[5].settings<Graph::rich_chamber>())) return false;
    if (!e6.prepare(bank.programs[6].settings<Graph::small_room>())) return false;
    if (!e7.prepare(bank.programs[7].settings<Graph::chamber>())) return false;
    if (!e8.prepare(bank.programs[8].settings<Graph::dark_chamber>())) return false;
    if (!e9.prepare(bank.programs[9].settings<Graph::inverse_room>())) return false;
    if (!e10.prepare(bank.programs[10].settings<Graph::small_plate>())) return false;
    if (!e11.prepare(bank.programs[11].settings<Graph::cd_plate_a>())) return false;
    if (!e12.prepare(bank.programs[12].settings<Graph::cd_plate_b>())) return false;
    if (!e13.prepare(bank.programs[13].settings<Graph::rich_plate>())) return false;
    if (!e14.prepare(bank.programs[14].settings<Graph::chorus_echo>())) return false;
    if (!e15.prepare(bank.programs[15].settings<Graph::resonant_chords>())) return false;
    if (!e16.prepare(bank.programs[16].settings<Graph::multiband_delay>())) return false;
    if (!e17.prepare(bank.programs[17].settings<Graph::hall_hall>())) return false;
    if (!e18.prepare(bank.programs[18].settings<Graph::plate_plate>())) return false;
    if (!e19.prepare(bank.programs[19].settings<Graph::plate_hall>())) return false;
    if (!e20.prepare(bank.programs[20].settings<Graph::plate_chorus>())) return false;
    if (!e21.prepare(bank.programs[21].settings<Graph::rich_split>())) return false;
    return true;
  }
  void resetAll(const Bank& bank) noexcept {
    e0.activate(bank.programs[0].settings<Graph::concert>());
    e1.activate(bank.programs[1].settings<Graph::bright_hall>());
    e2.activate(bank.programs[2].settings<Graph::dark_hall>());
    e3.activate(bank.programs[3].settings<Graph::plate>());
    e4.activate(bank.programs[4].settings<Graph::room>());
    e5.activate(bank.programs[5].settings<Graph::rich_chamber>());
    e6.activate(bank.programs[6].settings<Graph::small_room>());
    e7.activate(bank.programs[7].settings<Graph::chamber>());
    e8.activate(bank.programs[8].settings<Graph::dark_chamber>());
    e9.activate(bank.programs[9].settings<Graph::inverse_room>());
    e10.activate(bank.programs[10].settings<Graph::small_plate>());
    e11.activate(bank.programs[11].settings<Graph::cd_plate_a>());
    e12.activate(bank.programs[12].settings<Graph::cd_plate_b>());
    e13.activate(bank.programs[13].settings<Graph::rich_plate>());
    e14.activate(bank.programs[14].settings<Graph::chorus_echo>());
    e15.activate(bank.programs[15].settings<Graph::resonant_chords>());
    e16.activate(bank.programs[16].settings<Graph::multiband_delay>());
    e17.activate(bank.programs[17].settings<Graph::hall_hall>());
    e18.activate(bank.programs[18].settings<Graph::plate_plate>());
    e19.activate(bank.programs[19].settings<Graph::plate_hall>());
    e20.activate(bank.programs[20].settings<Graph::plate_chorus>());
    e21.activate(bank.programs[21].settings<Graph::rich_split>());
  }
  void process(unsigned index, float l, float r, float& ol, float& or_) noexcept {
    switch (index) {
      case 0: e0.process(l, r, ol, or_, true); break;
      case 1: e1.process(l, r, ol, or_, true); break;
      case 2: e2.process(l, r, ol, or_, true); break;
      case 3: e3.process(l, r, ol, or_, true); break;
      case 4: e4.process(l, r, ol, or_, true); break;
      case 5: e5.process(l, r, ol, or_, true); break;
      case 6: e6.process(l, r, ol, or_, true); break;
      case 7: e7.process(l, r, ol, or_, true); break;
      case 8: e8.process(l, r, ol, or_, true); break;
      case 9: e9.process(l, r, ol, or_, true); break;
      case 10: e10.process(l, r, ol, or_, true); break;
      case 11: e11.process(l, r, ol, or_, true); break;
      case 12: e12.process(l, r, ol, or_, true); break;
      case 13: e13.process(l, r, ol, or_, true); break;
      case 14: e14.process(l, r, ol, or_, true); break;
      case 15: e15.process(l, r, ol, or_, true); break;
      case 16: e16.process(l, r, ol, or_, true); break;
      case 17: e17.process(l, r, ol, or_, true); break;
      case 18: e18.process(l, r, ol, or_, true); break;
      case 19: e19.process(l, r, ol, or_, true); break;
      case 20: e20.process(l, r, ol, or_, true); break;
      case 21: e21.process(l, r, ol, or_, true); break;
      default: break;
    }
  }
  template<Graph g, unsigned idx>
  static void setControlsImpl(Native48<g>& e, const Bank& bank, const XlParams& p) noexcept {
    const auto& prog=bank.programs[idx];
    auto raw=factoryRaw(prog);
    applyFaders(prog, raw, p);
    // Enable the program's dynamics profile so the process path actually
    // applies the compiled control state (set_native_controls alone leaves
    // dynamics_profile_ disabled and the fader changes are discarded).
    e.set_dynamics(prog.dynamics, prog.initial_dynamics);
    e.set_native_controls(prog.settings<g>(), prog.controls, raw, false);
    e.set_dirt(p.dirt);
    e.set_diffusion(prog.diffusion, prog.diffusion_index);
  }
  void setControls(unsigned index, const Bank& bank, const XlParams& p) noexcept {
    switch (index) {
      case 0: setControlsImpl<Graph::concert,0>(e0,bank,p); break;
      case 1: setControlsImpl<Graph::bright_hall,1>(e1,bank,p); break;
      case 2: setControlsImpl<Graph::dark_hall,2>(e2,bank,p); break;
      case 3: setControlsImpl<Graph::plate,3>(e3,bank,p); break;
      case 4: setControlsImpl<Graph::room,4>(e4,bank,p); break;
      case 5: setControlsImpl<Graph::rich_chamber,5>(e5,bank,p); break;
      case 6: setControlsImpl<Graph::small_room,6>(e6,bank,p); break;
      case 7: setControlsImpl<Graph::chamber,7>(e7,bank,p); break;
      case 8: setControlsImpl<Graph::dark_chamber,8>(e8,bank,p); break;
      case 9: setControlsImpl<Graph::inverse_room,9>(e9,bank,p); break;
      case 10: setControlsImpl<Graph::small_plate,10>(e10,bank,p); break;
      case 11: setControlsImpl<Graph::cd_plate_a,11>(e11,bank,p); break;
      case 12: setControlsImpl<Graph::cd_plate_b,12>(e12,bank,p); break;
      case 13: setControlsImpl<Graph::rich_plate,13>(e13,bank,p); break;
      case 14: setControlsImpl<Graph::chorus_echo,14>(e14,bank,p); break;
      case 15: setControlsImpl<Graph::resonant_chords,15>(e15,bank,p); break;
      case 16: setControlsImpl<Graph::multiband_delay,16>(e16,bank,p); break;
      case 17: setControlsImpl<Graph::hall_hall,17>(e17,bank,p); break;
      case 18: setControlsImpl<Graph::plate_plate,18>(e18,bank,p); break;
      case 19: setControlsImpl<Graph::plate_hall,19>(e19,bank,p); break;
      case 20: setControlsImpl<Graph::plate_chorus,20>(e20,bank,p); break;
      case 21: setControlsImpl<Graph::rich_split,21>(e21,bank,p); break;
      default: break;
    }
  }
};
} // namespace
