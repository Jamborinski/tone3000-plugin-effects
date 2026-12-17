#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include "modulation.hpp"
#include "graphs.hpp"
#include "diffusion.hpp"
#include "dark_hall_stability.hpp"

// Keep the row-emission adapter transparent to the optimizer. Outlining this
// small proxy doubled Resonant Chords' calls per pass on AppleClang 21.
#if defined(_MSC_VER)
#define RR_XL_ROW_PROXY_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define RR_XL_ROW_PROXY_INLINE inline __attribute__((always_inline))
#else
#define RR_XL_ROW_PROXY_INLINE inline
#endif

namespace retroreverb::xl {
// In-loop soft-clip drive for the feedback-return operand: uniform tanh drive
// for overflow prevention (clipping artifacts). The per-graph runaway is
// arrested by the kLoopCap trim below, not by a hotter per-graph drive.
static constexpr float kSoftClipDrive = 1.5f;
// Per-graph feedback loop-gain MIN cap: mildest factor that keeps the
// extreme-decay runaway below unity loop gain (the tanh drive cannot arrest a
// below-knee runaway). The runtime member loop_cap_ ramps from 1.0 (full
// strength) to this min value as decay approaches 1.0.
template<Graph g> static constexpr float kLoopCap =
    (g==Graph::dark_hall) ? 0.98f :
    (g==Graph::rich_plate) ? 0.88f :
    1.0f;
// Odd soft clip approximating tanh for the per-row drive: std::tanh here is
// a libm call ~3.4M times/s per active XL program (one per row per graph
// sample). Single even polynomial tanh(x) ~ x*P(x^2), deg 4 in u=x^2 (weighted
// minimax-style fit on [0,1.5]); the magnitude is clamped to the knee before
// evaluation, so the clip saturates at P(1.5)~=tanh(1.5) and stays monotone
// by construction. The reachable drive range is |x| <= 1.49995 (int16
// register * 8 * loop_cap <= 1 gives 262136 * kSoftClipDrive / 262144), so
// the clamp only guards unreachable input. Measured against tanhf on a dense
// sweep (tanh_sweep harness): max deviation 1.94e-4, RMS 7.8e-5 for |x| <=
// 1.5 (target <=1e-3); monotone, exactly odd, bounded by +-1. Branch-free
// polynomial: 6.4x faster than the glibc tanhf PLT call at -O3
// -march=native (0.37 vs 2.33 ns/eval, non-volatile loop); libm-free also
// removes platform variance (MSVC tanhf is far slower).
inline float soft_clip_tanh(float x) noexcept {
    // Ternary (not std::fmin): gcc emits a branchless vcmpltss/vblendvps pair
    // here, while std::fmin compiled to a fminf@plt call in some loops.
    const float a0=std::fabs(x);
    const float a=a0<1.5f?a0:1.5f;
    const float u=a*a;
    const float y=a*(0.999871433f+u*(-0.330021143f+u*(0.119375013f+u*(-0.031662576f+u*0.004001664f))));
    return x<0.0f?-y:y;
}
// Prepared control data, deliberately separate from the native graph. This
// desktop-only type is not included by the Daisy engine or its bank format.
template<unsigned Rows> struct NetworkSettings {
    static constexpr unsigned rows=Rows;
    std::array<int8_t,rows> coefficients{};
    std::array<uint16_t,rows> offsets{};
    bool valid() const noexcept {
        for(auto c:coefficients) if(c < -63 || c > 63) return false;
        return true;
    }
};
template<Graph graph> class Network {
public:
    static constexpr unsigned rows=graph_info(graph).rows;
    using Settings=NetworkSettings<rows>;
    // 30.72 MHz / 9 slots / graph rows. Keep the clock rational; integer Hz
    // rounding would slowly change the relation between audio and controls.
    static constexpr unsigned rate_numerator=10240000,rate_denominator=3*rows;
    static constexpr unsigned delay_words=65536;
    bool prepare(const Settings& settings) noexcept {
        if(!settings.valid()) return false;
        settings_=base_settings_=compiler_settings_=settings;modulation_enabled_=false;initial_modulation_={};reset();rebuild_is_mod_row();update_coeff_target();return true;
    }
    // Updating coefficients/addresses retains the tail. A program/firmware
    // change must explicitly reset the instance instead.
    bool set_settings(const Settings& settings) noexcept {
        if(!settings.valid()) return false;
        settings_=base_settings_=settings;update_coeff_target();
        if constexpr(graph==Graph::dark_hall) stability_.update(settings_);
        return true;
    }
    void set_controls(Settings settings) noexcept {
        compiler_settings_=settings;
        // A coefficient update preserves the current interpolation position.
        // Ordinary controls keep the running tap coefficients/low addresses.
        // The physical Mod/Size compiler edge explicitly restores them below.
        const unsigned taps=modulation_.flags&15;
        for(unsigned i=0;i<taps;++i) for(unsigned pair=0;pair<2;++pair) {
            const unsigned row=modulation_.rows[i]+pair;
            settings.coefficients[row]=settings_.coefficients[row];
            settings.offsets[row]=uint16_t((settings.offsets[row]&0xff00)|(settings_.offsets[row]&255));
        }
        set_settings(settings);
    }
    bool set_modulation(const ModulationProfile& profile,const ModulationState& state,bool enabled) noexcept {
        if(!profile.valid(rows) || !state.valid()) return false;
        modulation_=profile;modulator_.reset(state);initial_modulation_=state;
        modulation_enabled_=enabled;modulation_clock_=0;rebuild_is_mod_row();return true;
    }
    const ModulationState& modulation_state() const noexcept {return modulator_.state();}
    void set_chorus(uint8_t raw) noexcept {modulation_.set_chorus(raw);}
    void recompile_modulation() noexcept {
        // AB52 resets the sequence index, and the program compiler restores
        // the descriptors and WCS pairs. AD5C's three counters survive the
        // physical key/Size edge; delay memory and DSP registers survive too.
        auto state=modulator_.state();state.index=initial_modulation_.index;
        state.startup_lookup=initial_modulation_.startup_lookup;
        state.address_low=initial_modulation_.address_low;state.phase=initial_modulation_.phase;
        modulator_.reset(state);
        for(unsigned i=0;i<(modulation_.flags&15);++i) for(unsigned pair=0;pair<2;++pair) {
            const unsigned row=modulation_.rows[i]+pair;
            settings_.coefficients[row]=compiler_settings_.coefficients[row];
            settings_.offsets[row]=compiler_settings_.offsets[row];
        }
        update_coeff_target();
    }
    void enable_modulation(bool enabled) noexcept {
        if(enabled!=modulation_enabled_) recompile_modulation();
        modulation_enabled_=enabled;rebuild_is_mod_row();
    }
    void set_diffusion(const DiffusionProfile& profile,uint8_t index) noexcept {
        profile.apply(settings_,index,0,0);profile.apply(base_settings_,index,0,0);
        profile.apply(compiler_settings_,index,0,0);update_coeff_target();
    }
    const Settings& settings() const noexcept {return settings_;}
    void set_dark_stability(float original) noexcept {
        if constexpr(graph==Graph::dark_hall) {stability_.amount(original);stability_.update(settings_);}
    }
    // WAVE-2 hoist: loop_cap_unit_ tracks whether loop_cap_ is exactly 1.0f.
    // node() skips the float round-trip while the cap is unity — for
    // |operand| <= 262144 (int16 register * 8; the dark_hall stability rows
    // sit behind a 0.98 cap and keep the expression) float(operand) is exact
    // (< 2^24), x * 1.0f is exact, and the int32_t round-trip is exact, so
    // the skip is the value identity. Any cap != 1.0f (rich_plate 0.88,
    // dark_hall 0.98, or a future runtime value) clears the flag and runs
    // the original expression verbatim — set_loop_cap semantics are
    // unchanged for every input.
    void set_loop_cap(float cap) noexcept { loop_cap_=cap; loop_cap_unit_=(cap==1.0f); }
    uint32_t dark_stability_gain() const noexcept {return stability_.gain();}
    void reset() noexcept {
        settings_=base_settings_;
        memory_.fill(0);registers_.fill(0);output_.fill(0);
        position_=1;operand_=partial_=0;acc_=-1;result_=0;
        xreg_to_control_=xreg_from_control_=0;
        previous_magnitude_=0;previous_negative_=false;first_=true;saturations_=0;
        modulation_clock_=0;modulator_.reset(initial_modulation_);
        if constexpr(graph==Graph::dark_hall) {stability_.update(settings_);stability_.reset();}
    }
    void process(int16_t left,int16_t right,int16_t outputs[4]) noexcept {
        NoOutput emit;process(left,right,outputs,emit);
    }
    template<class Emit> void process(int16_t left,int16_t right,int16_t outputs[4],Emit&& emit) noexcept {
        process_stream(left,right,emit);
        std::copy(output_.begin(),output_.end(),outputs);
    }
    // The event-DAC path consumes every row's bus word; its final four-word
    // copy is unnecessary. Keep the ordinary output API for offline checks.
    template<class Emit> void process_stream(int16_t left,int16_t right,Emit&& emit) noexcept {
        if(first_) first_=false;else ++position_;
        if constexpr(graph==Graph::dark_hall) stability_.advance(rate_numerator,rate_denominator);
        // The sweep only runs while a compiled coefficient is still ramping:
        // coeff_smoothing_ clears once every row has settled (each row snaps
        // to its exact integer target once |gap| < 1e-6, far below the 0.5
        // rounding offset node() applies, so the applied coefficient is
        // unchanged by the snap). An idle graph skips the per-sample loop.
        if(coeff_smoothing_) {
            bool moving=false;
            for(size_t i=0;i<rows;++i) {
                const float gap=coeff_target_[i]-coeff_smooth_[i];
                if(gap==0.0f) continue;
                if(std::fabs(gap)<1e-6f) { coeff_smooth_[i]=coeff_target_[i]; continue; }
                coeff_smooth_[i]+=gap*0.05f;
                moving=true;
            }
            coeff_smoothing_=moving;
        }
        GraphExecutor<std::remove_reference_t<Emit>>{*this,emit}.run(left,right);
        if(modulation_enabled_) {
            modulation_clock_+=modulation_.rate_tenths*rate_denominator;
            if(modulation_clock_>=rate_numerator*10) {
                modulation_clock_-=rate_numerator*10;modulator_.step(modulation_,settings_);
            }
        }
    }
    const auto& memory() const noexcept {return memory_;}
    int32_t accumulator() const noexcept {return acc_;}
    int16_t result() const noexcept {return result_;}
    int16_t control_output() const noexcept {return xreg_to_control_;}
    void set_control_input(int16_t value) noexcept {xreg_from_control_=value;}
    uint64_t saturation_count() const noexcept {return saturations_;}
private:
    struct NoOutput {template<unsigned Row,unsigned Channels> void operator()(int16_t) const noexcept {}};
    template<class Emit> struct GraphExecutor {
        Network& network;Emit& emit;
        void run(int16_t left,int16_t right) noexcept {
            #include "native_graph_dispatch.inc"
        }
        template<unsigned Row,unsigned Op,unsigned RA,unsigned WA,bool Transfer,bool Zero,unsigned Outputs,bool Shift,bool WriteX=false>
        RR_XL_ROW_PROXY_INLINE void node(int16_t input=0) noexcept {
            const auto bus=network.template node<Row,Op,RA,WA,Transfer,Zero,Outputs,Shift,WriteX>(input);
            if constexpr(Outputs) emit.template operator()<Row,Outputs>(bus);
        }
    };
    int32_t sum() noexcept {
        const int32_t value=acc_+partial_;
        const int32_t bounded=std::clamp(value,-262144,262143);
        if(value!=bounded) ++saturations_;
        return bounded;
    }
    void edge(unsigned pair,bool negative,bool load,int32_t value,bool zero) noexcept {
        const auto added=sum();
        int32_t product=((pair&2)?operand_:0)+((pair&1)?(operand_>>1):0);
        partial_=negative?-product:product;
        operand_=load?value:(operand_>>2);
        acc_=zero?0:added;
    }
    // The applied coefficient is a smoothed copy of the freshly compiled one:
    // a knob move changes settings_.coefficients instantly and applying the new
    // value immediately clicks. coeff_target_ tracks each compile; coeff_smooth_
    // ramps toward it (0.05/sample) in process_stream and node() reads the
    // rounded smooth value. With no knob move the gap is 0, so the applied value
    // equals the compiled one and the settled tail is untouched.
    void update_coeff_target() noexcept {
        for(unsigned i=0;i<rows;++i) coeff_target_[i]=float(settings_.coefficients[i]);
        if(!coeff_init_) { coeff_smooth_=coeff_target_; coeff_init_=true; }
        coeff_smoothing_=true;
    }
    // Rows the modulation LFO rewrites per tick (modulator_.step writes
    // modulation_.rows[i] and +1). Those rows apply the LIVE coefficient in
    // node: a continuous LFO must not be smoothed (smoothing adds lag and
    // smears the living tail). All other rows use the smoothed coefficient
    // (discrete knob moves). Rebuilt when the modulation profile/enabled state
    // changes; empty when modulation is off.
    void rebuild_is_mod_row() noexcept {
        is_mod_row_.fill(false);
        if(modulation_enabled_)
            for(unsigned i=0;i<(modulation_.flags&15);++i) {
                is_mod_row_[modulation_.rows[i]]=true;
                is_mod_row_[modulation_.rows[i]+1]=true;
            }
    }
    template<unsigned Row,unsigned Op,unsigned RA,unsigned WA,bool Transfer,bool Zero,unsigned Outputs,bool Shift,bool WriteX=false>
    inline int16_t node(int16_t input=0) noexcept {
        edge((previous_magnitude_>>2)&3,previous_negative_,false,0,false);
        int16_t bus=0;
        const uint16_t address=uint16_t(position_-settings_.offsets[Row]);
        if constexpr(Op==1) bus=memory_[address];
        if constexpr(Op==2 || Op==4) bus=result_;
        if constexpr(Op==3) bus=input;
        if constexpr(Op==5) bus=xreg_from_control_;
        if constexpr(Op==2) memory_[address]=bus;
        for(unsigned c=0;c<4;++c) if(Outputs&(1u<<c)) output_[c]=bus;
        if constexpr(WriteX) xreg_to_control_=bus;
        registers_[WA]=bus;
        auto operand=int32_t(registers_[RA])*8;
        if constexpr(graph==Graph::dark_hall && (Row==41 || Row==42 || Row==94 || Row==95))
            operand=decltype(operand)(stability_.apply(operand));
        if(!loop_cap_unit_) operand=int32_t(float(operand)*loop_cap_);
        const float scaled=float(operand)*kSoftClipDrive/262144.0f;
        operand=int32_t(soft_clip_tanh(scaled)*(262144.0f/kSoftClipDrive));
        edge(previous_magnitude_&3,previous_negative_,!Shift,operand,false);
        if constexpr(Transfer) result_=int16_t(sum()>>3);
        const int coefficient=is_mod_row_[Row]?settings_.coefficients[Row]:int(coeff_smooth_[Row]+(coeff_smooth_[Row]>=0.0f?0.5f:-0.5f));
        const unsigned magnitude=unsigned(coefficient<0?-coefficient:coefficient);
        edge((magnitude>>4)&3,coefficient<0,false,0,Zero);
        previous_magnitude_=magnitude;previous_negative_=coefficient<0;
        return bus;
    }
    Settings settings_{},base_settings_{},compiler_settings_{};
    std::array<float,rows> coeff_target_{};
    std::array<float,rows> coeff_smooth_{};
    bool coeff_init_=false;
    bool coeff_smoothing_=true;
    std::array<bool,rows> is_mod_row_{};
    float loop_cap_ = 1.0f;
    bool loop_cap_unit_ = true;  // set_loop_cap mirror: skip the identity multiply
    DarkHallStability stability_;
    ModulationProfile modulation_{};
    ModulationState initial_modulation_{};
    Modulator modulator_;
    uint32_t modulation_clock_=0;
    bool modulation_enabled_=false;
    std::array<int16_t,delay_words> memory_{};
    std::array<int16_t,4> registers_{},output_{};
    uint16_t position_=1;
    int32_t operand_=0,partial_=0,acc_=-1;
    int16_t result_=0,xreg_to_control_=0,xreg_from_control_=0;
    unsigned previous_magnitude_=0;
    bool previous_negative_=false,first_=true;
    uint64_t saturations_=0;
};
using Concert=Network<Graph::concert>;
using ConcertSettings=Concert::Settings;
} // namespace retroreverb::xl
#undef RR_XL_ROW_PROXY_INLINE
