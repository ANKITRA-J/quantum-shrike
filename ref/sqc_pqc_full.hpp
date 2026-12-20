#pragma once
// Full FIPS 203 ML-KEM (512 / 768 / 1024) implementation with pluggable NTT/INTT hooks
// for host reference testing and live ESP32-S3 + SLG47910 FPGA acceleration.
// Uses explicit static/workspace buffers cleanly to avoid ESP32-S3 task stack overflow.
#include <array>
#include <cstdint>
#include <cstring>
#include "sqc_ref_mlkem.hpp"

namespace sqc::mlkem {

// ---- Keccak-f[1600] / SHA3-256 / SHA3-512 / SHAKE128 / SHAKE256 ----
namespace keccak {

static constexpr uint64_t RC[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL,
    0x000000000000808bULL, 0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL,
    0x000000000000008aULL, 0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL, 0x8000000000008003ULL,
    0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL,
};

static constexpr uint8_t RHO[25] = {
    0,  1, 62, 28, 27,
    36, 44,  6, 55, 20,
    3,  10, 43, 25, 39,
    41, 45, 15, 21,  8,
    18,  2, 61, 56, 14,
};

static constexpr uint8_t K_PI[25] = {
    0, 10, 20,  5, 15,
    16, 1, 11, 21,  6,
    7, 17,  2, 12, 22,
    23, 8, 18,  3, 13,
    14, 24, 9, 19,  4,
};

static inline uint64_t rotl64(uint64_t x, uint8_t n) {
    return (n == 0) ? x : ((x << n) | (x >> (64 - n)));
}

inline void permute(uint64_t st[25]) {
    for (int rnd = 0; rnd < 24; ++rnd) {
        uint64_t C[5], D[5], B[25];
        for (int x = 0; x < 5; ++x)
            C[x] = st[x] ^ st[x + 5] ^ st[x + 10] ^ st[x + 15] ^ st[x + 20];
        for (int x = 0; x < 5; ++x)
            D[x] = C[(x + 4) % 5] ^ rotl64(C[(x + 1) % 5], 1);
        for (int i = 0; i < 25; ++i)
            st[i] ^= D[i % 5];
        for (int i = 0; i < 25; ++i)
            B[K_PI[i]] = rotl64(st[i], RHO[i]);
        for (int y = 0; y < 25; y += 5) {
            for (int x = 0; x < 5; ++x)
                st[y + x] = B[y + x] ^ ((~B[y + (x + 1) % 5]) & B[y + (x + 2) % 5]);
        }
        st[0] ^= RC[rnd];
    }
}

struct XofState {
    uint64_t st[25]{};
    size_t   rate = 168;
    size_t   pos  = 0;

    void init(size_t r) {
        std::memset(st, 0, sizeof(st));
        rate = r;
        pos = 0;
    }

    void absorb(const uint8_t* in, size_t len) {
        uint8_t* b = reinterpret_cast<uint8_t*>(st);
        for (size_t i = 0; i < len; ++i) {
            b[pos++] ^= in[i];
            if (pos == rate) {
                permute(st);
                pos = 0;
            }
        }
    }

    void finalize(uint8_t domain_sep) {
        uint8_t* b = reinterpret_cast<uint8_t*>(st);
        b[pos] ^= domain_sep;
        b[rate - 1] ^= 0x80;
        permute(st);
        pos = 0;
    }

