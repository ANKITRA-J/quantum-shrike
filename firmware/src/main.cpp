#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include "ShrikeFiFPGA.h"
#include "shrike_fi_pins.h"
#include "sqc_protocol.h"
#include "sqc_pqc_full.hpp"
#include "sqc_slhdsa.hpp"

static ShrikeFiFPGA g_fpga;
static uint8_t g_personality = sqc::FPGA_NONE;

// ---- Quantum State & Telemetry (static to avoid 8 KB loopTask stack overflow) ----
struct SwAmp { int16_t re; int16_t im; };
#ifndef SQC_MAX_QUBITS
#define SQC_MAX_QUBITS 12
#endif
static_assert(SQC_MAX_QUBITS >= 12 && SQC_MAX_QUBITS <= 15, "Unsupported state width");
static SwAmp g_sw_state[1u << SQC_MAX_QUBITS];
static uint8_t g_last_n_qubits = 0;
static struct QuantumMetrics {
    uint8_t  backend     = sqc::BACKEND_ESP32_SW;
    uint8_t  n_qubits    = 0;
    uint8_t  overflow    = 0;
    uint32_t fpga_cycles = 0;
    uint32_t fpga_us     = 0;
    uint32_t spi_us      = 0;
    uint32_t total_us    = 0;
    uint32_t tile_ops    = 0;
} g_metrics;

alignas(4) static uint8_t g_spi_tx[2056];
alignas(4) static uint8_t g_spi_rx[2056];
static uint8_t g_rsp_buf[4096];

// ---- PQC Workspaces (static) ----
static sqc::mlkem::KemWorkspace g_kem_ws;
static sqc::slhdsa::Workspace   g_slh_ws;

static int16_t sw_csd_inv_sqrt2(int32_t v18) {
    int64_t x = v18;
    int64_t prod = x * sqc::Q214_INV_SQRT2;
    int64_t rnd = (prod >= 0) ? ((prod + (1LL << 13)) >> 14) : -(((-prod) + (1LL << 13)) >> 14);
    if (rnd > 32767) return 32767;
    if (rnd < -32768) return -32768;
    return (int16_t)rnd;
}

static void sw_run_circuit(uint8_t n_qubits, uint8_t n_uops, const sqc::Gate* gates) {
    size_t n = size_t{1} << n_qubits;
    memset(g_sw_state, 0, n * sizeof(SwAmp));
    g_sw_state[0].re = sqc::Q214_ONE;

    for (uint8_t u = 0; u < n_uops; ++u) {
        const auto [op, tgt, swp, ctrl] = gates[u];

        if (op == sqc::QOP_INIT_ZERO) {
            memset(g_sw_state, 0, n * sizeof(SwAmp));
            g_sw_state[0].re = sqc::Q214_ONE;
            continue;
        }
        if (op == sqc::QOP_SWAP) {
            size_t ba = size_t{1} << tgt, bb = size_t{1} << swp;
            for (size_t i = 0; i < n; ++i) {
                if ((i & ctrl) == ctrl && !(i & ba) && (i & bb)) {
                    size_t j = (i | ba) & ~bb;
                    SwAmp tmp = g_sw_state[i];
                    g_sw_state[i] = g_sw_state[j];
                    g_sw_state[j] = tmp;
                }
            }
            continue;
        }
        size_t tmask = size_t{1} << tgt;
        for (size_t i0 = 0; i0 < n; ++i0) {
            if ((i0 & tmask) || (i0 & ctrl) != ctrl) continue;
            size_t i1 = i0 | tmask;
            SwAmp a0 = g_sw_state[i0], a1 = g_sw_state[i1], b0 = a0, b1 = a1;
            switch (op) {
                case sqc::QOP_X: b0 = a1; b1 = a0; break;
                case sqc::QOP_Y: b0 = {a1.im, (int16_t)-a1.re}; b1 = {(int16_t)-a0.im, a0.re}; break;
                case sqc::QOP_Z: b1 = {(int16_t)-a1.re, (int16_t)-a1.im}; break;
                case sqc::QOP_H:
                    b0 = {sw_csd_inv_sqrt2((int32_t)a0.re + a1.re), sw_csd_inv_sqrt2((int32_t)a0.im + a1.im)};
                    b1 = {sw_csd_inv_sqrt2((int32_t)a0.re - a1.re), sw_csd_inv_sqrt2((int32_t)a0.im - a1.im)};
                    break;
                case sqc::QOP_S:   b1 = {(int16_t)-a1.im, a1.re}; break;
                case sqc::QOP_SDG: b1 = {a1.im, (int16_t)-a1.re}; break;
                case sqc::QOP_T:
                    b1 = {sw_csd_inv_sqrt2((int32_t)a1.re - a1.im), sw_csd_inv_sqrt2((int32_t)a1.re + a1.im)};
                    break;
                case sqc::QOP_TDG:
                    b1 = {sw_csd_inv_sqrt2((int32_t)a1.re + a1.im), sw_csd_inv_sqrt2((int32_t)a1.im - a1.re)};
                    break;
                default: break;
            }
            g_sw_state[i0] = b0;
            g_sw_state[i1] = b1;
        }
    }
}

