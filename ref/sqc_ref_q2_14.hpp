#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include "sqc_protocol.h"

namespace sqc {

struct AmpQ214 {
    int16_t re = 0;
    int16_t im = 0;
};

class QuantumSimQ214 {
public:
    explicit QuantumSimQ214(uint8_t n_qubits)
        : n_qubits_(n_qubits), state_(1u << n_qubits) {
        init_zero();
    }

    void init_zero() {
        std::fill(state_.begin(), state_.end(), AmpQ214{0, 0});
        state_[0] = AmpQ214{Q214_ONE, 0};
        overflow_ = false;
    }

    // Bit-exact match to fpga/rtl/quantum/csd_inv_sqrt2.v
    int16_t csd_inv_sqrt2(int32_t v18) {
        // v18 is Q3.14 signed 18-bit value
        int64_t x = v18;
        int64_t prod = (x << 14) - (x << 12) - (x << 10) + (x << 8) + (x << 6) + x;
        int64_t rounded = (prod >= 0)
                              ? ((prod + (1LL << 13)) >> 14)
                              : -(((-prod) + (1LL << 13)) >> 14);
        if (rounded > 32767) {
            overflow_ = true;
            return 32767;
        }
        if (rounded < -32768) {
            overflow_ = true;
            return -32768;
        }
        return static_cast<int16_t>(rounded);
    }

    void apply_uop(uint32_t uop24) {
        uint8_t  op      = (uop24 >> 20) & 0xF;
        uint8_t  target  = (uop24 >> 16) & 0xF;
        uint8_t  swap_q2 = (uop24 >> 12) & 0xF;
        uint16_t ctrl    = (uop24 >> 3) & 0x1FF;

        if (op == QOP_INIT_ZERO) {
            init_zero();
            return;
        }
        if (op == QOP_NOP) return;

        const size_t n = state_.size();
        if (op == QOP_SWAP) {
            if (target == swap_q2 || target >= n_qubits_ || swap_q2 >= n_qubits_) return;
            const size_t bit_a = size_t{1} << target;
            const size_t bit_b = size_t{1} << swap_q2;
            for (size_t idx = 0; idx < n; ++idx) {
                if ((idx & ctrl) != ctrl) continue;
                bool ba = (idx & bit_a) != 0;
                bool bb = (idx & bit_b) != 0;
                if (!ba && bb) {
                    size_t partner = (idx | bit_a) & ~bit_b;
                    std::swap(state_[idx], state_[partner]);
                }
            }
            return;
        }

        if (target >= n_qubits_) return;
        const size_t tmask = size_t{1} << target;
        std::vector<AmpQ214> next = state_;

        for (size_t i0 = 0; i0 < n; ++i0) {
            if (i0 & tmask) continue; // process pair (i0, i1) once
            size_t i1 = i0 | tmask;
            if ((i0 & ctrl) != ctrl) continue;

            AmpQ214 a0 = state_[i0];
            AmpQ214 a1 = state_[i1];
            AmpQ214 b0 = a0, b1 = a1;

            switch (op) {
                case QOP_X:
                    b0 = a1;
                    b1 = a0;
                    break;
                case QOP_Y:
                    b0 = AmpQ214{a1.im, static_cast<int16_t>(-a1.re)};
                    b1 = AmpQ214{static_cast<int16_t>(-a0.im), a0.re};
                    break;
                case QOP_Z:
                    b1 = AmpQ214{static_cast<int16_t>(-a1.re), static_cast<int16_t>(-a1.im)};
                    break;
                case QOP_H:
                    b0 = AmpQ214{
                        csd_inv_sqrt2(static_cast<int32_t>(a0.re) + a1.re),
                        csd_inv_sqrt2(static_cast<int32_t>(a0.im) + a1.im)};
                    b1 = AmpQ214{
                        csd_inv_sqrt2(static_cast<int32_t>(a0.re) - a1.re),
                        csd_inv_sqrt2(static_cast<int32_t>(a0.im) - a1.im)};
                    break;
                case QOP_S:
                    b1 = AmpQ214{static_cast<int16_t>(-a1.im), a1.re};
                    break;
                case QOP_SDG:
                    b1 = AmpQ214{a1.im, static_cast<int16_t>(-a1.re)};
                    break;
                case QOP_T:
                    b1 = AmpQ214{
                        csd_inv_sqrt2(static_cast<int32_t>(a1.re) - a1.im),
                        csd_inv_sqrt2(static_cast<int32_t>(a1.re) + a1.im)};
                    break;
                case QOP_TDG:
                    b1 = AmpQ214{
                        csd_inv_sqrt2(static_cast<int32_t>(a1.re) + a1.im),
                        csd_inv_sqrt2(static_cast<int32_t>(a1.im) - a1.re)};
                    break;
                default:
                    break;
            }
            next[i0] = b0;
            next[i1] = b1;
        }
        state_.swap(next);
    }

    double prob(size_t idx) const {
        double re = static_cast<double>(state_[idx].re) / Q214_SCALE;
        double im = static_cast<double>(state_[idx].im) / Q214_SCALE;
        return re * re + im * im;
    }

    double norm() const {
        double s = 0.0;
        for (size_t i = 0; i < state_.size(); ++i) s += prob(i);
        return s;
    }

    const std::vector<AmpQ214>& state() const { return state_; }
    bool overflow() const { return overflow_; }

private:
    uint8_t n_qubits_;
    std::vector<AmpQ214> state_;
    bool overflow_ = false;
};

} // namespace sqc
