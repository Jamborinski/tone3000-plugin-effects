// RBDenormals.hpp — RAII flush-to-zero / denormals-are-zero guard for the
// Rack Reverb engine (ReverbBuffer, namespace wetverbbuf).
//
// Framework-free replacement for juce::ScopedNoDenormals. Handles both SSE
// (x86) and ARM64 (Apple Silicon and others, via FPCR). Construct one at the
// top of ReverbBuffer::processStereo -- the engine's render entry -- so every
// direct engine consumer (plugin, DspTests, testbed) is covered; it restores
// the previous FPU control state on destruction.
//
// Fourth copy of the house guard (origin: the tape-echo core; siblings:
// studiocompressor/dsp/SCDenormals.hpp, studioreverb/engine/DenormalGuard.hpp
// and retroreverb/RRDenormals.hpp). Effects do not cross-include each
// other's headers, so the tiny guard is duplicated per effect family rather
// than shared across families.
//
// Why the Rack Reverb engine needs it: the comb/FDN/HallTank/SpringStage
// recursions decay through slow poles and drift into denormal range on
// multi-second quiet tails; x86 without FTZ|DAZ pays a heavy per-operation
// penalty (4-10x CPU) exactly when the tail is quiet. Non-denormal
// arithmetic is untouched, so bit-identity renders are unchanged.

#pragma once

#include <cstdint>

#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
  #include <xmmintrin.h>
  #define RB_HAS_SSE 1
#endif

namespace wetverbbuf
{

struct ScopedFlushDenormals
{
#if RB_HAS_SSE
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

} // namespace wetverbbuf