// ---- FPGA Quantum Helpers ----
static bool fpga_q_send_native_gate(uint8_t gop, uint16_t tmask, uint16_t ctrl,
                                    uint32_t& cyc_acc, uint32_t& spi_us_acc) {
    uint8_t gate_cmd[4] = {
        sqc::SPI_Q_EXEC_GATE,
        (uint8_t)(ctrl & 0xFF),
        (uint8_t)(tmask & 0xFF),
        (uint8_t)(((gop & 0x7) << 4) | (((tmask >> 8) & 1U) << 1) | ((ctrl >> 8) & 1U))
    };
    uint32_t t0 = micros();
    g_fpga.spiTransfer(gate_cmd, nullptr, 4);
    uint8_t id = 0;
    uint32_t cyc = 0;
    bool ok = g_fpga.readQuantumTelemetry(id, cyc);
    uint32_t dt = micros() - t0;
    if (ok) {
        cyc_acc += cyc;
        uint32_t comp_us = cyc / 20U; // 20 MHz SLG_PLL
        spi_us_acc += (dt > comp_us) ? (dt - comp_us) : 0;
    }
    return ok && id == sqc::FPGA_QUANTUM;
}

static bool fpga_q_exec_expanded(uint8_t gop, uint16_t tmask, uint16_t smask, uint16_t ctrl,
                                 uint32_t& cyc_acc, uint32_t& spi_us_acc) {
    switch (gop) {
        case sqc::QOP_Y:
            return fpga_q_send_native_gate(sqc::QOP_S, tmask, ctrl, cyc_acc, spi_us_acc) &&
                   fpga_q_send_native_gate(sqc::QOP_Z, tmask, ctrl, cyc_acc, spi_us_acc) &&
                   fpga_q_send_native_gate(sqc::QOP_X, tmask, ctrl, cyc_acc, spi_us_acc) &&
                   fpga_q_send_native_gate(sqc::QOP_S, tmask, ctrl, cyc_acc, spi_us_acc);
        case sqc::QOP_SDG:
            return fpga_q_send_native_gate(sqc::QOP_S, tmask, ctrl, cyc_acc, spi_us_acc) &&
                   fpga_q_send_native_gate(sqc::QOP_Z, tmask, ctrl, cyc_acc, spi_us_acc);
        case sqc::QOP_TDG:
            return fpga_q_send_native_gate(sqc::QOP_T, tmask, ctrl, cyc_acc, spi_us_acc) &&
                   fpga_q_send_native_gate(sqc::QOP_S, tmask, ctrl, cyc_acc, spi_us_acc) &&
                   fpga_q_send_native_gate(sqc::QOP_Z, tmask, ctrl, cyc_acc, spi_us_acc);
        case sqc::QOP_SWAP:
            return fpga_q_send_native_gate(sqc::QOP_X, smask, ctrl | tmask, cyc_acc, spi_us_acc) &&
                   fpga_q_send_native_gate(sqc::QOP_X, tmask, ctrl | smask, cyc_acc, spi_us_acc) &&
                   fpga_q_send_native_gate(sqc::QOP_X, smask, ctrl | tmask, cyc_acc, spi_us_acc);
        default:
            return fpga_q_send_native_gate(gop, tmask, ctrl, cyc_acc, spi_us_acc);
    }
}

static void fpga_q_write_tile(const SwAmp* src, uint16_t count, uint32_t& spi_us_acc) {
    g_spi_tx[0] = sqc::SPI_Q_WRITE_STATE;
    for (uint16_t i = 0; i < count; ++i) {
        g_spi_tx[1 + 4*i + 0] = (uint8_t)(src[i].re & 0xFF);
        g_spi_tx[1 + 4*i + 1] = (uint8_t)((src[i].re >> 8) & 0xFF);
        g_spi_tx[1 + 4*i + 2] = (uint8_t)(src[i].im & 0xFF);
        g_spi_tx[1 + 4*i + 3] = (uint8_t)((src[i].im >> 8) & 0xFF);
    }
    uint32_t t0 = micros();
    g_fpga.spiTransfer(g_spi_tx, nullptr, 1 + (size_t)count * 4U);
    spi_us_acc += micros() - t0;
}

static void fpga_q_read_tile(SwAmp* dst, uint16_t count, uint32_t& spi_us_acc) {
    size_t state_bytes = (size_t)count * 4U;
    memset(g_spi_tx, 0, 4 + state_bytes);
    g_spi_tx[0] = sqc::SPI_Q_READ_STATE;
    g_spi_tx[1] = (uint8_t)(count & 0xFF);
    g_spi_tx[2] = (uint8_t)(count >> 8);
    uint32_t t0 = micros();
    g_fpga.spiTransfer(g_spi_tx, g_spi_rx, 4 + state_bytes);
    spi_us_acc += micros() - t0;
    for (uint16_t i = 0; i < count; ++i) {
        uint16_t re_u = (uint16_t)g_spi_rx[4 + 4*i + 0] | ((uint16_t)g_spi_rx[4 + 4*i + 1] << 8);
        uint16_t im_u = (uint16_t)g_spi_rx[4 + 4*i + 2] | ((uint16_t)g_spi_rx[4 + 4*i + 3] << 8);
        dst[i].re = (int16_t)re_u;
        dst[i].im = (int16_t)im_u;
    }
}

