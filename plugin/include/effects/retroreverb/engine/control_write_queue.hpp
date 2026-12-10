#pragma once
#include "control_write.hpp"
#include "hall.hpp"
#include <cassert>

namespace retroreverb {
// A procedure predicts at most twelve writes. Its final commit precedes
// return, and the next procedure's writes follow a later audio boundary.
// Select old/new values by each target's one fetch, without a row interpreter.
//
// THREADING: UNSYNCHRONIZED. The queue carries no mutex/atomic state; it is
// safe only because the host processor holds chainMutex on BOTH paths —
// set (TONE3000Processor::setBlockParam, ProcessorChain.cpp:3490-3493 takes
// juce::ScopedLock(chainMutex)) and process (Processor.cpp:2481-2496 runs the
// chain under ScopedTryLock(chainMutex) with a blocking lock fallback). Do
// not reuse this queue from a context that can race set against process.
class ControlWriteQueue {
public:
    static constexpr unsigned capacity=12;
    void reset() noexcept {count_=0;}
    void push(uint64_t visible,ControlWrite write) noexcept {
        assert(count_<capacity && (!count_ || events_[count_-1].visible<=visible));
        if(count_<capacity)events_[count_++]={visible,write};
    }
    unsigned size() const noexcept {return count_;}
    template<class Render> void render(uint64_t begin,Hall& hall,Render&& render) noexcept {
        unsigned due=0;
        while(due<count_ && events_[due].visible<begin+100) {
            const auto& e=events_[due++];
            if(e.visible<=begin+e.write.row)apply(hall,e.write);
        }
        render();
        // A post-fetch commit takes effect in this row's next pass. Replay
        // in commit order so multiple writes to one target retain the last.
        for(unsigned i=0;i<due;++i)apply(hall,events_[i].write);
        for(unsigned i=due;i<count_;++i)events_[i-due]=events_[i];
        count_=uint8_t(count_-due);
    }
private:
    static void apply(Hall& hall,ControlWrite write) noexcept {
        if(write.kind==ControlWrite::Kind::Coefficient)hall.apply_control_coefficient(write.row,int8_t(write.value));
        else hall.apply_control_address_low(write.row,write.value);
    }
    struct Event {uint64_t visible=0;ControlWrite write;};
    std::array<Event,capacity> events_{};
    uint8_t count_=0;
};
} // namespace retroreverb
