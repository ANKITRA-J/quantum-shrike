#include <cassert>
#include <cstdio>
#include <memory>
#include "sqc_pqc_full.hpp"
#include "sqc_slhdsa.hpp"

using namespace sqc;
using namespace sqc::mlkem;

static Poly schoolbook_mul(const Poly& a, const Poly& b) {
    Poly res{};
    for (size_t i = 0; i < MLKEM_N; ++i) {
        for (size_t j = 0; j < MLKEM_N; ++j) {
            uint16_t p = static_cast<uint16_t>((uint32_t(a[i]) * b[j]) % MLKEM_Q);
            if (i + j < MLKEM_N) {
                res[i + j] = mod_add(res[i + j], p);
            } else {
                res[i + j - MLKEM_N] = mod_sub(res[i + j - MLKEM_N], p);
            }
        }
    }
    return res;
}

int main() {
    // 1. Exhaustive edge check + spot check of 12-cycle bitserial modmul
    const uint16_t edges[] = {0, 1, 2, 17, 1664, 1665, 3073, 3327, 3328};
    for (uint16_t a : edges) {
        for (uint16_t b = 0; b < MLKEM_Q; ++b) {
            uint16_t got = bitserial_modmul_3329(a, b);
            uint16_t exp = static_cast<uint16_t>((uint32_t(a) * b) % MLKEM_Q);
            assert(got == exp);
        }
    }

    // 2. Round-trip NTT -> INTT and polynomial multiplication mod (X^256 + 1, 3329)
    TwiddleTables tw;
    Poly a{}, b{};
    uint32_t rng = 0x12345678u;
    for (size_t i = 0; i < MLKEM_N; ++i) {
        rng = rng * 1664525u + 1013904223u;
        a[i] = static_cast<uint16_t>(rng % MLKEM_Q);
        rng = rng * 1664525u + 1013904223u;
        b[i] = static_cast<uint16_t>(rng % MLKEM_Q);
    }

    Poly a_ntt = a;
    ntt_forward(a_ntt, tw);
    Poly a_back = a_ntt;
    ntt_inverse_hw(a_back, tw);
    assert(a_back == a);

    Poly b_ntt = b;
    ntt_forward(b_ntt, tw);
    Poly acc{};
    basemul_acc(a_ntt, b_ntt, acc, tw);
    ntt_inverse_hw(acc, tw);

    Poly ref = schoolbook_mul(a, b);
    assert(acc == ref);

    std::printf("[PASS] test_mlkem_ref: bitserial modmul, NTT/INTT & basemul_acc match FIPS 203.\n");

    // 3. Keccak SHA3-256(""); SHA3-512("abc") known-answer checks (NIST FIPS 202)
    auto kem_ws = std::make_unique<sqc::mlkem::KemWorkspace>();
    uint8_t d256[32]{}, d512[64]{};
    sqc::mlkem::keccak::sha3_256(nullptr, 0, d256, kem_ws->xof);
    assert(d256[0] == 0xA7 && d256[1] == 0xFF && d256[2] == 0xC6 && d256[31] == 0x4A);
    sqc::mlkem::keccak::sha3_512(reinterpret_cast<const uint8_t*>("abc"), 3, d512, kem_ws->xof);
    assert(d512[0] == 0xB7 && d512[1] == 0x51 && d512[2] == 0x85 && d512[63] == 0xF0);

    // 4. Full ML-KEM-512 / 768 / 1024 KeyGen -> Encaps -> Decaps + FO bit-flip + LWE noise threshold
    KemNttDriver drv;
    uint8_t d[32]{}, z[32]{}, m[32]{}, ss_enc[32]{}, ss_dec[32]{}, ss_bad[32]{};
    for (int i = 0; i < 32; ++i) { d[i] = uint8_t(i); z[i] = uint8_t(0x80 + i); m[i] = uint8_t(0x40 ^ i); }
    for (const KemParams& kp : {MLKEM_512, MLKEM_768, MLKEM_1024}) {
        mlkem_keygen_internal(kp, d, z, kem_ws->ek, kem_ws->dk, *kem_ws, drv);
        mlkem_encaps_internal(kp, kem_ws->ek, m, ss_enc, kem_ws->ct, *kem_ws, drv);
        mlkem_decaps_internal(kp, kem_ws->dk, kem_ws->ct, ss_dec, *kem_ws, drv, 0);
        assert(std::memcmp(ss_enc, ss_dec, 32) == 0);
        assert(kem_ws->last_dec_margin > 200);
        // FO implicit rejection: flip 1 bit in ct -> ss_bad != ss_enc
        kem_ws->ct[10] ^= 0x01;
        mlkem_decaps_internal(kp, kem_ws->dk, kem_ws->ct, ss_bad, *kem_ws, drv, 0);
        assert(std::memcmp(ss_enc, ss_bad, 32) != 0);
    }
    std::printf("[PASS] test_mlkem_ref: FIPS 203 ML-KEM-512/768/1024 + FO tamper check passed.\n");

    // 5. Full FIPS 205 SLH-DSA-SHA2-128f KeyGen -> Sign -> Verify + tamper check
    auto slh_ws = std::make_unique<sqc::slhdsa::Workspace>();
    uint8_t seed48[48]{}, opt_rand[16]{};
    for (int i = 0; i < 48; ++i) seed48[i] = uint8_t(i + 1);
    const uint8_t test_msg[] = "SQC-1 Shrike-Fi PQC Lab";
    slh_ws->keygen(seed48);
    assert(!slh_ws->sign(test_msg, sizeof(test_msg) - 1, opt_rand, test_msg, 256));
    assert(slh_ws->sign(test_msg, sizeof(test_msg) - 1, opt_rand));
    assert(!slh_ws->verify(test_msg, sizeof(test_msg) - 1, slh_ws->sig, test_msg, 1));
    assert(slh_ws->verify(test_msg, sizeof(test_msg) - 1, slh_ws->sig));
    slh_ws->sig[100] ^= 0x80;
    assert(!slh_ws->verify(test_msg, sizeof(test_msg) - 1, slh_ws->sig));
    std::printf("[PASS] test_mlkem_ref: FIPS 205 SLH-DSA-SHA2-128f sign/verify/tamper passed (%u hashes).\n",
                slh_ws->hash_calls);
    return 0;
}