static bool fpga_run_tiled(uint8_t n_qubits, uint8_t n_uops, const sqc::Gate* gates,
                           uint32_t& cyc_acc, uint32_t& spi_us_acc, uint32_t& tile_ops) {
    static SwAmp tile_buf[512];
    static uint16_t pair_i0[256];
    static uint16_t pair_i1[256];

    size_t n = size_t{1} << n_qubits;
    memset(g_sw_state, 0, n * sizeof(SwAmp));
    g_sw_state[0].re = sqc::Q214_ONE;

    // Configure FPGA BRAM to 512 amplitudes (9 qubits)
    uint8_t cfg[3] = {sqc::SPI_Q_SET_CONFIG, 0xFF, 0x01};
    uint32_t t0 = micros();
    g_fpga.spiTransfer(cfg, nullptr, 3);
    spi_us_acc += micros() - t0;

    for (uint8_t u = 0; u < n_uops; ++u) {
        const auto [gop, tgt, swp, ctrl] = gates[u];

        if (gop == sqc::QOP_INIT_ZERO) {
            memset(g_sw_state, 0, n * sizeof(SwAmp));
            g_sw_state[0].re = sqc::Q214_ONE;
            continue;
        }
        if (gop == sqc::QOP_NOP) continue;

        // Operations within the same tile commute with operations in other tiles.
        // Preserve order inside each tile and flush before a reset or cross-tile gate.
        auto local = [](const sqc::Gate& g) {
            return g.op != sqc::QOP_INIT_ZERO && g.target < 9 &&
                   (g.op != sqc::QOP_SWAP || g.swap < 9);
        };
        if (local(gates[u])) {
            uint8_t end = u + 1;
            while (end < n_uops && local(gates[end])) ++end;
            for (size_t base = 0; base < n; base += 512) {
                bool loaded = false;
                for (uint8_t v = u; v < end; ++v) {
                    const auto& g = gates[v];
                    uint16_t high = g.ctrl & ~0x1ffu;
                    if (g.op == sqc::QOP_NOP || (base & high) != high) continue;
                    if (!loaded) {
                        fpga_q_write_tile(&g_sw_state[base], 512, spi_us_acc);
                        loaded = true;
                    }
                    if (!fpga_q_exec_expanded(g.op, 1u << g.target, 1u << g.swap,
                                              g.ctrl & 511, cyc_acc, spi_us_acc)) return false;
                }
                if (loaded) {
                    fpga_q_read_tile(&g_sw_state[base], 512, spi_us_acc);
                    ++tile_ops;
                }
            }
            u = end - 1;
        } else {
            // Pair up non-adjacent amplitudes into [0..255] and [256..511], execute on FPGA target bit 8 (0x100)
            size_t tbit = size_t{1} << tgt;
            size_t sbit = size_t{1} << swp;
            uint16_t pcnt = 0;
            auto flush_pairs = [&]() -> bool {
                if (pcnt == 0) return true;
                // Partial tiles need deterministic padding. Only scatter valid lanes.
                memset(tile_buf + pcnt, 0, (256 - pcnt) * sizeof(SwAmp));
                memset(tile_buf + 256 + pcnt, 0, (256 - pcnt) * sizeof(SwAmp));
                fpga_q_write_tile(tile_buf, 512, spi_us_acc);
                uint8_t eff_op = (gop == sqc::QOP_SWAP) ? static_cast<uint8_t>(sqc::QOP_X) : gop;
                if (!fpga_q_exec_expanded(eff_op, 0x100, 0, 0, cyc_acc, spi_us_acc)) return false;
                fpga_q_read_tile(tile_buf, 512, spi_us_acc);
                for (uint16_t k = 0; k < pcnt; ++k) {
                    g_sw_state[pair_i0[k]] = tile_buf[k];
                    g_sw_state[pair_i1[k]] = tile_buf[256 + k];
                }
                ++tile_ops;
                pcnt = 0;
                return true;
            };
            for (size_t i = 0; i < n; ++i) {
                if ((i & ctrl) != ctrl) continue;
                size_t j = 0;
                if (gop == sqc::QOP_SWAP) {
                    if ((i & tbit) || !(i & sbit)) continue;
                    j = (i | tbit) & ~sbit;
                } else {
                    if (i & tbit) continue;
                    j = i | tbit;
                }
                pair_i0[pcnt] = (uint16_t)i;
                pair_i1[pcnt] = (uint16_t)j;
                tile_buf[pcnt]       = g_sw_state[i];
                tile_buf[256 + pcnt] = g_sw_state[j];
                if (++pcnt == 256) {
                    if (!flush_pairs()) return false;
                }
            }
            if (!flush_pairs()) return false;
        }
    }
    return true;
}

// ---- ML-KEM FPGA Offload Hooks ----
struct FpgaKemCtx {
    uint32_t fpga_ntt_us = 0;
    uint32_t spi_us      = 0;
    bool     failed      = false;
};

static void fpga_mlkem_load_zetas() {
    g_spi_tx[0] = sqc::SPI_K_LOAD_TWIDDLES;
    for (int k = 0; k < 128; ++k) {
        uint16_t z = g_kem_ws.tw.zetas[k];
        g_spi_tx[1 + 2*k + 0] = (uint8_t)(z & 0xFF);
        g_spi_tx[1 + 2*k + 1] = (uint8_t)(z >> 8);
    }
    g_fpga.spiTransfer(g_spi_tx, nullptr, 1 + 256);
}