    void squeeze(uint8_t* out, size_t len) {
        uint8_t* b = reinterpret_cast<uint8_t*>(st);
        for (size_t i = 0; i < len; ++i) {
            if (pos == rate) {
                permute(st);
                pos = 0;
            }
            out[i] = b[pos++];
        }
    }
};

inline void sha3_256(const uint8_t* in, size_t len, uint8_t out[32], XofState& ctx) {
    ctx.init(136);
    ctx.absorb(in, len);
    ctx.finalize(0x06);
    ctx.squeeze(out, 32);
}

inline void sha3_512(const uint8_t* in, size_t len, uint8_t out[64], XofState& ctx) {
    ctx.init(72);
    ctx.absorb(in, len);
    ctx.finalize(0x06);
    ctx.squeeze(out, 64);
}

inline void shake256(const uint8_t* in, size_t len, uint8_t* out, size_t out_len, XofState& ctx) {
    ctx.init(136);
    ctx.absorb(in, len);
    ctx.finalize(0x1F);
    ctx.squeeze(out, out_len);
}

} // namespace keccak

// ---- FIPS 203 Encoding, Compression & Sampling ----
inline uint16_t compress_d(uint16_t x, uint8_t d) {
    // Round((2^d / q) * x) mod 2^d
    uint32_t num = (static_cast<uint32_t>(x) << d) + (MLKEM_Q / 2u);
    uint32_t qv  = (num + 1u) / MLKEM_Q; // exact round-half-up since (2*x*2^d + 3329)/(2*3329) = ((x<<d)+1664)/3329
    // Verify exact FIPS 203 formula: floor((2^d * x + floor(q/2)) / q) for q=3329 -> floor(q/2)=1664
    (void)qv;
    uint32_t res = (static_cast<uint32_t>(x) << d) + 1664u;
    res /= MLKEM_Q;
    return static_cast<uint16_t>(res & ((1u << d) - 1u));
}

inline uint16_t decompress_d(uint16_t y, uint8_t d) {
    // Round((q / 2^d) * y) = floor((q * y + 2^(d-1)) / 2^d)
    uint32_t num = static_cast<uint32_t>(y) * MLKEM_Q + (1u << (d - 1));
    return static_cast<uint16_t>(num >> d);
}

inline void byte_encode(const uint16_t f[256], uint8_t d, uint8_t* out) {
    std::memset(out, 0, static_cast<size_t>(d) * 32u);
    size_t bit_pos = 0;
    for (size_t i = 0; i < 256; ++i) {
        uint16_t v = f[i] & ((1u << d) - 1u);
        for (uint8_t b = 0; b < d; ++b) {
            if ((v >> b) & 1u) out[bit_pos >> 3] |= static_cast<uint8_t>(1u << (bit_pos & 7u));
            ++bit_pos;
        }
    }
}

inline bool byte_decode(const uint8_t* in, uint8_t d, uint16_t f[256]) {
    size_t bit_pos = 0;
    bool valid = true;
    for (size_t i = 0; i < 256; ++i) {
        uint16_t v = 0;
        for (uint8_t b = 0; b < d; ++b) {
            uint16_t bit = (in[bit_pos >> 3] >> (bit_pos & 7u)) & 1u;
            v |= static_cast<uint16_t>(bit << b);
            ++bit_pos;
        }
        if (d == 12 && v >= MLKEM_Q) valid = false;
        f[i] = v;
    }
    return valid;
}

inline void sample_ntt(const uint8_t rho[32], uint8_t i_idx, uint8_t j_idx,
                       uint16_t a_hat[256], keccak::XofState& xof) {
    uint8_t seed[34];
    std::memcpy(seed, rho, 32);
    seed[32] = j_idx;
    seed[33] = i_idx;
    xof.init(168);
    xof.absorb(seed, 34);
    xof.finalize(0x1F);

    size_t cnt = 0;
    uint8_t buf[3];
    while (cnt < 256) {
        xof.squeeze(buf, 3);
        uint16_t d1 = static_cast<uint16_t>(buf[0]) | (static_cast<uint16_t>(buf[1] & 0x0Fu) << 8);
        uint16_t d2 = static_cast<uint16_t>(buf[1] >> 4) | (static_cast<uint16_t>(buf[2]) << 4);
        if (d1 < MLKEM_Q) a_hat[cnt++] = d1;
        if (d2 < MLKEM_Q && cnt < 256) a_hat[cnt++] = d2;
    }
}

inline void sample_poly_cbd(const uint8_t sigma[32], uint8_t nonce, uint8_t eta,
                            uint16_t f[256], keccak::XofState& xof, uint8_t buf[192]) {
    uint8_t seed[33];
    std::memcpy(seed, sigma, 32);
    seed[32] = nonce;
    keccak::shake256(seed, 33, buf, static_cast<size_t>(eta) * 64u, xof);

    size_t bit_pos = 0;
    for (size_t i = 0; i < 256; ++i) {
        int a = 0, b = 0;
        for (uint8_t j = 0; j < eta; ++j) {
            a += (buf[bit_pos >> 3] >> (bit_pos & 7u)) & 1u;
            ++bit_pos;
        }
        for (uint8_t j = 0; j < eta; ++j) {
            b += (buf[bit_pos >> 3] >> (bit_pos & 7u)) & 1u;
            ++bit_pos;
        }
        int diff = a - b;
        f[i] = static_cast<uint16_t>((diff >= 0) ? diff : (diff + MLKEM_Q));
    }
}

// ---- Pluggable NTT / INTT Execution & Benchmark Counters ----
struct KemNttDriver {
    void (*ntt)(uint16_t* coeffs, void* ctx)  = nullptr;
    void (*intt)(uint16_t* coeffs, void* ctx) = nullptr;
    void* ctx = nullptr;
    uint32_t ntt_calls     = 0;
    uint32_t intt_calls    = 0;
    uint32_t basemul_calls = 0;
};

inline void default_sw_ntt(uint16_t* coeffs, void* tw_ptr) {
    const auto* tw = static_cast<const TwiddleTables*>(tw_ptr);
    Poly tmp;
    std::memcpy(tmp.data(), coeffs, sizeof(tmp));
    ntt_forward(tmp, *tw);
    std::memcpy(coeffs, tmp.data(), sizeof(tmp));
}

inline void default_sw_intt(uint16_t* coeffs, void* tw_ptr) {
    const auto* tw = static_cast<const TwiddleTables*>(tw_ptr);
    Poly tmp;
    std::memcpy(tmp.data(), coeffs, sizeof(tmp));
    ntt_inverse_hw(tmp, *tw);
    std::memcpy(coeffs, tmp.data(), sizeof(tmp));
}

struct KemParams {
    uint8_t k;
    uint8_t eta1;
    uint8_t eta2;
    uint8_t du;
    uint8_t dv;
    uint16_t ek_bytes() const { return static_cast<uint16_t>(384u * k + 32u); }
    uint16_t dk_bytes() const { return static_cast<uint16_t>(768u * k + 96u); }
    uint16_t ct_bytes() const { return static_cast<uint16_t>(32u * (du * k + dv)); }
};

static constexpr KemParams MLKEM_512  {2, 3, 2, 10, 4};
static constexpr KemParams MLKEM_768  {3, 2, 2, 10, 4};
static constexpr KemParams MLKEM_1024 {4, 2, 2, 11, 5};

// Scratch workspace sized up to k=4 (ML-KEM-1024) — allocate statically/on heap (~15 KB)
struct KemWorkspace {
    TwiddleTables tw;
    keccak::XofState xof;
    uint16_t vec_s[4][256]{};
    uint16_t vec_e[4][256]{};
    uint16_t vec_t[4][256]{};
    uint16_t poly_a[256]{};
    uint16_t poly_b[256]{};
    uint16_t poly_c[256]{};
    uint8_t  cbd_buf[192]{};
    uint8_t  hash_buf[32 + 1632]{}; // max(64+1568=1632)
    uint8_t  ek[1568]{};
    uint8_t  dk[3168]{};
    uint8_t  ct[1568]{};
    uint8_t  ct_check[1568]{};
    int16_t  last_dec_margin = 0; // min distance to q/4 = 832 decision boundary across bits

