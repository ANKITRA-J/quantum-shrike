# Install Quantum Shrike on a Vicharak Shrike-Fi

Use the standard **8 MB ESP32-S3FN8 Shrike-Fi** with a USB-C data cable. This build supports 12 simulated qubits. If Studio already connects and both FPGA images work, you can skip installation.

## First installation

1. Download [quantum-shrike-firmware.zip](https://github.com/ANKITRA-J/quantum-shrike/releases/latest/download/quantum-shrike-firmware.zip) from [Releases](https://github.com/ANKITRA-J/quantum-shrike/releases/latest). Extract it and open a terminal inside the `quantum-shrike-firmware` folder. Leave the files together.
2. Back up anything you need from the board. A full install writes the bootloader, partition table, OTA selection, application and LittleFS. Existing LittleFS files will be replaced. The script does not erase the entire chip.
3. Plug into the socket marked **UART** on the back. With the components facing you and the antenna up, use the right-hand socket. Close Studio and all serial monitors.
4. In Bash on macOS or Linux, use Python 3.10 or newer and run

```bash
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install 'esptool>=5,<6' pyserial
bash flash.sh --dry-run
```

The dry run checks the kit, dependencies and USB port without opening the device. It cannot identify a blank board from firmware. Other devices use the same CH9102 adapter. Check the physical board and port before confirming. If more than one port matches, add `--port /dev/ttyUSB0` using the actual device name.

5. Run `bash flash.sh` and confirm the selected device. Leave USB connected until the command finishes. If esptool cannot start the connection, hold BOOT, tap RESET, release BOOT and retry. Press RESET once after programming if needed.
6. Open [Studio](https://quantum-shrike.vercel.app/studio/) in desktop Chrome or Edge. Choose **Connect USB**, select **USB Single Serial**, and pick **Guide mode** after the FPGA check.

## Updating an installed board

Run `bash flash.sh --app-only` in the extracted kit to update **only app0**. This requires the same partition layout, app0 selected for boot and both compatible images already present. The separate [firmware.bin](https://github.com/ANKITRA-J/quantum-shrike/releases/latest/download/firmware.bin) is that application alone. A fresh board needs the ZIP.

| File | Flash offset | Purpose |
| --- | --- | --- |
| `bootloader.bin` | `0x0000` | ESP32-S3 startup |
| `partitions.bin` | `0x8000` | 8 MB partition map |
| `boot_app0.bin` | `0xe000` | OTA boot selection |
| `firmware.bin` | `0x10000` | SQC-1 app0 |
| `littlefs.bin` | `0x670000` | Quantum and ML-KEM FPGA images |

`--skip-fs` preserves LittleFS but writes boot data. `--fs-only` replaces LittleFS alone. Use these only on the standard layout. Run `bash flash.sh --help` for the available flags.

Verify a downloaded asset by comparing its `shasum -a 256` or `sha256sum` result with the separate `SHA256SUMS` release file. The ZIP contains its own checksums. To build from source instead, see the [repository setup](https://github.com/ANKITRA-J/quantum-shrike#quick-start).