static void fpga_mlkem_transform(uint16_t* coeffs, void* ctx_ptr, bool is_intt) {
    auto* ctx = static_cast<FpgaKemCtx*>(ctx_ptr);
    if (ctx->failed) return;

    g_spi_tx[0] = sqc::SPI_K_LOAD_POLY;
    g_spi_tx[1] = 0x00;
    for (int i = 0; i < 256; ++i) {
        g_spi_tx[2 + 2*i + 0] = (uint8_t)(coeffs[i] & 0xFF);
        g_spi_tx[2 + 2*i + 1] = (uint8_t)(coeffs[i] >> 8);
    }
    uint32_t t0 = micros();
    g_fpga.spiTransfer(g_spi_tx, nullptr, 2 + 512);
    uint32_t t1 = micros();
    ctx->spi_us += (t1 - t0);

    uint8_t run_cmd[2] = {(uint8_t)(is_intt ? sqc::SPI_K_RUN_INTT : sqc::SPI_K_RUN_NTT), 0x00};
    g_fpga.spiTransfer(run_cmd, nullptr, 2);
    uint8_t id = 0;
    if (!g_fpga.pollReady(id) || id != sqc::FPGA_MLKEM) {
        ctx->failed = true;
        return;
    }
    uint32_t t2 = micros();
    ctx->fpga_ntt_us += (t2 - t1);

    memset(g_spi_tx, 0, 3 + 512);
    g_spi_tx[0] = sqc::SPI_K_READ_POLY;
    g_spi_tx[1] = 0x00;
    g_spi_tx[2] = 0x00;
    g_fpga.spiTransfer(g_spi_tx, g_spi_rx, 3 + 512);
    uint32_t t3 = micros();
    ctx->spi_us += (t3 - t2);

    for (int i = 0; i < 256; ++i) {
        coeffs[i] = (uint16_t)g_spi_rx[3 + 2*i] | ((uint16_t)g_spi_rx[3 + 2*i + 1] << 8);
    }
}

static void fpga_ntt_cb(uint16_t* c, void* ctx)  { fpga_mlkem_transform(c, ctx, false); }
static void fpga_intt_cb(uint16_t* c, void* ctx) { fpga_mlkem_transform(c, ctx, true);  }

// ---- COBS Serial Framing ----
static uint8_t g_rx_raw[sqc::HOST_MAX_PAYLOAD + 32];
static uint8_t g_rx_dec[sizeof(g_rx_raw)];
static uint8_t g_tx_raw[sqc::HOST_MAX_PAYLOAD + 16];
static uint8_t g_tx_enc[sqc::HOST_MAX_PAYLOAD + 32];
static size_t  g_rx_len = 0;

static size_t cobs_decode(const uint8_t* in, size_t len, uint8_t* out) {
    size_t r = 0, w = 0;
    while (r < len) {
        uint8_t code = in[r++];
        if (code == 0 || r + code - 1 > len) return 0;
        for (uint8_t i = 1; i < code; ++i) out[w++] = in[r++];
        if (code < 0xFF && r < len) out[w++] = 0;
    }
    return w;
}

static size_t cobs_encode(const uint8_t* in, size_t len, uint8_t* out) {
    size_t r = 0, w = 1, code_idx = 0;
    uint8_t code = 1;
    while (r < len) {
        if (in[r] == 0) {
            out[code_idx] = code;
            code_idx = w++;
            code = 1;
        } else {
            out[w++] = in[r];
            if (++code == 0xFF) {
                out[code_idx] = code;
                code_idx = w++;
                code = 1;
            }
        }
        ++r;
    }
    out[code_idx] = code;
    return w;
}

static void send_reply(uint8_t seq, uint8_t op, const uint8_t* payload, uint16_t len) {
    g_tx_raw[0] = (uint8_t)(sqc::HOST_FRAME_MAGIC & 0xFF);
    g_tx_raw[1] = (uint8_t)(sqc::HOST_FRAME_MAGIC >> 8);
    g_tx_raw[2] = sqc::HOST_PROTO_VERSION;
    g_tx_raw[3] = seq;
    g_tx_raw[4] = op;
    g_tx_raw[5] = (uint8_t)(len & 0xFF);
    g_tx_raw[6] = (uint8_t)(len >> 8);
    if (len && payload) memcpy(g_tx_raw + 7, payload, len);
    uint16_t crc = sqc::crc16_ccitt(g_tx_raw, 7 + len);
    g_tx_raw[7 + len] = (uint8_t)(crc & 0xFF);
    g_tx_raw[8 + len] = (uint8_t)(crc >> 8);

    size_t enc_len = cobs_encode(g_tx_raw, 9 + len, g_tx_enc);
    g_tx_enc[enc_len++] = 0x00;
    Serial.write(g_tx_enc, enc_len);
}

static void send_err(uint8_t seq, uint8_t status) {
    send_reply(seq, sqc::HOST_ERR_RSP, &status, 1);
}

static void put_u16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void apply_personality_spi_hz(uint8_t pers) {
    if (pers == sqc::FPGA_QUANTUM)    g_fpga.setRunSpiHz(2500000); // 20 MHz PLL -> 8x oversampling
    else if (pers == sqc::FPGA_MLKEM) g_fpga.setRunSpiHz(1500000); // 12.24 MHz PLL -> 8.16x oversampling
    else                              g_fpga.setRunSpiHz(1000000);
}

