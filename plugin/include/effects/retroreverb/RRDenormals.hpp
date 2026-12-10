// RRDenormals.hpp — RAII flush-to-zero / denormals-are-zero guard for the
// RetroReverb wrapper.
//
// Framework-free replacement for juce::ScopedNoDenormals. Handles both SSE
// (x86) and ARM64 (Apple Silicon and others, via FPCR). Construct one at the
// top of RetroReverb::process; it restores the previous FPU control state on
// destruction.
//
// Third copy of the house guard (origin: the tape-echo core; siblings:
// studiocompressor/dsp/SCDenormals.hpp and studioreverb/engine/DenormalGuard.hpp).
// Effects do not cross-include each other's headers, so the tiny guard is
// duplicated per effect family rather than shared across families.
//
// Why RetroReverb needs it: the float modal-state recursions (engine/dac.hpp,
// xl/dac_xl48.hpp, the analog paths) decay through slow poles and drift into
// denormal range on long quiet tails; x86 without FTZ|DAZ pays a heavy
// per-operation penalty exactly when the tail is quiet.

#pragma once

#include <cstdint>

#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
  #include <xmmintrin.h>
  #define RR_HAS_SSE 1
#endif

namespace retroreverb
{

struct ScopedFlushDenormals
{
#if RR_HAS_SSE
    unsigned int oldCsr;
    ScopedFlushDenormals() noexcept : oldCsr(_mm_getcsr())
    {
        _mm_setcsr(oldCsr | 0x8040u); // FTZ | DAZ
    }
    ~ScopedFlushDenormals() noexcept { _mm_setcsr(oldCsr); }
#elif defined(__aarch64__)
    // ARM64 (Apple Silicon and others): set the FZ bit (24) in FPCR.
    uint64_t oldFpcr;
    ScopedFlushDenormals() noexcept
    {
        asm volatile("mrs %0, fpcr" : "=r"(oldFpcr));
        asm volatile("msr fpcr, %0" ::"r"(oldFpcr | (1ULL << 24)));
    }
    ~ScopedFlushDenormals() noexcept
    {
        asm volatile("msr fpcr, %0" ::"r"(oldFpcr));
    }
#else
    ScopedFlushDenormals() noexcept = default;
#endif
};

} // namespace retroreverb
