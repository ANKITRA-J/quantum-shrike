#pragma once
#include <stdint.h>

// Verified Shrike-Fi ESP32-S3 <-> SLG47910 pin mapping
// Cross-checked against vicharak-in/shrike (shrike_pinouts.md),
// vicharak-in/shrike_arduino (Shrike.h), and Zephyr shrike_fi board docs.
namespace shrike_fi {
    static constexpr uint8_t PIN_FPGA_EN   = 9;  // SLG47910 nSLEEP
    static constexpr uint8_t PIN_FPGA_PWR  = 8;  // SLG47910 nRST
    static constexpr uint8_t PIN_SPI_SS    = 10; // FPGA GPIO4
    static constexpr uint8_t PIN_SPI_MOSI  = 11; // FPGA GPIO5
    static constexpr uint8_t PIN_SPI_SCLK  = 12; // FPGA GPIO3
    static constexpr uint8_t PIN_SPI_MISO  = 13; // FPGA GPIO6
    static constexpr uint8_t PIN_MCU_LED   = 21; // Active-high blue LED
} // namespace shrike_fi