static void handle_frame(const uint8_t* pkt, size_t n) {
    if (n < 9) return;
    uint16_t magic = (uint16_t)pkt[0] | ((uint16_t)pkt[1] << 8);
    if (magic != sqc::HOST_FRAME_MAGIC || pkt[2] != sqc::HOST_PROTO_VERSION) return;

    uint8_t  seq = pkt[3];
    uint8_t  op  = pkt[4];
    uint16_t len = (uint16_t)pkt[5] | ((uint16_t)pkt[6] << 8);
    if (len > sqc::HOST_MAX_PAYLOAD || n != (size_t)(9 + len)) return;

    uint16_t rx_crc   = (uint16_t)pkt[7 + len] | ((uint16_t)pkt[8 + len] << 8);
    uint16_t calc_crc = sqc::crc16_ccitt(pkt, 7 + len);
    if (rx_crc != calc_crc) {
        send_err(seq, sqc::STATUS_ERR_CRC);
        return;
    }

    const uint8_t* payload = pkt + 7;
    switch (op) {
        case sqc::HOST_DEV_HELLO: {
            uint32_t free_sram = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
            uint8_t rsp[7] = {sqc::HOST_PROTO_VERSION, g_personality, sqc::STATUS_OK};
            put_u32(rsp + 3, free_sram);
            send_reply(seq, op, rsp, sizeof(rsp));
            break;
        }
        case sqc::HOST_DEV_LOAD_FPGA: {
            if (len < 1) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }
            const char* path = nullptr;
            if (payload[0] == sqc::FPGA_QUANTUM)    path = "/fpga/sqc_quantum.bin";
            else if (payload[0] == sqc::FPGA_MLKEM) path = "/fpga/sqc_mlkem.bin";
            else { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }

            g_personality = sqc::FPGA_NONE;
            if (!g_fpga.loadFromLittleFS(path)) {
                send_err(seq, sqc::STATUS_ERR_FPGA_LOAD);
                break;
            }
            apply_personality_spi_hz(payload[0]);
            uint8_t id = 0;
            if (!g_fpga.pollReady(id) || id != payload[0]) {
                send_err(seq, sqc::STATUS_ERR_FPGA_DOWN);
                break;
            }
            g_personality = id;
            if (g_personality == sqc::FPGA_MLKEM) fpga_mlkem_load_zetas();
            uint8_t rsp[6] = {sqc::STATUS_OK, g_personality};
            put_u32(rsp + 2, g_fpga.loadTimeMs());
            send_reply(seq, op, rsp, sizeof(rsp));
            break;
        }
        case sqc::HOST_Q_RUN_CIRCUIT:
        case sqc::HOST_Q_RUN_V2: {
            if (len < 3) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }
            uint8_t backend  = payload[0];
            uint8_t n_qubits = payload[1];
            uint8_t n_uops   = payload[2];
            const uint8_t stride = op == sqc::HOST_Q_RUN_V2 ? 4 : 3;
            if (len != 3 + stride * n_uops || n_qubits == 0 || n_qubits > SQC_MAX_QUBITS ||
                n_uops > 64 || (backend == sqc::BACKEND_FPGA_TILED && n_qubits <= 9) ||
                (backend == sqc::BACKEND_FPGA_RESIDENT && n_qubits > 9)) {
                send_err(seq, sqc::STATUS_ERR_BAD_PARAM);
                break;
            }
            static sqc::Gate gates[64];
            bool valid = true;
            for (uint8_t u = 0; u < n_uops; ++u) {
                const uint8_t* src = payload + 3 + stride * u;
                uint32_t w = src[0] | (uint32_t(src[1]) << 8) | (uint32_t(src[2]) << 16);
                if (stride == 4) w |= uint32_t(src[3]) << 24;
                if (!sqc::valid_gate(w, n_qubits)) { valid = false; break; }
                gates[u] = sqc::decode_gate(w);
            }
            if (!valid) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }

            uint32_t t_start = micros();
            uint32_t cyc_acc = 0, spi_us_acc = 0, tile_ops = 0;
            g_last_n_qubits = 0;

            if (backend == sqc::BACKEND_ESP32_SW) {
                sw_run_circuit(n_qubits, n_uops, gates);
                g_last_n_qubits = n_qubits;
                g_metrics = {backend, n_qubits, 0, 0, 0, 0, micros() - t_start, 0};
                if (n_qubits <= 9) {
                    size_t amp_cnt = size_t{1} << n_qubits;
                    g_rsp_buf[0] = sqc::STATUS_OK;
                    g_rsp_buf[1] = backend;
                    for (size_t i = 0; i < amp_cnt; ++i) {
                        put_u16(g_rsp_buf + 2 + 4*i,     (uint16_t)g_sw_state[i].im);
                        put_u16(g_rsp_buf + 2 + 4*i + 2, (uint16_t)g_sw_state[i].re);
                    }
                    send_reply(seq, op, g_rsp_buf, (uint16_t)(2 + amp_cnt * 4U));
                } else {
                    uint8_t rsp[2] = {sqc::STATUS_OK, backend};
                    send_reply(seq, op, rsp, 2);
                }
                break;
            }

            if (backend != sqc::BACKEND_FPGA_RESIDENT && backend != sqc::BACKEND_FPGA_TILED) {
                send_err(seq, sqc::STATUS_ERR_UNSUPPORTED);
                break;
            }
            if (g_personality != sqc::FPGA_QUANTUM) {
                send_err(seq, sqc::STATUS_ERR_WRONG_PERS);
                break;
            }

            if (backend == sqc::BACKEND_FPGA_TILED && n_qubits >= 10) {
                if (!fpga_run_tiled(n_qubits, n_uops, gates, cyc_acc, spi_us_acc, tile_ops)) {
                    send_err(seq, sqc::STATUS_ERR_FPGA_DOWN);
                    break;
                }
                g_last_n_qubits = n_qubits;
                g_metrics = {backend, n_qubits, 0, cyc_acc, cyc_acc / 20U, spi_us_acc, micros() - t_start, tile_ops};
                uint8_t rsp[2] = {sqc::STATUS_OK, backend};
                send_reply(seq, op, rsp, 2);
                break;
            }

            if (n_qubits > 9) { send_err(seq, sqc::STATUS_ERR_UNSUPPORTED); break; }

            // Resident Mode A (1..9 qubits completely in SLG47910 BRAM)
            uint16_t max_idx = (uint16_t)((1U << n_qubits) - 1U);
            uint8_t cfg[3] = {sqc::SPI_Q_SET_CONFIG, (uint8_t)(max_idx & 0xFF), (uint8_t)((max_idx >> 8) & 0x01)};
            uint32_t ts0 = micros();
            g_fpga.spiTransfer(cfg, nullptr, 3);
            uint8_t init_cmd[1] = {sqc::SPI_Q_INIT_ZERO};
            g_fpga.spiTransfer(init_cmd, nullptr, 1);
            uint8_t id = 0;
            uint32_t cyc = 0;
            if (!g_fpga.readQuantumTelemetry(id, cyc) || id != sqc::FPGA_QUANTUM) {
                send_err(seq, sqc::STATUS_ERR_FPGA_DOWN);
                break;
            }
            cyc_acc += cyc;
            const uint32_t init_elapsed = micros() - ts0;
            if (init_elapsed > cyc / 20U) spi_us_acc += init_elapsed - cyc / 20U;

            bool gate_ok = true;
            for (uint8_t u = 0; u < n_uops && gate_ok; ++u) {
                const auto [gop, tgt, swp, ctrl] = gates[u];
                if (gop == sqc::QOP_NOP) continue;
                if (gop == sqc::QOP_INIT_ZERO) {
                    g_fpga.spiTransfer(init_cmd, nullptr, 1);
                    gate_ok = g_fpga.readQuantumTelemetry(id, cyc);
                    if (gate_ok) cyc_acc += cyc;
                } else {
                    gate_ok = fpga_q_exec_expanded(gop, (uint16_t)(1U << tgt), (uint16_t)(1U << swp),
                                                   ctrl, cyc_acc, spi_us_acc);
                }
            }
            if (!gate_ok) { send_err(seq, sqc::STATUS_ERR_FPGA_DOWN); break; }

            uint16_t amp_cnt = (uint16_t)(1U << n_qubits);
            fpga_q_read_tile(g_sw_state, amp_cnt, spi_us_acc);
            g_last_n_qubits = n_qubits;
            g_metrics = {backend, n_qubits, 0, cyc_acc, cyc_acc / 20U, spi_us_acc, micros() - t_start, 0};

            g_rsp_buf[0] = sqc::STATUS_OK;
            g_rsp_buf[1] = backend;
            for (size_t i = 0; i < amp_cnt; ++i) {
                put_u16(g_rsp_buf + 2 + 4*i,     (uint16_t)g_sw_state[i].im);
                put_u16(g_rsp_buf + 2 + 4*i + 2, (uint16_t)g_sw_state[i].re);
            }
            send_reply(seq, op, g_rsp_buf, (uint16_t)(2 + amp_cnt * 4U));
            break;
        }
        case sqc::HOST_Q_READ_RESULTS: {
            if (len < 4) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }
            uint16_t offset = (uint16_t)payload[0] | ((uint16_t)payload[1] << 8);
            uint16_t count  = (uint16_t)payload[2] | ((uint16_t)payload[3] << 8);
            uint16_t total  = (uint16_t)(g_last_n_qubits ? (1U << g_last_n_qubits) : 0);
            if (offset >= total || count == 0 || count > 960 || (uint32_t)offset + count > total) {
                send_err(seq, sqc::STATUS_ERR_BAD_PARAM);
                break;
            }
            g_rsp_buf[0] = sqc::STATUS_OK;
            g_rsp_buf[1] = g_metrics.backend;
            put_u16(g_rsp_buf + 2, offset);
            put_u16(g_rsp_buf + 4, count);
            for (uint16_t i = 0; i < count; ++i) {
                put_u16(g_rsp_buf + 6 + 4*i,     (uint16_t)g_sw_state[offset + i].im);
                put_u16(g_rsp_buf + 6 + 4*i + 2, (uint16_t)g_sw_state[offset + i].re);
            }
            send_reply(seq, op, g_rsp_buf, (uint16_t)(6 + count * 4U));
            break;
        }
        case sqc::HOST_Q_GET_METRICS: {
            uint8_t rsp[24] = {
                sqc::STATUS_OK, g_metrics.backend, g_metrics.n_qubits, g_metrics.overflow
            };
            put_u32(rsp + 4,  g_metrics.fpga_cycles);
            put_u32(rsp + 8,  g_metrics.fpga_us);
            put_u32(rsp + 12, g_metrics.spi_us);
            put_u32(rsp + 16, g_metrics.total_us);
            put_u32(rsp + 20, g_metrics.tile_ops);
            send_reply(seq, op, rsp, sizeof(rsp));
            break;
        }
        case sqc::HOST_PQC_MLKEM_NTT:
        case sqc::HOST_PQC_MLKEM_INTT:
        case sqc::HOST_PQC_MLKEM_DEMO: {
            if (g_personality != sqc::FPGA_MLKEM) { send_err(seq, sqc::STATUS_ERR_WRONG_PERS); break; }
            if (op != sqc::HOST_PQC_MLKEM_DEMO && len != 512) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }
            fpga_mlkem_load_zetas();

            uint32_t t0_us = micros();
            g_spi_tx[0] = sqc::SPI_K_LOAD_POLY;
            g_spi_tx[1] = 0x00;
            if (op == sqc::HOST_PQC_MLKEM_DEMO) {
                for (int i = 0; i < 256; ++i) put_u16(g_spi_tx + 2 + 2*i, (uint16_t)((i * 13 + 7) % 3329));
            } else {
                memcpy(g_spi_tx + 2, payload, 512);
            }
            g_fpga.spiTransfer(g_spi_tx, nullptr, 2 + 512);

            uint8_t run_cmd[2] = {(uint8_t)(op == sqc::HOST_PQC_MLKEM_INTT ? sqc::SPI_K_RUN_INTT : sqc::SPI_K_RUN_NTT), 0x00};
            g_fpga.spiTransfer(run_cmd, nullptr, 2);
            uint8_t id = 0;
            if (!g_fpga.pollReady(id) || id != sqc::FPGA_MLKEM) { send_err(seq, sqc::STATUS_ERR_FPGA_DOWN); break; }

            if (op == sqc::HOST_PQC_MLKEM_DEMO) {
                run_cmd[0] = sqc::SPI_K_RUN_INTT;
                g_fpga.spiTransfer(run_cmd, nullptr, 2);
                if (!g_fpga.pollReady(id) || id != sqc::FPGA_MLKEM) { send_err(seq, sqc::STATUS_ERR_FPGA_DOWN); break; }
            }
            uint32_t dt_us = micros() - t0_us;

            memset(g_spi_tx, 0, 3 + 512);
            g_spi_tx[0] = sqc::SPI_K_READ_POLY;
            g_fpga.spiTransfer(g_spi_tx, g_spi_rx, 3 + 512);

            if (op == sqc::HOST_PQC_MLKEM_DEMO) {
                uint16_t mism = 0;
                for (int i = 0; i < 256; ++i) {
                    uint16_t got = (uint16_t)g_spi_rx[3 + 2*i] | ((uint16_t)g_spi_rx[3 + 2*i + 1] << 8);
                    if (got != (uint16_t)((i * 13 + 7) % 3329)) ++mism;
                }
                uint8_t rsp[7] = {sqc::STATUS_OK};
                put_u16(rsp + 1, mism);
                put_u32(rsp + 3, dt_us);
                send_reply(seq, op, rsp, sizeof(rsp));
            } else {
                g_rsp_buf[0] = sqc::STATUS_OK;
                g_rsp_buf[1] = g_personality;
                memcpy(g_rsp_buf + 2, g_spi_rx + 3, 512);
                send_reply(seq, op, g_rsp_buf, 514);
            }
            break;
        }
        case sqc::HOST_PQC_MLKEM_KEM: {
            // Payload: param_id[1], use_fpga[1], flags[1], noise_sigma[2 LE], optional seed[96]
            if (len != 5 && len != 101) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }
            uint8_t param_id = payload[0];
            uint8_t use_fpga = payload[1];
            uint8_t flags    = payload[2];
            int16_t noise    = (int16_t)((uint16_t)payload[3] | ((uint16_t)payload[4] << 8));
            if (param_id > 2) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }
            if (use_fpga && g_personality != sqc::FPGA_MLKEM) {
                send_err(seq, sqc::STATUS_ERR_WRONG_PERS);
                break;
            }
            const sqc::mlkem::KemParams kp =
                (param_id == 0) ? sqc::mlkem::MLKEM_512 :
                (param_id == 1) ? sqc::mlkem::MLKEM_768 : sqc::mlkem::MLKEM_1024;

            static uint8_t d[32], z[32], m[32], ss_enc[32], ss_dec[32], ss_tamp[32];
            if (len >= 101) {
                memcpy(d, payload + 5, 32);
                memcpy(z, payload + 37, 32);
                memcpy(m, payload + 69, 32);
            } else {
                esp_fill_random(d, 32);
                esp_fill_random(z, 32);
                esp_fill_random(m, 32);
            }

            FpgaKemCtx fctx;
            sqc::mlkem::KemNttDriver drv;
            if (use_fpga) {
                fpga_mlkem_load_zetas();
                drv.ntt  = fpga_ntt_cb;
                drv.intt = fpga_intt_cb;
                drv.ctx  = &fctx;
            }

            uint32_t t0 = micros();
            sqc::mlkem::mlkem_keygen_internal(kp, d, z, g_kem_ws.ek, g_kem_ws.dk, g_kem_ws, drv);
            sqc::mlkem::mlkem_encaps_internal(kp, g_kem_ws.ek, m, ss_enc, g_kem_ws.ct, g_kem_ws, drv);
            sqc::mlkem::mlkem_decaps_internal(kp, g_kem_ws.dk, g_kem_ws.ct, ss_dec, g_kem_ws, drv, noise);
            int16_t dec_margin = g_kem_ws.last_dec_margin;

            uint8_t fo_rejected = 0;
            memset(ss_tamp, 0, 32);
            if (flags & 0x01) {
                g_kem_ws.ct[0] ^= 0x01; // Flip 1 bit in ciphertext
                if (flags & 0x02) {
                    // Raw K-PKE decrypt (FO off) — shows corrupted plaintext bytes directly
                    sqc::mlkem::kpke_decrypt(kp, g_kem_ws.dk, g_kem_ws.ct, ss_tamp, g_kem_ws, drv, 0);
                    fo_rejected = (memcmp(m, ss_tamp, 32) != 0) ? 1 : 0;
                } else {
                    // Full ML-KEM.Decaps (FO on) — silent implicit rejection key
                    sqc::mlkem::mlkem_decaps_internal(kp, g_kem_ws.dk, g_kem_ws.ct, ss_tamp, g_kem_ws, drv, 0);
                    fo_rejected = (memcmp(ss_enc, ss_tamp, 32) != 0) ? 1 : 0;
                }
            }
            uint32_t total_us = micros() - t0;
            if (use_fpga && fctx.failed) { send_err(seq, sqc::STATUS_ERR_FPGA_DOWN); break; }

            uint8_t ss_match = (memcmp(ss_enc, ss_dec, 32) == 0) ? 1 : 0;
            uint8_t rsp[155];
            rsp[0] = sqc::STATUS_OK;
            rsp[1] = param_id;
            rsp[2] = use_fpga ? 1 : 0;
            rsp[3] = ss_match;
            rsp[4] = fo_rejected;
            put_u16(rsp + 5,  (uint16_t)dec_margin);
            put_u16(rsp + 7,  kp.ek_bytes());
            put_u16(rsp + 9,  kp.dk_bytes());
            put_u16(rsp + 11, kp.ct_bytes());
            put_u32(rsp + 13, drv.ntt_calls);
            put_u32(rsp + 17, drv.intt_calls);
            put_u32(rsp + 21, fctx.fpga_ntt_us);
            put_u32(rsp + 25, fctx.spi_us);
            put_u32(rsp + 29, total_us);
            memcpy(rsp + 33,  ss_enc, 32);
            memcpy(rsp + 65,  ss_dec, 32);
            memcpy(rsp + 97,  ss_tamp, 32);
            memcpy(rsp + 129, g_kem_ws.ek, 16);
            memcpy(rsp + 145, g_kem_ws.ct, 10); // compact preview
            send_reply(seq, op, rsp, sizeof(rsp));
            break;
        }
        case sqc::HOST_PQC_SLHDSA_DEMO: {
            if (len > 200) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }
            static uint8_t seed48[48], opt_rand[16], default_msg[] = "SQC-1 Shrike-Fi HW-SHA256";
            const uint8_t* msg = len ? payload : default_msg;
            size_t msg_len     = len ? len : (sizeof(default_msg) - 1);
            esp_fill_random(seed48, sizeof(seed48));
            esp_fill_random(opt_rand, sizeof(opt_rand));

            uint32_t t0 = millis();
            g_slh_ws.keygen(seed48);
            uint32_t kg_ms = millis() - t0;

            uint32_t t1 = millis();
            if (!g_slh_ws.sign(msg, msg_len, opt_rand)) { send_err(seq, sqc::STATUS_ERR_BAD_PARAM); break; }
            uint32_t sg_ms = millis() - t1;
            uint32_t sha_sign = g_slh_ws.hash_calls;

            uint32_t t2 = millis();
            bool ok = g_slh_ws.verify(msg, msg_len, g_slh_ws.sig);
            uint32_t vf_ms = millis() - t2;
            uint32_t sha_ver = g_slh_ws.hash_calls;

            g_slh_ws.sig[42] ^= 0x01;
            bool tamp_ok = !g_slh_ws.verify(msg, msg_len, g_slh_ws.sig);

            uint8_t rsp[79];
            rsp[0] = sqc::STATUS_OK;
            rsp[1] = ok ? 1 : 0;
            rsp[2] = tamp_ok ? 1 : 0;
            put_u32(rsp + 3,  (uint32_t)sqc::slhdsa::SIG_BYTES);
            put_u16(rsp + 7,  32);
            put_u16(rsp + 9,  64);
            put_u32(rsp + 11, kg_ms);
            put_u32(rsp + 15, sg_ms);
            put_u32(rsp + 19, vf_ms);
            put_u32(rsp + 23, sha_sign);
            put_u32(rsp + 27, sha_ver);
            memcpy(rsp + 31, g_slh_ws.pk, 32);
            memcpy(rsp + 63, g_slh_ws.sig, 16);
            send_reply(seq, op, rsp, sizeof(rsp));
            break;
        }
        default:
            send_err(seq, sqc::STATUS_ERR_UNSUPPORTED);
            break;
    }
}

