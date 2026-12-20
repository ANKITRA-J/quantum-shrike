// Selected public NIST ACVP internalProjection cases, see docs/TESTING.md.
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include "sqc_pqc_full.hpp"
#include "sqc_slhdsa.hpp"

using namespace sqc::mlkem;
using Bytes = std::vector<uint8_t>;

static Bytes read_hex(size_t size = SIZE_MAX) {
    std::string str;
    if (!(std::cin >> str)) throw std::runtime_error("Incomplete ACVP fixture");
    if (str == "-") str.clear();
    if (str.size() % 2 || (size != SIZE_MAX && str.size() != size * 2))
        throw std::runtime_error("Invalid fixture size");
    Bytes bytes;
    for (size_t i = 0; i < str.size(); i += 2)
        bytes.push_back(static_cast<uint8_t>(std::stoul(str.substr(i, 2), nullptr, 16)));
    return bytes;
}

static bool equal_bytes(const Bytes& expected, const uint8_t* data) {
    return std::equal(expected.begin(), expected.end(), data);
}

static bool slh_case(bool sign) {
    sqc::slhdsa::Workspace slh{};
    if (!sign) {
        auto seed = read_hex(16), sf = read_hex(16), ps = read_hex(16);
        auto sk = read_hex(64), pk = read_hex(32);
        seed.insert(seed.end(), sf.begin(), sf.end());
        seed.insert(seed.end(), ps.begin(), ps.end());
        slh.keygen(seed.data());
        return equal_bytes(sk, slh.sk) && equal_bytes(pk, slh.pk);
    }
    auto sk = read_hex(64), pk = read_hex(32), msg = read_hex(), ctx = read_hex();
    auto sig = read_hex(sqc::slhdsa::SIG_BYTES);
    std::copy(sk.begin(), sk.end(), slh.sk);
    std::copy(pk.begin(), pk.end(), slh.pk);
    return slh.sign(msg.data(), msg.size(), pk.data(), ctx.data(), ctx.size()) &&
           equal_bytes(sig, slh.sig) &&
           slh.verify(msg.data(), msg.size(), sig.data(), ctx.data(), ctx.size(), sig.size());
}

static bool kem_case(const std::string& mode, KemParams kp) {
    KemWorkspace ws{};
    KemNttDriver drv;
    uint8_t ss[32]{};
    if (mode == "keyGen") {
        auto d = read_hex(32), z = read_hex(32);
        auto ek = read_hex(kp.ek_bytes()), dk = read_hex(kp.dk_bytes());
        mlkem_keygen_internal(kp, d.data(), z.data(), ws.ek, ws.dk, ws, drv);
        return equal_bytes(ek, ws.ek) && equal_bytes(dk, ws.dk);
    }
    if (mode == "encapsulation") {
        auto ek = read_hex(kp.ek_bytes()), m = read_hex(32), c = read_hex(kp.ct_bytes()), k = read_hex(32);
        mlkem_encaps_internal(kp, ek.data(), m.data(), ss, ws.ct, ws, drv);
        return equal_bytes(c, ws.ct) && equal_bytes(k, ss);
    }
    if (mode == "decapsulation") {
        auto dk = read_hex(kp.dk_bytes()), c = read_hex(kp.ct_bytes()), k = read_hex(32);
        mlkem_decaps_internal(kp, dk.data(), c.data(), ss, ws, drv);
        return equal_bytes(k, ss);
    }
    return false;
}

int main() {
    int id, count = 0;
    std::string mode, scheme;
    while (std::cin >> mode >> scheme >> id) {
        bool ok = scheme == "SLH-DSA-SHA2-128f" ? slh_case(mode == "signature") :
                  kem_case(mode, scheme == "ML-KEM-512" ? MLKEM_512 :
                                 scheme == "ML-KEM-768" ? MLKEM_768 : MLKEM_1024);
        if (!ok) {
            std::cerr << scheme << " " << mode << " mismatch in ACVP case " << id << "\n";
            return 1;
        }
        ++count;
    }
    if (count != 197) return 1;
    std::cout << "[PASS] 197 NIST ACVP cases (180 ML-KEM, 10 SLH keygen, 7 pure signatures)\n";
}
