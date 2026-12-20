#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
namespace sqc {
#endif

// ---- Fixed-Point Quantum Baseline (Q2.14) ----
static constexpr int32_t Q214_SCALE      = 16384; // 2^14 = 1.0
static constexpr int16_t Q214_ONE        = 16384; // 0x4000
static constexpr int16_t Q214_INV_SQRT2  = 11585; // 0x2D41 ~= 0.707092285

// ---- ML-KEM Parameters (FIPS 203) ----
static constexpr uint16_t MLKEM_Q        = 3329;
static constexpr uint16_t MLKEM_N        = 256;
static constexpr uint16_t MLKEM_ZETA     = 17;
static constexpr uint16_t MLKEM_INV2     = 1665;  // 2^-1 mod 3329
static constexpr uint16_t MLKEM_INV128   = 3303;  // 128^-1 mod 3329

// ---- FPGA Bitstream Personalities ----
enum FpgaPersonality : uint8_t {
    FPGA_NONE    = 0x00,
    FPGA_QUANTUM = 0x51, // 'Q' -> /fpga/sqc_quantum.bin
    FPGA_MLKEM   = 0x50, // 'P' -> /fpga/sqc_mlkem.bin
    FPGA_MLDSA   = 0x44, // 'D' -> /fpga/sqc_mldsa.bin
};

// ---- Quantum Execution Backends ----
enum QuantumBackend : uint8_t {
    BACKEND_FPGA_RESIDENT = 0, // 1..9 qubits completely in SLG47910 BRAM
    BACKEND_FPGA_TILED    = 1, // 10..12 qubits (optional build up to 15) streamed from ESP32-S3 SRAM
    BACKEND_ESP32_SW      = 2, // Reference C++ runtime on ESP32-S3
};

// ---- 24-bit Quantum Micro-Op Opcodes ([23:20]) ----
enum QMicroOp : uint8_t {
    QOP_NOP       = 0x0,
    QOP_X         = 0x1, // X / CNOT / CCNOT (via ctrl_mask)
    QOP_Y         = 0x2, // Y / CY
    QOP_Z         = 0x3, // Z / CZ
    QOP_H         = 0x4, // H / CH
    QOP_S         = 0x5, // S / CS
    QOP_SDG       = 0x6, // S^dagger
    QOP_T         = 0x7, // T / CT
    QOP_TDG       = 0x8, // T^dagger
    QOP_SWAP      = 0x9, // SWAP(target_q, swap_q2)
    QOP_INIT_ZERO = 0xA, // Reset state vector to |0...0>
};

// Legacy host instruction. Invalid fields produce a reserved word rejected by the decoder.
// [23:20] op | [19:16] target_q | [15:12] swap_q2 | [11:3] ctrl_mask (9b) | [2:0] flags
static inline uint32_t pack_uop24(uint8_t op, uint8_t target_q, uint8_t swap_q2,
                                  uint16_t ctrl_mask, uint8_t flags = 0) {
    if (ctrl_mask > 511 || op > 15 || target_q > 15 || swap_q2 > 15 || flags > 7) return UINT32_MAX;
    return ((uint32_t)(op & 0xF) << 20) |
           ((uint32_t)(target_q & 0xF) << 16) |
           ((uint32_t)(swap_q2 & 0xF) << 12) |
           ((uint32_t)(ctrl_mask & 0x1FF) << 3) |
           ((uint32_t)(flags & 0x7));
}

// Q_RUN_V2 uses four LE bytes. Bits 24..29 carry controls q9..14.
static inline uint32_t pack_uop32(uint8_t op, uint8_t target, uint8_t swap, uint16_t ctrl) {
    if (ctrl > 0x7fff) return UINT32_MAX;
    return pack_uop24(op, target, swap, ctrl & 511) | (uint32_t(ctrl >> 9) << 24);
}

struct Gate {
    uint8_t op, target, swap;
    uint16_t ctrl;
};

static inline Gate decode_gate(uint32_t w) {
    return {uint8_t((w >> 20) & 15), uint8_t((w >> 16) & 15), uint8_t((w >> 12) & 15),
            uint16_t(((w >> 3) & 511) | ((w >> 24) << 9))};
}

static inline bool valid_gate(uint32_t w, uint8_t n) {
    Gate g = decode_gate(w);
    if (n < 1 || n > 15 || (w & 0xc0000007u) || g.op > QOP_INIT_ZERO ||
        g.target >= n || g.swap >= n || (g.ctrl >> n) || (g.ctrl & (1u << g.target))) return false;
    if ((g.op == QOP_INIT_ZERO || g.op == QOP_NOP) && g.ctrl) return false;
    if (g.op == QOP_SWAP) return g.swap != g.target && !(g.ctrl & (1u << g.swap));
    return g.swap == 0;
}

// ---- ESP32 <-> FPGA SPI Commands ----
static constexpr uint8_t SPI_STATUS_READY = 0x4A;
static constexpr uint8_t SPI_STATUS_BUSY  = 0x4B;

enum SpiQuantumCmd : uint8_t {
    SPI_Q_GET_INFO    = 0x01,
    SPI_Q_SET_CONFIG  = 0x02,
    SPI_Q_WRITE_STATE = 0x03,
    SPI_Q_READ_STATE  = 0x04,
    SPI_Q_INIT_ZERO   = 0x05,
    SPI_Q_EXEC_GATE   = 0x06,
    SPI_Q_CLEAR_ERR   = 0x07,
};

enum SpiMlkemCmd : uint8_t {
    SPI_K_GET_INFO      = 0x01,
    SPI_K_LOAD_TWIDDLES = 0x10,
    SPI_K_LOAD_POLY     = 0x11,
    SPI_K_READ_POLY     = 0x12,
    SPI_K_ZERO_ACC      = 0x13,
    SPI_K_RUN_NTT       = 0x14,
    SPI_K_RUN_INTT      = 0x15,
    SPI_K_BASEMUL_ACC   = 0x16,
};

// ---- Host <-> ESP32-S3 COBS Binary Packet Format ----
// Frame before COBS:
//   magic[2] (0x51, 0x53 = "SQ" LE -> 0x5351) | ver[1] | seq[1] | op[1] | len[2 LE] | payload[len] | crc16[2 LE]
static constexpr uint16_t HOST_FRAME_MAGIC   = 0x5351;
static constexpr uint8_t  HOST_PROTO_VERSION = 0x01;
static constexpr size_t   HOST_MAX_PAYLOAD   = 4096;

enum HostOpcode : uint8_t {
    HOST_DEV_HELLO        = 0x10,
    HOST_DEV_LOAD_FPGA    = 0x11,
    HOST_Q_RUN_CIRCUIT    = 0x20,
    HOST_Q_READ_RESULTS   = 0x21,
    HOST_Q_GET_METRICS    = 0x22,
    HOST_Q_RUN_V2         = 0x23,
    HOST_PQC_MLKEM_NTT    = 0x30,
    HOST_PQC_MLKEM_INTT   = 0x31,
    HOST_PQC_MLKEM_DEMO   = 0x32,
    HOST_PQC_MLKEM_KEM    = 0x33,
    HOST_PQC_SLHDSA_DEMO  = 0x34,
    HOST_ERR_RSP          = 0xFF,
};

enum HostStatus : uint8_t {
    STATUS_OK              = 0x00,
    STATUS_ERR_CRC         = 0x01,
    STATUS_ERR_BAD_PARAM   = 0x02,
    STATUS_ERR_FPGA_DOWN   = 0x03,
    STATUS_ERR_FPGA_LOAD   = 0x04,
    STATUS_ERR_WRONG_PERS  = 0x05,
    STATUS_ERR_UNSUPPORTED = 0x06,
};

static inline uint16_t crc16_ccitt(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

#ifdef __cplusplus
} // namespace sqc
#endif