void setup() {
    pinMode(shrike_fi::PIN_MCU_LED, OUTPUT);
    digitalWrite(shrike_fi::PIN_MCU_LED, LOW);

    Serial.begin(115200);
    delay(50);
    Serial.println("\n[SQC-1] Booting ESP32-S3...");
    bool fs_ok = g_fpga.begin();
    Serial.printf("[SQC-1] FPGA init=%d err='%s'\n", fs_ok ? 1 : 0, g_fpga.lastError());

    if (fs_ok && g_fpga.loadFromLittleFS("/fpga/sqc_quantum.bin")) {
        apply_personality_spi_hz(sqc::FPGA_QUANTUM);
        uint8_t id = 0;
        if (g_fpga.pollReady(id) && id == sqc::FPGA_QUANTUM) {
            g_personality = id;
            digitalWrite(shrike_fi::PIN_MCU_LED, HIGH);
        }
    }
    Serial.printf("[SQC-1] Ready (pers=0x%02X)\n", g_personality);
}

void loop() {
    while (Serial.available()) {
        uint8_t b = (uint8_t)Serial.read();
        if (b == 0x00) {
            if (g_rx_len > 0) {
                size_t dec_len = cobs_decode(g_rx_raw, g_rx_len, g_rx_dec);
                if (dec_len > 0) handle_frame(g_rx_dec, dec_len);
                g_rx_len = 0;
            }
        } else if (g_rx_len < sizeof(g_rx_raw)) {
            g_rx_raw[g_rx_len++] = b;
        } else {
            g_rx_len = 0;
        }
    }
}
