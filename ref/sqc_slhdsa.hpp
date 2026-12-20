#pragma once
// Compact NIST FIPS 205 SLH-DSA-SHA2-128f implementation for SQC-1 PQC Contrast Lab.
// Uses ESP32-S3 hardware SHA-256 (esp_sha) on target and portable SHA-256 on native host.
// Parameters: n=16, h=66, d=22, h'=3, a=6, k=33, w=16 -> pk=32B, sk=64B, sig=17088B.
#include <array>
#include <cstdint>
#include <cstring>

#if defined(ESP_PLATFORM) || defined(ARDUINO)
#include <sha/sha_core.h>
#else
#include <vector>
#endif

namespace sqc::slhdsa {

static constexpr size_t N = 16;
static constexpr size_t H = 66;
static constexpr size_t D = 22;
static constexpr size_t HP = 3; // H / D
static constexpr size_t A = 6;
static constexpr size_t K = 33;
static constexpr size_t WOTS_LEN1 = 32;
static constexpr size_t WOTS_LEN2 = 3;
static constexpr size_t WOTS_LEN  = 35;
static constexpr size_t SIG_BYTES = (1 + K * (1 + A) + H + D * WOTS_LEN) * N; // 17088 B

struct Sha256 {
#if defined(ESP_PLATFORM) || defined(ARDUINO)
    uint8_t buf[768]{};
    size_t  buflen = 0;
    void init() { buflen = 0; }
    void update(const uint8_t* data, size_t len) {
        if (len && buflen + len <= sizeof(buf)) {
            std::memcpy(buf + buflen, data, len);
            buflen += len;
        }
    }
    void final(uint8_t out[32]) {
        esp_sha(SHA2_256, buf, buflen, out);
        buflen = 0;
    }
#else
    uint32_t state[8]{};
    uint8_t  buf[64]{};
    uint64_t bitlen = 0;
    size_t   buflen = 0;

    static inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

