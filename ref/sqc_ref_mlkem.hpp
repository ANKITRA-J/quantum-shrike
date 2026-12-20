#pragma once
#include <array>
#include <cstdint>
#include "sqc_protocol.h"

namespace sqc::mlkem {

static inline uint16_t mod_add(uint16_t a, uint16_t b) {
    uint16_t s = static_cast<uint16_t>(a + b);
    return (s >= MLKEM_Q) ? static_cast<uint16_t>(s - MLKEM_Q) : s;
}

static inline uint16_t mod_sub(uint16_t a, uint16_t b) {
    return (a >= b) ? static_cast<uint16_t>(a - b)
                    : static_cast<uint16_t>(a + MLKEM_Q - b);
}

static inline uint16_t div2_3329(uint16_t x) {
    // 2^-1 mod 3329 = 1665
    return static_cast<uint16_t>((x >> 1) + ((x & 1u) ? MLKEM_INV2 : 0u));
}

// Bit-exact match to fpga/rtl/mlkem/modmul_3329.v (12-cycle MSB-first interleaved)
static inline uint16_t bitserial_modmul_3329(uint16_t a, uint16_t b) {
    uint16_t acc = 0;
    for (int bit = 11; bit >= 0; --bit) {
        uint16_t acc2 = static_cast<uint16_t>(acc << 1);
        if (acc2 >= MLKEM_Q) acc2 = static_cast<uint16_t>(acc2 - MLKEM_Q);
        if ((b >> bit) & 1u) {
            acc2 = static_cast<uint16_t>(acc2 + a);
            if (acc2 >= MLKEM_Q) acc2 = static_cast<uint16_t>(acc2 - MLKEM_Q);
        }
        acc = acc2;
    }
    return acc;
}

static inline uint8_t bitrev7(uint8_t x) {
    uint8_t r = 0;
    for (int i = 0; i < 7; ++i) {
        r = static_cast<uint8_t>((r << 1) | ((x >> i) & 1u));
    }
    return r;
}

static inline uint16_t mod_pow(uint16_t base, uint16_t exp) {
    uint16_t res = 1;
    uint16_t cur = base % MLKEM_Q;
    while (exp) {
        if (exp & 1u) res = bitserial_modmul_3329(res, cur);
        cur = bitserial_modmul_3329(cur, cur);
        exp >>= 1;
    }
    return res;
}

struct TwiddleTables {
    std::array<uint16_t, 128> zetas{};
    std::array<uint16_t, 128> gammas{};

    TwiddleTables() {
        for (uint16_t k = 0; k < 128; ++k) {
            uint8_t br = bitrev7(static_cast<uint8_t>(k));
            zetas[k]  = mod_pow(MLKEM_ZETA, br);
            gammas[k] = mod_pow(MLKEM_ZETA, static_cast<uint16_t>(2u * br + 1u));
        }
    }
};

using Poly = std::array<uint16_t, MLKEM_N>;

inline void ntt_forward(Poly& f, const TwiddleTables& tw) {
    size_t i = 1;
    for (size_t len = 128; len >= 2; len >>= 1) {
        for (size_t start = 0; start < MLKEM_N; start += 2 * len) {
            uint16_t z = tw.zetas[i++];
            for (size_t j = start; j < start + len; ++j) {
                uint16_t t = bitserial_modmul_3329(z, f[j + len]);
                f[j + len] = mod_sub(f[j], t);
                f[j]       = mod_add(f[j], t);
            }
        }
    }
}

inline void ntt_inverse_hw(Poly& f, const TwiddleTables& tw) {
    size_t i = 127;
    for (size_t len = 2; len <= 128; len <<= 1) {
        for (size_t start = 0; start < MLKEM_N; start += 2 * len) {
            uint16_t z = tw.zetas[i--];
            for (size_t j = start; j < start + len; ++j) {
                uint16_t t    = f[j];
                uint16_t sum  = mod_add(t, f[j + len]);
                uint16_t diff = mod_sub(f[j + len], t);
                f[j]          = div2_3329(sum);
                f[j + len]    = div2_3329(bitserial_modmul_3329(z, diff));
            }
        }
    }
}

inline void basemul_acc(const Poly& f_hat, const Poly& g_hat, Poly& acc, const TwiddleTables& tw) {
    for (size_t i = 0; i < 128; ++i) {
        uint16_t a0 = f_hat[2 * i], a1 = f_hat[2 * i + 1];
        uint16_t b0 = g_hat[2 * i], b1 = g_hat[2 * i + 1];
        uint16_t g  = tw.gammas[i];

        uint16_t p0 = bitserial_modmul_3329(a0, b0);
        uint16_t p1 = bitserial_modmul_3329(bitserial_modmul_3329(a1, b1), g);
        uint16_t c0 = mod_add(p0, p1);

        uint16_t c1 = mod_add(bitserial_modmul_3329(a0, b1),
                              bitserial_modmul_3329(a1, b0));

        acc[2 * i]     = mod_add(acc[2 * i], c0);
        acc[2 * i + 1] = mod_add(acc[2 * i + 1], c1);
    }
}

} // namespace sqc::mlkem
