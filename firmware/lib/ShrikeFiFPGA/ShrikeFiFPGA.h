#pragma once
#include <Arduino.h>
#include <SPI.h>
#include "shrike_fi_pins.h"

class ShrikeFiFPGA {
public:
    static constexpr size_t BITSTREAM_SIZE = 46408;

    ShrikeFiFPGA();

    bool begin(uint32_t cfg_spi_hz = 1600000, uint32_t run_spi_hz = 1000000);
    bool loadFromLittleFS(const char* path);
    void holdReset();

    // Runtime full-duplex SPI transaction (Mode 0, MSB first).
    bool spiTransfer(const uint8_t* tx, uint8_t* rx, size_t len);
    bool pollReady(uint8_t& status_out, uint32_t max_tries = 10000);
    bool readQuantumTelemetry(uint8_t& id_out, uint32_t& cycles_out);
    void setRunSpiHz(uint32_t hz) { run_hz_ = hz; }

    const char* lastError() const { return err_; }
    uint32_t loadTimeMs() const { return load_ms_; }

private:
    SPIClass hspi_;
    uint32_t cfg_hz_ = 1600000;
    uint32_t run_hz_ = 1000000;
    const char* err_ = "";
    uint32_t load_ms_ = 0;
};
