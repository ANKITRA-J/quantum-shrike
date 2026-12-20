#include "ShrikeFiFPGA.h"
#include <LittleFS.h>
#include "sqc_protocol.h"

ShrikeFiFPGA::ShrikeFiFPGA() : hspi_(HSPI) {}

bool ShrikeFiFPGA::begin(uint32_t cfg_spi_hz, uint32_t run_spi_hz) {
    cfg_hz_ = cfg_spi_hz;
    run_hz_ = run_spi_hz;

    pinMode(shrike_fi::PIN_FPGA_EN, OUTPUT);
    pinMode(shrike_fi::PIN_FPGA_PWR, OUTPUT);
    pinMode(shrike_fi::PIN_SPI_SS, OUTPUT);

    digitalWrite(shrike_fi::PIN_SPI_SS, HIGH);
    // Keep nSLEEP (EN) high during reset so BRAM does not read 0 on reload.
    digitalWrite(shrike_fi::PIN_FPGA_EN, HIGH);
    digitalWrite(shrike_fi::PIN_FPGA_PWR, LOW);

    hspi_.begin(shrike_fi::PIN_SPI_SCLK,
                shrike_fi::PIN_SPI_MISO,
                shrike_fi::PIN_SPI_MOSI,
                shrike_fi::PIN_SPI_SS);

    if (!LittleFS.begin(false)) {
        err_ = "LittleFS mount failed";
        return false;
    }
    err_ = "";
    return true;
}

void ShrikeFiFPGA::holdReset() {
    digitalWrite(shrike_fi::PIN_SPI_SS, LOW);
    digitalWrite(shrike_fi::PIN_FPGA_EN, HIGH);
    digitalWrite(shrike_fi::PIN_FPGA_PWR, LOW);
}

bool ShrikeFiFPGA::loadFromLittleFS(const char* path) {
    if (!LittleFS.exists(path)) {
        err_ = "bitstream file missing";
        return false;
    }
    File f = LittleFS.open(path, "r");
    if (!f || f.size() != BITSTREAM_SIZE) {
        if (f) f.close();
        err_ = "invalid bitstream size (expected 46408 B)";
        return false;
    }

    uint32_t t0 = millis();
    holdReset();
    delay(100);
    digitalWrite(shrike_fi::PIN_FPGA_PWR, HIGH);
    delay(500);
    digitalWrite(shrike_fi::PIN_SPI_SS, HIGH);
    delayMicroseconds(2000);
    digitalWrite(shrike_fi::PIN_SPI_SS, LOW);

    hspi_.beginTransaction(SPISettings(cfg_hz_, MSBFIRST, SPI_MODE0));
    uint8_t buf[1024];
    size_t sent = 0;
    while (sent < BITSTREAM_SIZE) {
        size_t n = f.read(buf, sizeof(buf));
        if (n == 0) break;
        hspi_.transfer(buf, n);
        sent += n;
    }
    hspi_.endTransaction();
    digitalWrite(shrike_fi::PIN_SPI_SS, HIGH);
    f.close();
    delay(50);

    load_ms_ = millis() - t0;
    if (sent != BITSTREAM_SIZE) {
        err_ = "short SPI bitstream write";
        return false;
    }
    err_ = "";
    return true;
}

bool ShrikeFiFPGA::spiTransfer(const uint8_t* tx, uint8_t* rx, size_t len) {
    hspi_.beginTransaction(SPISettings(run_hz_, MSBFIRST, SPI_MODE0));
    digitalWrite(shrike_fi::PIN_SPI_SS, LOW);
    // Aligned whole words only. The ESP32 HAL may read a complete final word.
    // Hold CS for the entire transaction, including any remaining bytes.
    size_t bulk = 0;
    if (tx && len >= 64 && ((uintptr_t(tx) | uintptr_t(rx)) & 3u) == 0) {
        bulk = len & ~size_t(3);
        hspi_.transferBytes(tx, rx, bulk);
    }
    for (size_t i = bulk; i < len; ++i) {
        uint8_t r = hspi_.transfer(tx ? tx[i] : 0x00);
        if (rx) rx[i] = r;
    }
    digitalWrite(shrike_fi::PIN_SPI_SS, HIGH);
    hspi_.endTransaction();
    return true;
}

bool ShrikeFiFPGA::pollReady(uint8_t& status_out, uint32_t max_tries) {
    uint8_t tx[2] = {sqc::SPI_Q_GET_INFO, 0x00};
    uint8_t rx[2] = {0, 0};
    for (uint32_t i = 0; i < max_tries; ++i) {
        spiTransfer(tx, rx, 2);
        if (rx[0] == sqc::SPI_STATUS_READY) {
            status_out = rx[1];
            return true;
        }
        if (rx[0] != sqc::SPI_STATUS_BUSY) {
            status_out = rx[0];
            return false;
        }
        delayMicroseconds(10);
    }
    status_out = sqc::SPI_STATUS_BUSY;
    return false;
}

bool ShrikeFiFPGA::readQuantumTelemetry(uint8_t& id_out, uint32_t& cycles_out) {
    uint8_t tx[5] = {sqc::SPI_Q_GET_INFO, 0, 0, 0, 0};
    uint8_t rx[5] = {0, 0, 0, 0, 0};
    for (uint32_t i = 0; i < 10000; ++i) {
        spiTransfer(tx, rx, 5);
        if (rx[0] == sqc::SPI_STATUS_READY) {
            id_out = rx[1];
            cycles_out = (uint32_t)rx[2] | ((uint32_t)rx[3] << 8) | ((uint32_t)rx[4] << 16);
            return true;
        }
        if (rx[0] != sqc::SPI_STATUS_BUSY) {
            id_out = rx[0];
            cycles_out = 0;
            return false;
        }
        delayMicroseconds(10);
    }
    id_out = sqc::SPI_STATUS_BUSY;
    cycles_out = 0;
    return false;
}
