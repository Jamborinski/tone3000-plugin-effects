// DSP derived from jpcima/ensemble-chorus (BSL-1.0).

// Ported from jpcima/ensemble-chorus @ 59baeb86b (sources/core/dsp.h + dsp.tcc):
// merged into a single header-only file; jsl::dynarray/gsl.hpp replaced with
// std::vector and plain bounds-free code.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace bbdchorus::dsp {

// Coefficients H=[B,A]
template <class R>
struct coef_t {
    std::vector<R> b, a;
    // produce padded coefs so that |a|=|b|=n, n>=minsize and n%multiple=0
    coef_t padded(unsigned minsize, unsigned multiple = 1) const;
    // normalize for unit gain
    void normalize();
};

// IIR processor, direct form II transposed. (The original used direct form
// I; the transposed form is the numerically standard realization and is what
// DspFilters' State<Dsp::DirectFormII> ran. It matters here: the 5th-order
// anti-aliasing denominator has a near-double root pair at |z| ~ 0.99999,
// whose double-precision direct-form-I coefficients round to a pole at
// |z| ~ 1.00003, and the line then diverges ~2x per 512-sample block.)
template <class R>
struct iir_t {
    iir_t() = default;
    explicit iir_t(const coef_t<R>& c);
    R tick(R in);
    void reset();

private:
    coef_t<R> c;
    std::vector<R> w;
};

// Discretize analog filter with bilinear method
template <class R>
coef_t<R> bilinear(const coef_t<R>& in, R fs);

// generate a random number
inline uint32_t fastrandom(uint32_t* pseed) {
    return *pseed = *pseed * 1664525u + 1013904223u;
}

// generate white noise
template <class R>
inline R white(uint32_t* pseed) {
    return (int32_t)fastrandom(pseed) * (1 / (R)INT32_MAX);
}

// Binomial coefficient n choose k (small integers; exact product form).
template <class R>
inline R binom(unsigned n, unsigned k) {
    if (k > n) return R(0);
    if (k > n - k) k = n - k;
    R r = R(1);
    for (unsigned i = 0; i < k; ++i)
        r = r * (n - i) / (i + 1);
    return r;
}

template <class R>
inline R polyval(const R* p, R x, unsigned n) {
    R r = p[n - 1];
    for (unsigned i = n - 2; i + 1 > 0; --i)
        r = r * x + p[i];
    return r;
}

//------------------------------------------------------------------------------
template <class R>
coef_t<R> coef_t<R>::padded(unsigned minsize, unsigned multiple) const {
    const std::vector<R>& ob = this->b, &oa = this->a;
    unsigned nb = ob.size(), na = oa.size();
    while (nb > 0 && ob[nb - 1] == 0) --nb;
    while (na > 0 && oa[na - 1] == 0) --na;

    unsigned nn = std::max(minsize, std::max(nb, na));
    nn += multiple - 1;
    nn -= nn % multiple;

    std::vector<R> pb(nn), pa(nn);
    std::copy(ob.begin(), ob.begin() + nb, pb.begin());
    std::copy(oa.begin(), oa.begin() + na, pa.begin());
    return coef_t{std::move(pb), std::move(pa)};
}

template <class R>
void coef_t<R>::normalize() {
    std::vector<R>& b = this->b;
    std::vector<R>& a = this->a;
    unsigned nb = b.size();
    unsigned na = a.size();
    // Trim leading zeros in denominator, leave at least one.
    unsigned nlz = 0;
    for (unsigned i = 0; i < na && a[i] == 0; ++i)
        ++nlz;
    if (nlz == na)
        --nlz;
    if (nlz > 0) {
        na -= nlz;
        a.assign(a.begin() + nlz, a.end());
    }
    // Normalize transfer function
    R k = a[0];
    for (unsigned i = 0; i < nb; ++i)
        b[i] /= k;
    for (unsigned i = 0; i < na; ++i)
        a[i] /= k;
}

//------------------------------------------------------------------------------
template <class R>
iir_t<R>::iir_t(const coef_t<R>& c) {
    coef_t<R>& pc = this->c = c.padded(1);
    this->w.assign(pc.a.size(), 0);
}

template <class R>
void iir_t<R>::reset() {
    std::fill(this->w.begin(), this->w.end(), 0);
}

template <class R>
R iir_t<R>::tick(R in) {
    const std::vector<R>& a = this->c.a, &b = this->c.b;
    std::vector<R>& w = this->w;
    const unsigned n = a.size();
    const R k = R(1) / a[0];

    R r = b[0] * k * in + w[0];
    for (unsigned j = 1; j < n; ++j)
        w[j - 1] = b[j] * k * in - a[j] * k * r + (j + 1 < n ? w[j] : R(0));
    return r;
}

//------------------------------------------------------------------------------
template <class R>
coef_t<R> bilinear(const coef_t<R>& in, R fs) {
    const std::vector<R>& a = in.a;
    const std::vector<R>& b = in.b;
    unsigned D = a.size() - 1;
    unsigned N = b.size() - 1;
    unsigned M = (N > D) ? N : D;
    unsigned Np = M + 1;
    unsigned Dp = M + 1;

    std::vector<R> bprime(Np);
    std::vector<R> aprime(Dp);

    for (unsigned j = 0; j < Np; ++j) {
        R val = 0;
        for (unsigned i = 0; i < N + 1; ++i)
            for (unsigned k = 0; k < i + 1; ++k)
                for (unsigned l = 0; l < M - i + 1; ++l)
                    if (k + l == j)
                        val += binom<R>(i, k) *
                               binom<R>(M - i, l) * b[N - i] *
                               std::pow(2 * fs, i) * ((k & 1) ? -1 : 1);
        bprime[j] = val;
    }
    for (unsigned j = 0; j < Dp; ++j) {
        R val = 0;
        for (unsigned i = 0; i < D + 1; ++i)
            for (unsigned k = 0; k < i + 1; ++k)
                for (unsigned l = 0; l < M - i + 1; ++l)
                    if (k + l == j)
                        val += binom<R>(i, k) *
                               binom<R>(M - i, l) * a[D - i] *
                               std::pow(2 * fs, i) * ((k & 1) ? -1 : 1);
        aprime[j] = val;
    }

    coef_t<R> out{std::move(bprime), std::move(aprime)};
    out.normalize();
    return out;
}

}  // namespace bbdchorus::dsp
