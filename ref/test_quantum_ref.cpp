#include <cassert>
#include <cmath>
#include <complex>
#include <cstdio>
#include <vector>
#include "sqc_ref_q2_14.hpp"

using namespace sqc;
using cd = std::complex<double>;

static void check_close(double actual, double expected, double tol, const char* label) {
    if (std::abs(actual - expected) > tol) {
        std::fprintf(stderr, "FAIL %s: actual=%.6f expected=%.6f\n", label, actual, expected);
        assert(false);
    }
}

int main() {
    // 1. H -> H = I and H -> Z -> H = X
    {
        QuantumSimQ214 sim(1);
        sim.apply_uop(pack_uop24(QOP_H, 0, 0, 0));
        check_close(sim.prob(0), 0.5, 1e-3, "H|0> P(0)");
        check_close(sim.prob(1), 0.5, 1e-3, "H|0> P(1)");
        sim.apply_uop(pack_uop24(QOP_H, 0, 0, 0));
        check_close(sim.prob(0), 1.0, 1e-3, "HH|0> P(0)");
        check_close(sim.prob(1), 0.0, 1e-3, "HH|0> P(1)");

        sim.init_zero();
        sim.apply_uop(pack_uop24(QOP_H, 0, 0, 0));
        sim.apply_uop(pack_uop24(QOP_Z, 0, 0, 0));
        sim.apply_uop(pack_uop24(QOP_H, 0, 0, 0));
        check_close(sim.prob(0), 0.0, 1e-3, "HZH|0> P(0)");
        check_close(sim.prob(1), 1.0, 1e-3, "HZH|0> P(1)");
    }

    // 2. H -> T^4 -> H = X (verifies T complex rotation & CSD precision)
    {
        QuantumSimQ214 sim(1);
        sim.apply_uop(pack_uop24(QOP_H, 0, 0, 0));
        for (int i = 0; i < 4; ++i) sim.apply_uop(pack_uop24(QOP_T, 0, 0, 0));
        sim.apply_uop(pack_uop24(QOP_H, 0, 0, 0));
        check_close(sim.prob(0), 0.0, 1e-3, "HT^4H|0> P(0)");
        check_close(sim.prob(1), 1.0, 1e-3, "HT^4H|0> P(1)");
        assert(!sim.overflow());
    }

    // 3. Bell pair: H(0), CNOT(ctrl=0, tgt=1)
    {
        QuantumSimQ214 sim(2);
        sim.apply_uop(pack_uop24(QOP_H, 0, 0, 0));
        sim.apply_uop(pack_uop24(QOP_X, 1, 0, 1u << 0));
        check_close(sim.prob(0), 0.5, 1e-3, "Bell P(00)");
        check_close(sim.prob(1), 0.0, 1e-3, "Bell P(01)");
        check_close(sim.prob(2), 0.0, 1e-3, "Bell P(10)");
        check_close(sim.prob(3), 0.5, 1e-3, "Bell P(11)");
    }

    // 4. 3-qubit Grover search marking |101> (idx = 5)
    {
        QuantumSimQ214 sim(3);
        for (uint8_t q = 0; q < 3; ++q) sim.apply_uop(pack_uop24(QOP_H, q, 0, 0));
        // 2 Grover iterations for N=8 gives ~94.5% on |101>
        for (int it = 0; it < 2; ++it) {
            // Oracle for |101>: X(1), CCZ(ctrl={0,1}, tgt=2), X(1)
            sim.apply_uop(pack_uop24(QOP_X, 1, 0, 0));
            sim.apply_uop(pack_uop24(QOP_Z, 2, 0, (1u << 0) | (1u << 1)));
            sim.apply_uop(pack_uop24(QOP_X, 1, 0, 0));
            // Diffuser: H, X, CCZ, X, H
            for (uint8_t q = 0; q < 3; ++q) sim.apply_uop(pack_uop24(QOP_H, q, 0, 0));
            for (uint8_t q = 0; q < 3; ++q) sim.apply_uop(pack_uop24(QOP_X, q, 0, 0));
            sim.apply_uop(pack_uop24(QOP_Z, 2, 0, (1u << 0) | (1u << 1)));
            for (uint8_t q = 0; q < 3; ++q) sim.apply_uop(pack_uop24(QOP_X, q, 0, 0));
            for (uint8_t q = 0; q < 3; ++q) sim.apply_uop(pack_uop24(QOP_H, q, 0, 0));
        }
        check_close(sim.prob(5), 0.9453, 2e-3, "Grover-3 P(|101>)");
        check_close(sim.norm(), 1.0, 2e-3, "Grover-3 norm");
        assert(!sim.overflow());
    }

    for (uint8_t q = 9; q < 15; ++q) {
        QuantumSimQ214 sim(q + 1);
        const auto high_x = pack_uop32(QOP_X, 0, 0, 1u << q);
        sim.apply_uop(high_x);
        assert(sim.prob(0) == 1);
        sim.apply_uop(pack_uop32(QOP_X, q, 0, 0));
        sim.apply_uop(high_x);
        assert(sim.prob((1u << q) + 1) == 1);
        sim.apply_uop(pack_uop32(QOP_SWAP, q, 1, 1));
        assert(sim.prob(3) == 1);
        assert(!valid_gate(pack_uop24(QOP_X, 0, 0, 1u << q), q+1));
        assert(!valid_gate(high_x, q));
    }
    std::printf("[PASS] test_quantum_ref: all Q2.14 Clifford+T & Grover tests passed.\n");
    return 0;
}
