#pragma once
#include <cstdint>
#include <type_traits>

namespace retroreverb {
struct ControlWrite {
    enum class Kind : uint8_t {Coefficient,AddressLow};
    Kind kind=Kind::Coefficient;
    uint8_t row=0,value=0;
};
struct IgnoreControlWrite {void operator()(uint64_t,ControlWrite) const noexcept {}};
template<class Write> unsigned control_write(Write& write,unsigned at,ControlWrite value) noexcept {
    if constexpr(std::is_invocable_v<Write,unsigned,ControlWrite>)return write(at,value);
    else return write(at);
}
} // namespace retroreverb
