#pragma once
#include "concert48.hpp"
#include "bank.hpp"
#include "alt_voicing.hpp"
namespace retroreverb::xl {
// One prepared native engine per extended character (22 graphs). Engines arm
// LAZILY: prepareAll()/resetAll() only validate + remember the bank, and the
// selected engine is activated (fresh state, wet fade-in) on the first
// process()/setControls() for its index — 21 of 22 delay memories stay
// untouched per block instance until their program is actually selected.
// resetAll() defers its clears the same way: a not-yet-armed engine is never
// sampled, and it is re-armed (cleared) before its first sample after the
// reset, so output is identical once armed. process() dispatches by index
// (0..21), wet-only (the block's Mix adds the dry).
// The fader values the block drives on an extended program. Mapped onto the
// program's 48 raw fader slots + the separate dirt/diffusion/mod paths.
// alt selects the curated alternate voicing (alt_voicing.hpp); false = the
// program's base voice, and the Alt branch in setControlsImpl is hard-skipped.
struct XlParams {
  float decay=0.5f, treble=0.5f, pre=0.2f, diffusion=0.15f, dirt=0.0f,
        mid=0.5f, bass=0.5f, modRate=0.5f, modDepth=0.5f;
  bool alt=false;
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
  // mid -> presence shelf: the high-factory FILTER cells 3 + 9 on the standard
  // programs are a presence/air gain (not a true mid band). 0.5 = factory,
  // up = more presence, down = less. Guarded on factory > 128 so the
  // modulation programs (14-16), which don't use 3/9 as presence, are skipped.
  for (const auto& sl : prog.controls.slots)
    if (sl.kind==ControlKind::filter && (sl.cell==3 || sl.cell==9) && raw[sl.cell] > 128)
      raw[sl.cell] = (uint8_t)(std::min(254.0f, raw[sl.cell] * (0.5f + p.mid)));
  // bass -> the multiband low band (only the Multiband Delay program has a
  // real low-cut at cell 18; the standard programs have no low-cut filter).
  // bass up = less cut = more low end.
  bool hasLow=false, hasCell2=false;
  for (const auto& sl : prog.controls.slots)
    if (sl.kind==ControlKind::filter) { if (sl.cell==18) hasLow=true; if (sl.cell==2) hasCell2=true; }
  if (hasLow && !hasCell2)
    raw[18] = (uint8_t)(std::min(254.0f, raw[18] + p.bass * 250.0f));
}

struct XLEngineSet {
  static constexpr unsigned count=22;
  Native48<Graph::concert> e0;  Native48<Graph::bright_hall> e1;  Native48<Graph::dark_hall> e2;  Native48<Graph::plate> e3;  Native48<Graph::room> e4;  Native48<Graph::rich_chamber> e5;  Native48<Graph::small_room> e6;  Native48<Graph::chamber> e7;  Native48<Graph::dark_chamber> e8;  Native48<Graph::inverse_room> e9;  Native48<Graph::small_plate> e10;  Native48<Graph::cd_plate_a> e11;  Native48<Graph::cd_plate_b> e12;  Native48<Graph::rich_plate> e13;  Native48<Graph::chorus_echo> e14;  Native48<Graph::resonant_chords> e15;  Native48<Graph::multiband_delay> e16;  Native48<Graph::hall_hall> e17;  Native48<Graph::plate_plate> e18;  Native48<Graph::plate_hall> e19;  Native48<Graph::plate_chorus> e20;  Native48<Graph::rich_split> e21;
  const Bank* bank_=nullptr;
  std::array<bool,count> armed_{};
  std::array<bool,count> controls_applied_{};
  std::array<XlParams,count> applied_params_{};
  // Cumulative count of process() calls whose lazy arm() failed.
  uint32_t arm_fail_count_=0;
  // Arms nothing: validates every program's prepared settings — the same
  // per-coefficient range check Network::prepare() performs on the copied
  // prefix — preserving prepareAll()'s old all-or-nothing contract without
  // touching the 22 delay memories. Also pre-warms the converters' shared
  // static kernel tables (bank-independent one-time ~391 ms / 56 MB build):
  // doing it here keeps the cost on the prepareToPlay thread, so a first
  // mid-playback XL arm never builds them on the audio thread. Lazy ARMING is
  // unchanged — engines still prepare()/activate() on first use.
  bool prepareAll(const Bank& bank) noexcept {
    bank_=&bank;
    armed_.fill(false);controls_applied_.fill(false);
    EventAdc48::prewarm();
    EventDac48::prewarm();
    for(unsigned i=0;i<count;++i) {
      const unsigned rows=graph_info(Graph(i)).rows;
      for(unsigned r=0;r<rows;++r) {
        const int8_t c=bank.programs[i].coefficients[r];
        if(c<-63||c>63) return false;
      }
    }
    return true;
  }
  // Lazy re-arm: the selected engine is cleared (activate = fresh state +
  // wet fade-in, the existing glitch guard) on its first use after a reset.
  void resetAll(const Bank& bank) noexcept {
    bank_=&bank;
    armed_.fill(false);controls_applied_.fill(false);
  }
  // First use of an engine reproduces the old prepareAll()->resetAll() pair
  // for that one engine: prepare() builds the ADC/DAC converter circuits
  // (activate() alone leaves CircuitControl::table_ null), activate() then
  // clears state and starts the wet fade-in — the existing glitch guard.
  template<Graph g,class E> static bool armOne(E& e,const Bank& bank,unsigned index) noexcept {
    const auto settings=bank.programs[index].settings<g>();
    return e.prepare(settings)&&e.activate(settings);
  }
  bool arm(unsigned index) noexcept {
    const Bank& bank=*bank_;
    switch (index) {
      case 0: return armOne<Graph::concert>(e0,bank,0);
      case 1: return armOne<Graph::bright_hall>(e1,bank,1);
      case 2: return armOne<Graph::dark_hall>(e2,bank,2);
      case 3: return armOne<Graph::plate>(e3,bank,3);
      case 4: return armOne<Graph::room>(e4,bank,4);
      case 5: return armOne<Graph::rich_chamber>(e5,bank,5);
      case 6: return armOne<Graph::small_room>(e6,bank,6);
      case 7: return armOne<Graph::chamber>(e7,bank,7);
      case 8: return armOne<Graph::dark_chamber>(e8,bank,8);
      case 9: return armOne<Graph::inverse_room>(e9,bank,9);
      case 10: return armOne<Graph::small_plate>(e10,bank,10);
      case 11: return armOne<Graph::cd_plate_a>(e11,bank,11);
      case 12: return armOne<Graph::cd_plate_b>(e12,bank,12);
      case 13: return armOne<Graph::rich_plate>(e13,bank,13);
      case 14: return armOne<Graph::chorus_echo>(e14,bank,14);
      case 15: return armOne<Graph::resonant_chords>(e15,bank,15);
      case 16: return armOne<Graph::multiband_delay>(e16,bank,16);
      case 17: return armOne<Graph::hall_hall>(e17,bank,17);
      case 18: return armOne<Graph::plate_plate>(e18,bank,18);
      case 19: return armOne<Graph::plate_hall>(e19,bank,19);
      case 20: return armOne<Graph::plate_chorus>(e20,bank,20);
      case 21: return armOne<Graph::rich_split>(e21,bank,21);
      default: return false;
    }
  }
  void process(unsigned index, float l, float r, float& ol, float& or_) noexcept {
    if(index>=count) {ol=or_=0;return;}
    if(!armed_[index]) {
      if(!bank_ || !arm(index)) {
        // No-silent-failure rule: arm() can only fail here on a corrupt bank
        // (prepareAll already validated every coefficient), but a silent zero
        // output is unobservable — log once, saturating like the Dac48
        // capture-overflow counter.
        if(arm_fail_count_<0xffffffffu) ++arm_fail_count_;
#if defined(DBG)
        if(arm_fail_count_==1) DBG("Retro Reverb XLEngineSet: engine arm failed (null bank or invalid settings) - muted output");
#endif
        ol=or_=0;return;
      }
      armed_[index]=true;
    }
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
  // Knob-event dirty check (mirrors the base engine's same_controls gate in
  // engine48.hpp): setControlsImpl recompiles the dynamics/filter/modulation
  // tables, and it runs under chainMutex with a blocking audio-thread
  // fallback, so an event whose ten XlParams fields are bit-identical to the
  // last applied set skips the recompile entirely. Changed params recompile
  // exactly as before — setControlsImpl is a deterministic function of
  // bank+index+params, so skipping a redundant call cannot change output.
  static bool sameParams(const XlParams& a,const XlParams& b) noexcept {
    return a.decay==b.decay && a.treble==b.treble && a.pre==b.pre
        && a.diffusion==b.diffusion && a.dirt==b.dirt && a.mid==b.mid
        && a.bass==b.bass && a.modRate==b.modRate && a.modDepth==b.modDepth
        && a.alt==b.alt;
  }
  template<Graph g, unsigned idx>
  static void setControlsImpl(Native48<g>& e, const Bank& bank, const XlParams& p) noexcept {
    const auto& prog=bank.programs[idx];
    auto raw=factoryRaw(prog);
    applyFaders(prog, raw, p);
    // ---- Alt voicing (STAGE 1): the single voicing branch. For the 21
    // single-state rows this is still the whole-term hard-skip: when p.alt is
    // false the block never applies and every value below keeps its pre-Alt
    // expression, so the off-state render is bit-identical (the digest pins
    // are the proof). All deltas are control-side: raw cells land before
    // apply_static + set_native_controls, the diffusion floor and the mod
    // deltas at their own call sites, and the cap/wet trims ride
    // set_native_controls' cap_alt/wet_gain_alt params.
    // SANCTIONED EXCEPTION (owner FINAL ruling 2026-12-17): m19 Rich Plate is
    // a dual_state row - its OFF state is the curated lush default (the base
    // fields), not the pre-Alt code, so the table is read on the off side too
    // for that one row; the Alt-lit state takes the on_* fields verbatim. The
    // pre-Alt classic 0.88 render is DISCONTINUED. The other 21 rows keep the
    // pre-Alt-verbatim off law unchanged.
    float cap_alt=0.0f, wet_gain_alt=0.0f;
    unsigned diffusion_floor=0;
    unsigned mod_borrow=0xFF;
    unsigned mod_rate_x16=16;
    unsigned mod_step_add=0;
    {
      const AltVoicing& cand=alt_voicings[idx];
      // Dual-state selection (m19 only): lit = the Alt-lit on_* voicing; the
      // off state of a dual row = the base (lush) voicing. Single-state rows:
      // dual_state=false, so apply reduces to p.alt exactly as before and the
      // lit/base choice never fires (on_* stay untouched).
      const bool lit=p.alt && cand.present && cand.dual_state;
      const bool apply=cand.present && (p.alt || cand.dual_state);
      if (apply) {
        // Decay remap: the fader maps onto [decay_lo, decay_hi] raw instead of
        // [0, 254] (identity at the defaults, so rows without a remap are
        // value-identical). decay_dual also remaps the second-side decay cells
        // (6/7 low/mid on the dual programs 23/24/27).
        const uint8_t d=(uint8_t)(cand.decay_lo+p.decay*(float)(cand.decay_hi-cand.decay_lo));
        raw[0]=d; raw[1]=d;
        if (cand.decay_dual) { raw[6]=d; raw[7]=d; }
        // Multiband Delay feedback-cell push: cells 36/37 exist in the bank
        // (filter slots on rows 2/3) but the wrapper never drives them; the
        // approved Dub row pushes a campaign-measured raw into both. 0 = keep
        // the factory values.
        if (cand.fb_cell_push!=0) { raw[36]=cand.fb_cell_push; raw[37]=cand.fb_cell_push; }
        cap_alt=lit?cand.on_cap_alt:cand.cap_alt;
        wet_gain_alt=cand.wet_gain_alt;
        diffusion_floor=lit?cand.on_diffusion_floor:cand.diffusion_floor;
        mod_borrow=cand.borrow_mod;
        mod_rate_x16=cand.mod_rate_x16;
        mod_step_add=cand.mod_step_add;
      }
    }
    // ---- end Alt block ----
    // Enable the program's dynamics profile so the process path actually
    // applies the compiled control state (set_native_controls alone leaves
    // dynamics_profile_ disabled and the fader changes are discarded).
    e.set_dynamics(prog.dynamics, prog.initial_dynamics);
    // Rebuild the static coefficients from the (fader-modified) raw. The
    // factory settings carry pre-baked coefficients; without this the filter
    // faders (treble/mid/bass) never reach the engine. apply_static recompiles
    // the filter/level/pan/etc. coefficients from the current fader positions;
    // the dynamic decay is layered on top by compile_dynamics inside
    // set_native_controls.
    auto settings=prog.settings<g>();
    prog.controls.apply_static(settings, raw);
    e.set_native_controls(settings, prog.controls, raw, false, cap_alt, wet_gain_alt);
    e.set_dirt(p.dirt);
    // Drive the diffusion LEVEL from the user's Diffuse knob (1..63, matching
    // the base-6 convention) while keeping the program's allpass PROFILE
    // (the shape). Previously used prog.diffusion_index (factory), which
    // silently dropped the user's Diffuse control on the extended programs.
    // The Alt diffusion floor lifts the index to max(current, floor); 0 = keep.
    uint8_t diffusion_index=uint8_t(1 + p.diffusion * 62.0f);
    if (diffusion_index < diffusion_floor)
      diffusion_index=(uint8_t)diffusion_floor;
    e.set_diffusion(prog.diffusion, diffusion_index);
    // modRate/ModDepth -> the program's modulation rate + step (the engine
    // wobble). The XL modulation is off by default; enable it when the program
    // has a real modulation (flags&15 > 0) so the knobs do something. modRate
    // scales rate_tenths, ModDepth scales step, both 0.5x..2x the factory
    // value (the reference modulator misbehaves past ~2x, so keep the knobs in
    // a safe band). The five bare programs (no native mod) borrow the
    // modulation of the closest same-type program that has one (the fallback
    // table below) so the knobs work on every program. The Alt deltas ride the
    // same scaled copy: rate x mod_rate_x16/16 (16 = identity), step +
    // mod_step_add under the same 32 cap, and borrow_mod overrides the
    // fallback target - the flags&15 > 0 gate below still decides whether a
    // modulator is wired at all, so the Alt never wires one where the design
    // has none.
    {
      // prog 13 (Rich Plate) now carries its OWN native 8-tap modulation profile
      // (see bank_data_xl.inc), so it no longer borrows Plate's (prog 3) 1-tap
      // profile. Plate's tap targets row 26/27, which is the low-delay inject +
      // the 2nd FEEDBACK allpass inside Rich Plate's 109-row graph -> the LFO
      // rewrites the feedback coefficient and jitters its in-loop delay, producing
      // zipper noise + a 10^6x deep-tail HF floor. 0xFF = no borrow.
      static const unsigned modFallback[22]={
        0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,4,
        0xFF,0xFF,0xFF,0xFF,0xFF,14,14,0xFF,0xFF,0xFF,
        0xFF,20};
      unsigned fb=(idx<22u)?modFallback[idx]:0xFFu;
      if (mod_borrow!=0xFFu) fb=mod_borrow;
      const auto& src=(fb!=0xFFu)?bank.programs[fb]:prog;
      const auto& m=src.modulation;
      const unsigned count=m.flags&15u;
      if(count>0u && m.rate_tenths>1u) {
        ModulationProfile mod=m;
        // 0.5x..1.5x the factory rate/step + a step cap of 32: the reference
        // modulator's feedback loop runs away (the phase/address saturate and
        // oscillate) past ~1.5x on some rate/depth combinations, so keep the
        // knobs inside a narrower safe band than the 0.5x..2x that was tried
        // first. The clamp in modulation.hpp still bounds the phase.
        mod.rate_tenths=(uint32_t)std::min(100000.0,(double)m.rate_tenths*(0.5+p.modRate*1.0));
        if (mod_rate_x16!=16u)
          mod.rate_tenths=(uint32_t)std::min(100000.0,(double)mod.rate_tenths*mod_rate_x16/16.0);
        mod.step=(uint8_t)std::min(32.0,(double)m.step*(0.5+p.modDepth*1.0));
        if (mod_step_add!=0u)
          mod.step=(uint8_t)std::min(32.0,(double)mod.step+mod_step_add);
        if(mod.step<1u) mod.step=1u;
        e.set_modulation(mod,src.initial_modulation,true);
      }
    }
  }
  void setControls(unsigned index, const Bank& bank, const XlParams& p) noexcept {
    if (index >= count) return;
    bank_ = &bank;
    // Arm on first use before applying controls: Native48::activate()
    // re-prepares from the bank settings, so it must run BEFORE the control
    // compile or it would clobber it. Mark armed here too — otherwise the
    // first process() would re-arm and activate() would wipe the controls
    // compiled just below.
    if (!armed_[index]) {
      if (!arm(index)) return;
      armed_[index] = true;
    }
    if (controls_applied_[index] && sameParams(applied_params_[index], p)) return;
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
    controls_applied_[index] = true;
    applied_params_[index] = p;
  }
  // Diagnostic seam (Alt stability tests, not audio path): the cumulative
  // in-loop saturation count of the engine at `index`. A not-yet-armed engine
  // reports 0 (its counter starts at 0 on arm/reset anyway).
  uint64_t saturationCount(unsigned index) const noexcept {
    switch (index) {
      case 0: return e0.concert().saturation_count();
      case 1: return e1.concert().saturation_count();
      case 2: return e2.concert().saturation_count();
      case 3: return e3.concert().saturation_count();
      case 4: return e4.concert().saturation_count();
      case 5: return e5.concert().saturation_count();
      case 6: return e6.concert().saturation_count();
      case 7: return e7.concert().saturation_count();
      case 8: return e8.concert().saturation_count();
      case 9: return e9.concert().saturation_count();
      case 10: return e10.concert().saturation_count();
      case 11: return e11.concert().saturation_count();
      case 12: return e12.concert().saturation_count();
      case 13: return e13.concert().saturation_count();
      case 14: return e14.concert().saturation_count();
      case 15: return e15.concert().saturation_count();
      case 16: return e16.concert().saturation_count();
      case 17: return e17.concert().saturation_count();
      case 18: return e18.concert().saturation_count();
      case 19: return e19.concert().saturation_count();
      case 20: return e20.concert().saturation_count();
      case 21: return e21.concert().saturation_count();
      default: return 0;
    }
  }
};
} // namespace