    void run_ntt(uint16_t c[256], KemNttDriver& drv) {
        ++drv.ntt_calls;
        if (drv.ntt) drv.ntt(c, drv.ctx);
        else default_sw_ntt(c, &tw);
    }
    void run_intt(uint16_t c[256], KemNttDriver& drv) {
        ++drv.intt_calls;
        if (drv.intt) drv.intt(c, drv.ctx);
        else default_sw_intt(c, &tw);
    }
    void basemul_acc_raw(const uint16_t f[256], const uint16_t g[256], uint16_t acc[256], KemNttDriver& drv) {
        ++drv.basemul_calls;
        for (size_t i = 0; i < 128; ++i) {
            uint16_t a0 = f[2 * i], a1 = f[2 * i + 1];
            uint16_t b0 = g[2 * i], b1 = g[2 * i + 1];
            uint16_t gm = tw.gammas[i];
            uint16_t p0 = bitserial_modmul_3329(a0, b0);
            uint16_t p1 = bitserial_modmul_3329(bitserial_modmul_3329(a1, b1), gm);
            uint16_t c0 = mod_add(p0, p1);
            uint16_t c1 = mod_add(bitserial_modmul_3329(a0, b1), bitserial_modmul_3329(a1, b0));
            acc[2 * i]     = mod_add(acc[2 * i], c0);
            acc[2 * i + 1] = mod_add(acc[2 * i + 1], c1);
        }
    }
};

inline void kpke_keygen(const KemParams& p, const uint8_t d[32],
                        uint8_t* ek_pke, uint8_t* dk_pke,
                        KemWorkspace& ws, KemNttDriver& drv) {
    uint8_t in_g[33], g_out[64];
    std::memcpy(in_g, d, 32);
    in_g[32] = p.k; // FIPS 203 Alg 13: G(d || k)
    keccak::sha3_512(in_g, 33, g_out, ws.xof);
    const uint8_t* rho   = g_out;
    const uint8_t* sigma = g_out + 32;

    uint8_t nonce = 0;
    for (uint8_t i = 0; i < p.k; ++i) {
        sample_poly_cbd(sigma, nonce++, p.eta1, ws.vec_s[i], ws.xof, ws.cbd_buf);
        ws.run_ntt(ws.vec_s[i], drv);
    }
    for (uint8_t i = 0; i < p.k; ++i) {
        sample_poly_cbd(sigma, nonce++, p.eta1, ws.vec_e[i], ws.xof, ws.cbd_buf);
        ws.run_ntt(ws.vec_e[i], drv);
    }

    for (uint8_t i = 0; i < p.k; ++i) {
        std::memset(ws.poly_c, 0, sizeof(ws.poly_c));
        for (uint8_t j = 0; j < p.k; ++j) {
            sample_ntt(rho, i, j, ws.poly_a, ws.xof);
            ws.basemul_acc_raw(ws.poly_a, ws.vec_s[j], ws.poly_c, drv);
        }
        for (size_t c = 0; c < 256; ++c)
            ws.poly_c[c] = mod_add(ws.poly_c[c], ws.vec_e[i][c]);
        byte_encode(ws.poly_c, 12, ek_pke + static_cast<size_t>(i) * 384u);
    }
    std::memcpy(ek_pke + static_cast<size_t>(p.k) * 384u, rho, 32);

    for (uint8_t i = 0; i < p.k; ++i)
        byte_encode(ws.vec_s[i], 12, dk_pke + static_cast<size_t>(i) * 384u);
}

inline void kpke_encrypt(const KemParams& p, const uint8_t* ek_pke,
                         const uint8_t m[32], const uint8_t r[32],
                         uint8_t* ct, KemWorkspace& ws, KemNttDriver& drv) {
    for (uint8_t i = 0; i < p.k; ++i)
        byte_decode(ek_pke + static_cast<size_t>(i) * 384u, 12, ws.vec_t[i]);
    const uint8_t* rho = ek_pke + static_cast<size_t>(p.k) * 384u;

    uint8_t nonce = 0;
    for (uint8_t i = 0; i < p.k; ++i) {
        sample_poly_cbd(r, nonce++, p.eta1, ws.vec_s[i], ws.xof, ws.cbd_buf); // y[i]
        ws.run_ntt(ws.vec_s[i], drv);
    }
    for (uint8_t i = 0; i < p.k; ++i)
        sample_poly_cbd(r, nonce++, p.eta2, ws.vec_e[i], ws.xof, ws.cbd_buf); // e1[i]
    sample_poly_cbd(r, nonce++, p.eta2, ws.poly_b, ws.xof, ws.cbd_buf);       // e2

    // u = INTT(A^T * y_hat) + e1
    for (uint8_t i = 0; i < p.k; ++i) {
        std::memset(ws.poly_c, 0, sizeof(ws.poly_c));
        for (uint8_t j = 0; j < p.k; ++j) {
            sample_ntt(rho, j, i, ws.poly_a, ws.xof); // A^T[i][j] = A[j][i]
            ws.basemul_acc_raw(ws.poly_a, ws.vec_s[j], ws.poly_c, drv);
        }
        ws.run_intt(ws.poly_c, drv);
        for (size_t c = 0; c < 256; ++c) {
            uint16_t u_val = mod_add(ws.poly_c[c], ws.vec_e[i][c]);
            ws.poly_c[c] = compress_d(u_val, p.du);
        }
        byte_encode(ws.poly_c, p.du, ct + static_cast<size_t>(i) * p.du * 32u);
    }

    // v = INTT(t_hat^T * y_hat) + e2 + Decompress_1(m)
    std::memset(ws.poly_c, 0, sizeof(ws.poly_c));
    for (uint8_t i = 0; i < p.k; ++i)
        ws.basemul_acc_raw(ws.vec_t[i], ws.vec_s[i], ws.poly_c, drv);
    ws.run_intt(ws.poly_c, drv);

    byte_decode(m, 1, ws.poly_a);
    for (size_t c = 0; c < 256; ++c) {
        uint16_t mu = decompress_d(ws.poly_a[c], 1);
        uint16_t v  = mod_add(mod_add(ws.poly_c[c], ws.poly_b[c]), mu);
        ws.poly_c[c] = compress_d(v, p.dv);
    }
    byte_encode(ws.poly_c, p.dv, ct + static_cast<size_t>(p.k) * p.du * 32u);
}

inline void kpke_decrypt(const KemParams& p, const uint8_t* dk_pke, const uint8_t* ct,
                         uint8_t m_out[32], KemWorkspace& ws, KemNttDriver& drv,
                         int16_t injected_noise = 0) {
    for (uint8_t i = 0; i < p.k; ++i) {
        byte_decode(ct + static_cast<size_t>(i) * p.du * 32u, p.du, ws.vec_s[i]);
        for (size_t c = 0; c < 256; ++c) ws.vec_s[i][c] = decompress_d(ws.vec_s[i][c], p.du);
        ws.run_ntt(ws.vec_s[i], drv); // u_hat
    }
    byte_decode(ct + static_cast<size_t>(p.k) * p.du * 32u, p.dv, ws.poly_b);
    for (size_t c = 0; c < 256; ++c) ws.poly_b[c] = decompress_d(ws.poly_b[c], p.dv); // v

    std::memset(ws.poly_c, 0, sizeof(ws.poly_c));
    for (uint8_t i = 0; i < p.k; ++i) {
        byte_decode(dk_pke + static_cast<size_t>(i) * 384u, 12, ws.poly_a); // s_hat
        ws.basemul_acc_raw(ws.poly_a, ws.vec_s[i], ws.poly_c, drv);
    }
    ws.run_intt(ws.poly_c, drv);

    int16_t worst_margin = 1664;
    for (size_t c = 0; c < 256; ++c) {
        uint16_t w = mod_sub(ws.poly_b[c], ws.poly_c[c]);
        if (injected_noise != 0) {
            int32_t wn = static_cast<int32_t>(w) + (c % 2 == 0 ? injected_noise : -injected_noise);
            wn %= MLKEM_Q;
            if (wn < 0) wn += MLKEM_Q;
            w = static_cast<uint16_t>(wn);
        }
        // Track distance from closest bit-decision threshold (832 or 2497)
        int16_t d0 = static_cast<int16_t>(w) - 832;
        if (d0 < 0) d0 = -d0;
        int16_t d1 = static_cast<int16_t>(w) - 2497;
        if (d1 < 0) d1 = -d1;
        int16_t md = (d0 < d1) ? d0 : d1;
        if (md < worst_margin) worst_margin = md;
        ws.poly_a[c] = compress_d(w, 1);
    }
    ws.last_dec_margin = worst_margin;
    byte_encode(ws.poly_a, 1, m_out);
}

inline void mlkem_keygen_internal(const KemParams& p, const uint8_t d[32], const uint8_t z[32],
                                  uint8_t* ek, uint8_t* dk, KemWorkspace& ws, KemNttDriver& drv) {
    const size_t ek_len = p.ek_bytes();
    const size_t dk_pke_len = static_cast<size_t>(p.k) * 384u;
    kpke_keygen(p, d, ek, dk, ws, drv);
    std::memcpy(dk + dk_pke_len, ek, ek_len);
    keccak::sha3_256(ek, ek_len, dk + dk_pke_len + ek_len, ws.xof);
    std::memcpy(dk + dk_pke_len + ek_len + 32, z, 32);
}

inline void mlkem_encaps_internal(const KemParams& p, const uint8_t* ek, const uint8_t m[32],
                                  uint8_t ss[32], uint8_t* ct, KemWorkspace& ws, KemNttDriver& drv) {
    uint8_t mh[64], kr[64];
    std::memcpy(mh, m, 32);
    keccak::sha3_256(ek, p.ek_bytes(), mh + 32, ws.xof);
    keccak::sha3_512(mh, 64, kr, ws.xof);
    std::memcpy(ss, kr, 32);
    kpke_encrypt(p, ek, m, kr + 32, ct, ws, drv);
}

inline void mlkem_decaps_internal(const KemParams& p, const uint8_t* dk, const uint8_t* ct,
                                  uint8_t ss[32], KemWorkspace& ws, KemNttDriver& drv,
                                  int16_t injected_noise = 0) {
    const size_t dk_pke_len = static_cast<size_t>(p.k) * 384u;
    const size_t ek_len     = p.ek_bytes();
    const size_t ct_len     = p.ct_bytes();
    const uint8_t* dk_pke   = dk;
    const uint8_t* ek_pke   = dk + dk_pke_len;
    const uint8_t* h        = dk + dk_pke_len + ek_len;
    const uint8_t* z        = h + 32;

    uint8_t m_prime[32], mh[64], kr_prime[64], k_bar[32];
    kpke_decrypt(p, dk_pke, ct, m_prime, ws, drv, injected_noise);
    std::memcpy(mh, m_prime, 32);
    std::memcpy(mh + 32, h, 32);
    keccak::sha3_512(mh, 64, kr_prime, ws.xof);

    // K_bar = J(z || ct) via SHAKE256
    ws.hash_buf[0] = 0; // silence unused warning
    std::memcpy(ws.hash_buf, z, 32);
    std::memcpy(ws.hash_buf + 32, ct, ct_len);
    keccak::shake256(ws.hash_buf, 32 + ct_len, k_bar, 32, ws.xof);

    kpke_encrypt(p, ek_pke, m_prime, kr_prime + 32, ws.ct_check, ws, drv);
    uint8_t diff = 0;
    for (size_t i = 0; i < ct_len; ++i) diff |= static_cast<uint8_t>(ct[i] ^ ws.ct_check[i]);
    uint8_t mask = (diff == 0) ? 0x00u : 0xFFu;
    for (int i = 0; i < 32; ++i) ss[i] = (kr_prime[i] & ~mask) | (k_bar[i] & mask);
}

} // namespace sqc::mlkem