    void compress(const uint8_t block[64]) {
        static constexpr uint32_t K256[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(block[4*i]) << 24) | (uint32_t(block[4*i+1]) << 16) |
                   (uint32_t(block[4*i+2]) << 8) | uint32_t(block[4*i+3]);
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i-15], 7) ^ rotr(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = rotr(w[i-2], 17) ^ rotr(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=state[0], b=state[1], c=state[2], d=state[3];
        uint32_t e=state[4], f=state[5], g=state[6], h=state[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = h + S1 + ch + K256[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            h = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
        state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
    }

    void init() {
        static constexpr uint32_t H0[8] = {
            0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
            0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
        };
        std::memcpy(state, H0, sizeof(state));
        bitlen = 0;
        buflen = 0;
    }

    void update(const uint8_t* data, size_t len) {
        bitlen += uint64_t(len) * 8u;
        while (len > 0) {
            size_t take = 64u - buflen;
            if (len < take) take = len;
            std::memcpy(buf + buflen, data, take);
            buflen += take;
            data += take;
            len -= take;
            if (buflen == 64u) {
                compress(buf);
                buflen = 0;
            }
        }
    }

    void final(uint8_t out[32]) {
        buf[buflen++] = 0x80;
        if (buflen > 56) {
            std::memset(buf + buflen, 0, 64 - buflen);
            compress(buf);
            buflen = 0;
        }
        std::memset(buf + buflen, 0, 56 - buflen);
        for (int i = 0; i < 8; ++i)
            buf[56 + i] = static_cast<uint8_t>((bitlen >> (56 - 8 * i)) & 0xFFu);
        compress(buf);
        for (int i = 0; i < 8; ++i) {
            out[4*i+0] = static_cast<uint8_t>((state[i] >> 24) & 0xFFu);
            out[4*i+1] = static_cast<uint8_t>((state[i] >> 16) & 0xFFu);
            out[4*i+2] = static_cast<uint8_t>((state[i] >> 8)  & 0xFFu);
            out[4*i+3] = static_cast<uint8_t>(state[i] & 0xFFu);
        }
    }
#endif
};

// FIPS 205 compressed 22-byte ADRS helper (stores uncompressed fields for clarity)
struct Adrs {
    uint8_t d[32]{};
    void set_layer(uint32_t v)      { d[3] = uint8_t(v); }
    void set_tree(uint64_t v)       { for (int i=0;i<8;++i) d[8+i] = uint8_t((v >> (56 - 8*i)) & 0xFFu); }
    void set_type(uint32_t t)       { std::memset(d + 16, 0, 16); d[19] = uint8_t(t); }
    void set_u32(int byte_off, uint32_t v) {
        d[byte_off+0] = uint8_t((v >> 24) & 0xFFu);
        d[byte_off+1] = uint8_t((v >> 16) & 0xFFu);
        d[byte_off+2] = uint8_t((v >> 8)  & 0xFFu);
        d[byte_off+3] = uint8_t(v & 0xFFu);
    }
    void set_keypair(uint32_t v)    { set_u32(20, v); }
    void set_chain(uint32_t v)      { set_u32(24, v); }
    void set_tree_height(uint32_t v){ set_u32(24, v); }
    void set_hash(uint32_t v)       { set_u32(28, v); }
    void set_tree_index(uint32_t v) { set_u32(28, v); }

    void compress(uint8_t out[22]) const {
        out[0] = d[3];
        std::memcpy(out + 1, d + 8, 8);
        out[9] = d[19];
        std::memcpy(out + 10, d + 20, 12);
    }
};

static constexpr uint32_t ADRS_WOTS_HASH = 0;
static constexpr uint32_t ADRS_WOTS_PK   = 1;
static constexpr uint32_t ADRS_TREE      = 2;
static constexpr uint32_t ADRS_FORS_TREE = 3;
static constexpr uint32_t ADRS_FORS_ROOTS= 4;
static constexpr uint32_t ADRS_WOTS_PRF  = 5;
static constexpr uint32_t ADRS_FORS_PRF  = 6;

struct Workspace {
    Sha256 sha;
    uint32_t hash_calls = 0;
    uint8_t pk[32]{};
    uint8_t sk[64]{};
    uint8_t sig[SIG_BYTES]{};

    // SHA-256 compressed tweakable hash: H(PK.seed || zeros(48) || ADRS^c || data)
    void thash(const uint8_t pk_seed[N], const Adrs& adrs,
               const uint8_t* in, size_t blocks, uint8_t out[N]) {
        uint8_t hdr[64 + 22]{};
        std::memcpy(hdr, pk_seed, N);
        adrs.compress(hdr + 64);
        uint8_t digest[32];
        sha.init();
        sha.update(hdr, 64 + 22);
        sha.update(in, blocks * N);
        sha.final(digest);
        std::memcpy(out, digest, N);
        ++hash_calls;
    }

    void prf(const uint8_t pk_seed[N], const uint8_t sk_seed[N], const Adrs& adrs, uint8_t out[N]) {
        thash(pk_seed, adrs, sk_seed, 1, out);
    }

    void hmac_sha256(const uint8_t* key, size_t key_len, const uint8_t* a, size_t alen,
                     const uint8_t* b, size_t blen, uint8_t out[32]) {
        uint8_t pad[64]{};
        if (key_len <= 64) std::memcpy(pad, key, key_len);
        for (int i = 0; i < 64; ++i) pad[i] ^= 0x36u;
        sha.init();
        sha.update(pad, 64);
        sha.update(a, alen);
        sha.update(b, blen);
        uint8_t inner[32];
        sha.final(inner);

        for (int i = 0; i < 64; ++i) pad[i] ^= (0x36u ^ 0x5Cu);
        sha.init();
        sha.update(pad, 64);
        sha.update(inner, 32);
        sha.final(out);
        hash_calls += 2;
    }

    void prf_msg(const uint8_t sk_prf[N], const uint8_t opt_rand[N],
                 const uint8_t* msg, size_t msg_len, uint8_t out[N]) {
        uint8_t mac[32];
        hmac_sha256(sk_prf, N, opt_rand, N, msg, msg_len, mac);
        std::memcpy(out, mac, N);
    }

    void h_msg(const uint8_t r[N], const uint8_t pk_seed[N], const uint8_t pk_root[N],
               const uint8_t* msg, size_t msg_len, uint8_t out[34]) {
        uint8_t seed[N + N + 32];
        std::memcpy(seed, r, N);
        std::memcpy(seed + N, pk_seed, N);
        sha.init();
        sha.update(r, N);
        sha.update(pk_seed, N);
        sha.update(pk_root, N);
        sha.update(msg, msg_len);
        sha.final(seed + 2 * N);
        ++hash_calls;

        // MGF1-SHA-256 for 34 bytes (2 counter blocks)
        uint8_t blk[sizeof(seed) + 4];
        std::memcpy(blk, seed, sizeof(seed));
        uint8_t dig[32];
        for (uint32_t ctr = 0; ctr < 2; ++ctr) {
            blk[sizeof(seed) + 0] = 0;
            blk[sizeof(seed) + 1] = 0;
            blk[sizeof(seed) + 2] = 0;
            blk[sizeof(seed) + 3] = uint8_t(ctr);
            sha.init();
            sha.update(blk, sizeof(blk));
            sha.final(dig);
            ++hash_calls;
            size_t take = (ctr == 0) ? 32 : 2;
            std::memcpy(out + ctr * 32, dig, take);
        }
    }

    void wots_chain(uint8_t x[N], uint32_t start, uint32_t steps,
                    const uint8_t pk_seed[N], Adrs& adrs) {
        for (uint32_t i = start; i < start + steps; ++i) {
            adrs.set_hash(i);
            thash(pk_seed, adrs, x, 1, x);
        }
    }

    static void wots_lengths(const uint8_t msg[N], uint8_t lens[WOTS_LEN]) {
        uint32_t csum = 0;
        for (size_t i = 0; i < N; ++i) {
            lens[2 * i]     = uint8_t(msg[i] >> 4);
            lens[2 * i + 1] = uint8_t(msg[i] & 0x0Fu);
            csum += (15u - lens[2 * i]) + (15u - lens[2 * i + 1]);
        }
        csum <<= 4;
        lens[32] = uint8_t((csum >> 12) & 0xFu);
        lens[33] = uint8_t((csum >> 8)  & 0xFu);
        lens[34] = uint8_t((csum >> 4)  & 0xFu);
    }

    void wots_pkgen(const uint8_t sk_seed[N], const uint8_t pk_seed[N],
                    const Adrs& base_adrs, uint8_t out_pk[N]) {
        Adrs prf_adrs = base_adrs;
        prf_adrs.set_type(ADRS_WOTS_PRF);
        prf_adrs.set_keypair(uint32_t((base_adrs.d[22] << 8) | base_adrs.d[23]));
        std::memcpy(prf_adrs.d + 20, base_adrs.d + 20, 4);

        Adrs h_adrs = base_adrs;
        h_adrs.set_type(ADRS_WOTS_HASH);
        std::memcpy(h_adrs.d + 20, base_adrs.d + 20, 4);

        uint8_t tmp[WOTS_LEN * N];
        for (uint32_t i = 0; i < WOTS_LEN; ++i) {
            prf_adrs.set_chain(i);
            prf(pk_seed, sk_seed, prf_adrs, tmp + i * N);
            h_adrs.set_chain(i);
            wots_chain(tmp + i * N, 0, 15, pk_seed, h_adrs);
        }
        Adrs pk_adrs = base_adrs;
        pk_adrs.set_type(ADRS_WOTS_PK);
        std::memcpy(pk_adrs.d + 20, base_adrs.d + 20, 4);
        thash(pk_seed, pk_adrs, tmp, WOTS_LEN, out_pk);
    }

    void xmss_node(const uint8_t sk_seed[N], const uint8_t pk_seed[N],
                   uint32_t layer, uint64_t tree, uint32_t idx, uint32_t height, uint8_t out[N]) {
        Adrs adrs;
        adrs.set_layer(layer);
        adrs.set_tree(tree);
        if (height == 0) {
            adrs.set_type(ADRS_WOTS_HASH);
            adrs.set_keypair(idx);
            wots_pkgen(sk_seed, pk_seed, adrs, out);
            return;
        }
        uint8_t left[N], right[N];
        xmss_node(sk_seed, pk_seed, layer, tree, 2 * idx, height - 1, left);
        xmss_node(sk_seed, pk_seed, layer, tree, 2 * idx + 1, height - 1, right);
        uint8_t pair[2 * N];
        std::memcpy(pair, left, N);
        std::memcpy(pair + N, right, N);
        adrs.set_type(ADRS_TREE);
        adrs.set_tree_height(height);
        adrs.set_tree_index(idx);
        thash(pk_seed, adrs, pair, 2, out);
    }

    void xmss_sign(const uint8_t msg[N], const uint8_t sk_seed[N], const uint8_t pk_seed[N],
                   uint32_t layer, uint64_t tree, uint32_t idx, uint8_t* sig_out, uint8_t root_out[N]) {
        uint8_t lens[WOTS_LEN];
        wots_lengths(msg, lens);
        Adrs prf_adrs, h_adrs;
        prf_adrs.set_layer(layer); prf_adrs.set_tree(tree);
        prf_adrs.set_type(ADRS_WOTS_PRF); prf_adrs.set_keypair(idx);
        h_adrs.set_layer(layer); h_adrs.set_tree(tree);
        h_adrs.set_type(ADRS_WOTS_HASH); h_adrs.set_keypair(idx);

        for (uint32_t i = 0; i < WOTS_LEN; ++i) {
            prf_adrs.set_chain(i);
            prf(pk_seed, sk_seed, prf_adrs, sig_out + i * N);
            h_adrs.set_chain(i);
            wots_chain(sig_out + i * N, 0, lens[i], pk_seed, h_adrs);
        }
        uint8_t* auth = sig_out + WOTS_LEN * N;
        for (uint32_t j = 0; j < HP; ++j) {
            uint32_t sibling = (idx >> j) ^ 1u;
            xmss_node(sk_seed, pk_seed, layer, tree, sibling, j, auth + j * N);
        }
        // Compute root via auth path
        uint8_t pks[WOTS_LEN * N];
        for (uint32_t i = 0; i < WOTS_LEN; ++i) {
            std::memcpy(pks + i * N, sig_out + i * N, N);
            h_adrs.set_chain(i);
            wots_chain(pks + i * N, lens[i], 15u - lens[i], pk_seed, h_adrs);
        }
        Adrs pk_adrs;
        pk_adrs.set_layer(layer); pk_adrs.set_tree(tree);
        pk_adrs.set_type(ADRS_WOTS_PK); pk_adrs.set_keypair(idx);
        uint8_t node[N];
        thash(pk_seed, pk_adrs, pks, WOTS_LEN, node);

        Adrs t_adrs;
        t_adrs.set_layer(layer); t_adrs.set_tree(tree); t_adrs.set_type(ADRS_TREE);
        for (uint32_t j = 0; j < HP; ++j) {
            t_adrs.set_tree_height(j + 1);
            t_adrs.set_tree_index(idx >> (j + 1));
            uint8_t pair[2 * N];
            if (((idx >> j) & 1u) == 0) {
                std::memcpy(pair, node, N);
                std::memcpy(pair + N, auth + j * N, N);
            } else {
                std::memcpy(pair, auth + j * N, N);
                std::memcpy(pair + N, node, N);
            }
            thash(pk_seed, t_adrs, pair, 2, node);
        }
        std::memcpy(root_out, node, N);
    }

    static void xmss_pk_from_sig(Workspace& ws, uint32_t idx, const uint8_t* xsig, const uint8_t msg[N],
                                 const uint8_t pk_seed[N], uint32_t layer, uint64_t tree, uint8_t root_out[N]) {
        uint8_t lens[WOTS_LEN];
        wots_lengths(msg, lens);
        Adrs h_adrs;
        h_adrs.set_layer(layer); h_adrs.set_tree(tree);
        h_adrs.set_type(ADRS_WOTS_HASH); h_adrs.set_keypair(idx);
        uint8_t pks[WOTS_LEN * N];
        for (uint32_t i = 0; i < WOTS_LEN; ++i) {
            std::memcpy(pks + i * N, xsig + i * N, N);
            h_adrs.set_chain(i);
            ws.wots_chain(pks + i * N, lens[i], 15u - lens[i], pk_seed, h_adrs);
        }
        Adrs pk_adrs;
        pk_adrs.set_layer(layer); pk_adrs.set_tree(tree);
        pk_adrs.set_type(ADRS_WOTS_PK); pk_adrs.set_keypair(idx);
        uint8_t node[N];
        ws.thash(pk_seed, pk_adrs, pks, WOTS_LEN, node);

        const uint8_t* auth = xsig + WOTS_LEN * N;
        Adrs t_adrs;
        t_adrs.set_layer(layer); t_adrs.set_tree(tree); t_adrs.set_type(ADRS_TREE);
        for (uint32_t j = 0; j < HP; ++j) {
            t_adrs.set_tree_height(j + 1);
            t_adrs.set_tree_index(idx >> (j + 1));
            uint8_t pair[2 * N];
            if (((idx >> j) & 1u) == 0) {
                std::memcpy(pair, node, N);
                std::memcpy(pair + N, auth + j * N, N);
            } else {
                std::memcpy(pair, auth + j * N, N);
                std::memcpy(pair + N, node, N);
            }
            ws.thash(pk_seed, t_adrs, pair, 2, node);
        }
        std::memcpy(root_out, node, N);
    }

    void fors_node(const uint8_t sk_seed[N], const uint8_t pk_seed[N], uint64_t tree,
                   uint32_t kp, uint32_t idx, uint32_t height, uint8_t out[N]) {
        if (height == 0) {
            Adrs prf_adrs, t_adrs;
            prf_adrs.set_tree(tree); prf_adrs.set_type(ADRS_FORS_PRF);
            prf_adrs.set_keypair(kp); prf_adrs.set_tree_index(idx);
            uint8_t sk_val[N];
            prf(pk_seed, sk_seed, prf_adrs, sk_val);
            t_adrs.set_tree(tree); t_adrs.set_type(ADRS_FORS_TREE);
            t_adrs.set_keypair(kp); t_adrs.set_tree_index(idx);
            thash(pk_seed, t_adrs, sk_val, 1, out);
            return;
        }
        uint8_t l[N], r[N], pair[2 * N];
        fors_node(sk_seed, pk_seed, tree, kp, 2 * idx, height - 1, l);
        fors_node(sk_seed, pk_seed, tree, kp, 2 * idx + 1, height - 1, r);
        std::memcpy(pair, l, N);
        std::memcpy(pair + N, r, N);
        Adrs adrs;
        adrs.set_tree(tree); adrs.set_type(ADRS_FORS_TREE);
        adrs.set_keypair(kp); adrs.set_tree_height(height); adrs.set_tree_index(idx);
        thash(pk_seed, adrs, pair, 2, out);
    }

    static uint32_t extract_fors_idx(const uint8_t md[25], size_t i) {
        size_t bit_off = i * A;
        uint32_t v = 0;
        for (size_t b = 0; b < A; ++b) {
            size_t p = bit_off + b;
            uint32_t bit = (md[p >> 3] >> (7u - (p & 7u))) & 1u;
            v = (v << 1) | bit;
        }
        return v;
    }

    void keygen(const uint8_t seed48[48]) {
        std::memcpy(sk, seed48, 48); // SK.seed | SK.prf | PK.seed
        std::memcpy(pk, seed48 + 32, 16); // PK.seed
        xmss_node(sk, pk, D - 1, 0, 0, HP, pk + 16);
        std::memcpy(sk + 48, pk + 16, 16);
        hash_calls = 0;
    }

    // FIPS 205 algorithms 22 and 24, pure SLH-DSA. opt_rand = PK.seed
    // is reserved for deterministic tests. Firmware supplies fresh randomness.
    bool sign(const uint8_t* msg, size_t len, const uint8_t opt_rand[N],
              const uint8_t* ctx = nullptr, size_t ctx_len = 0) {
        const uint8_t* m = format_message(msg, len, ctx, ctx_len);
        if (!m || !opt_rand) return false;
        sign_internal(m, len + ctx_len + 2, opt_rand);
        return true;
    }

    bool verify(const uint8_t* msg, size_t len, const uint8_t* signature,
                const uint8_t* ctx = nullptr, size_t ctx_len = 0, size_t sig_len = SIG_BYTES) {
        if (!signature || sig_len != SIG_BYTES) return false;
        const uint8_t* m = format_message(msg, len, ctx, ctx_len);
        return m && verify_internal(m, len + ctx_len + 2, signature);
    }

private:
#if defined(ESP_PLATFORM) || defined(ARDUINO)
    // Bound messages so the entire formatted input and HMAC header fit Sha256::buf.
    std::array<uint8_t, 2 + 255 + 200> formatted{};
#else
    std::vector<uint8_t> formatted;
#endif
    const uint8_t* format_message(const uint8_t* msg, size_t len,
                                  const uint8_t* ctx, size_t ctx_len) {
        if (ctx_len > 255 || (!ctx && ctx_len) || (!msg && len) ||
            len > SIZE_MAX - 2 - ctx_len) return nullptr;
#if defined(ESP_PLATFORM) || defined(ARDUINO)
        if (len > 200) return nullptr;
#else
        formatted.resize(2 + ctx_len + len);
#endif
        formatted[0] = 0;
        formatted[1] = static_cast<uint8_t>(ctx_len);
        if (ctx_len) std::memcpy(formatted.data() + 2, ctx, ctx_len);
        if (len) std::memcpy(formatted.data() + 2 + ctx_len, msg, len);
        return formatted.data();
    }

    void sign_internal(const uint8_t* msg, size_t msg_len, const uint8_t opt_rand[N]) {
        hash_calls = 0;
        const uint8_t* sk_seed = sk;
        const uint8_t* sk_prf  = sk + 16;
        const uint8_t* pk_seed = sk + 32;
        const uint8_t* pk_root = sk + 48;

        uint8_t* r_sig = sig;
        prf_msg(sk_prf, opt_rand, msg, msg_len, r_sig);

        uint8_t digest[34];
        h_msg(r_sig, pk_seed, pk_root, msg, msg_len, digest);
        uint64_t idx_tree = 0;
        for (int i = 0; i < 8; ++i) idx_tree = (idx_tree << 8) | digest[25 + i];
        idx_tree &= ((uint64_t(1) << 63) - 1u);
        uint32_t idx_leaf = digest[33] & 0x7u;

        // FORS sign
        uint8_t* fsig = sig + N;
        uint8_t roots[K * N];
        Adrs prf_adrs, t_adrs;
        prf_adrs.set_tree(idx_tree); prf_adrs.set_type(ADRS_FORS_PRF); prf_adrs.set_keypair(idx_leaf);
        t_adrs.set_tree(idx_tree); t_adrs.set_type(ADRS_FORS_TREE); t_adrs.set_keypair(idx_leaf);
        for (size_t i = 0; i < K; ++i) {
            uint32_t idx = extract_fors_idx(digest, i);
            uint32_t off = uint32_t(i) << A;
            prf_adrs.set_tree_index(off + idx);
            prf(pk_seed, sk_seed, prf_adrs, fsig);
            uint8_t node[N];
            t_adrs.set_tree_height(0);
            t_adrs.set_tree_index(off + idx);
            thash(pk_seed, t_adrs, fsig, 1, node);
            fsig += N;
            for (uint32_t j = 0; j < A; ++j) {
                uint32_t s = ((idx >> j) ^ 1u) << 0;
                uint8_t* auth_j = fsig + j * N;
                fors_node(sk_seed, pk_seed, idx_tree, idx_leaf, (uint32_t(i) << (A - j)) + s, j, auth_j);
                t_adrs.set_tree_height(j + 1);
                t_adrs.set_tree_index((uint32_t(i) << (A - j - 1)) + (idx >> (j + 1)));
                uint8_t pair[2 * N];
                if (((idx >> j) & 1u) == 0) {
                    std::memcpy(pair, node, N); std::memcpy(pair + N, auth_j, N);
                } else {
                    std::memcpy(pair, auth_j, N); std::memcpy(pair + N, node, N);
                }
                thash(pk_seed, t_adrs, pair, 2, node);
            }
            std::memcpy(roots + i * N, node, N);
            fsig += A * N;
        }
        Adrs r_adrs;
        r_adrs.set_tree(idx_tree); r_adrs.set_type(ADRS_FORS_ROOTS); r_adrs.set_keypair(idx_leaf);
        uint8_t cur[N];
        thash(pk_seed, r_adrs, roots, K, cur);

        // Hypertree sign
        uint8_t* ht_sig = sig + N + K * (1 + A) * N;
        uint64_t tree = idx_tree;
        uint32_t leaf = idx_leaf;
        for (uint32_t layer = 0; layer < D; ++layer) {
            xmss_sign(cur, sk_seed, pk_seed, layer, tree, leaf, ht_sig, cur);
            ht_sig += (WOTS_LEN + HP) * N;
            leaf = uint32_t(tree & 0x7u);
            tree >>= HP;
        }
    }

    bool verify_internal(const uint8_t* msg, size_t msg_len, const uint8_t* s_in) {
        hash_calls = 0;
        const uint8_t* pk_seed = pk;
        const uint8_t* pk_root = pk + 16;

        uint8_t digest[34];
        h_msg(s_in, pk_seed, pk_root, msg, msg_len, digest);
        uint64_t idx_tree = 0;
        for (int i = 0; i < 8; ++i) idx_tree = (idx_tree << 8) | digest[25 + i];
        idx_tree &= ((uint64_t(1) << 63) - 1u);
        uint32_t idx_leaf = digest[33] & 0x7u;

        const uint8_t* fsig = s_in + N;
        uint8_t roots[K * N];
        Adrs t_adrs;
        t_adrs.set_tree(idx_tree); t_adrs.set_type(ADRS_FORS_TREE); t_adrs.set_keypair(idx_leaf);
        for (size_t i = 0; i < K; ++i) {
            uint32_t idx = extract_fors_idx(digest, i);
            uint32_t off = uint32_t(i) << A;
            uint8_t node[N];
            t_adrs.set_tree_height(0);
            t_adrs.set_tree_index(off + idx);
            thash(pk_seed, t_adrs, fsig, 1, node);
            fsig += N;
            for (uint32_t j = 0; j < A; ++j) {
                const uint8_t* auth_j = fsig + j * N;
                t_adrs.set_tree_height(j + 1);
                t_adrs.set_tree_index((uint32_t(i) << (A - j - 1)) + (idx >> (j + 1)));
                uint8_t pair[2 * N];
                if (((idx >> j) & 1u) == 0) {
                    std::memcpy(pair, node, N); std::memcpy(pair + N, auth_j, N);
                } else {
                    std::memcpy(pair, auth_j, N); std::memcpy(pair + N, node, N);
                }
                thash(pk_seed, t_adrs, pair, 2, node);
            }
            std::memcpy(roots + i * N, node, N);
            fsig += A * N;
        }
        Adrs r_adrs;
        r_adrs.set_tree(idx_tree); r_adrs.set_type(ADRS_FORS_ROOTS); r_adrs.set_keypair(idx_leaf);
        uint8_t cur[N];
        thash(pk_seed, r_adrs, roots, K, cur);

        const uint8_t* ht_sig = s_in + N + K * (1 + A) * N;
        uint64_t tree = idx_tree;
        uint32_t leaf = idx_leaf;
        for (uint32_t layer = 0; layer < D; ++layer) {
            xmss_pk_from_sig(*this, leaf, ht_sig, cur, pk_seed, layer, tree, cur);
            ht_sig += (WOTS_LEN + HP) * N;
            leaf = uint32_t(tree & 0x7u);
            tree >>= HP;
        }
        return std::memcmp(cur, pk_root, N) == 0;
    }
};

} // namespace sqc::slhdsa
