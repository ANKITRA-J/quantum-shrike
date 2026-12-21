# Testing SQC-1

Run commands from the repository root. See the [README](../README.md) for environment setup. No hardware, network or firmware writes are required for the reference tests once dependencies are installed.

## Local checks

```sh
make test
make sim-local
make report site
pio run -d firmware -e shrike_fi -e shrike_fi_large
```

- `make test` uses a C++17 compiler, gzip, Python and Node.js 22. It checks reference arithmetic, protocol encoding, full-state comparisons, sampling, OpenQASM and the public test cases below. Install `host/requirements-qiskit.txt` in the active Python environment for the additional Qiskit comparison.
- `make sim-local` needs Icarus Verilog, `vvp` and Yosys with `yosys-config` and the Xilinx simulation cells. It exercises the multiplier, modular arithmetic, quantum SPI and NTT SPI benches.
- `make report site` regenerates the [report](TECHNICAL_REPORT.md), [summary](data/summary.json) and `build/site/` from recorded samples.
- The PlatformIO command compiles both configurations. The standard `shrike_fi` build is the hardware-tested version. The large build reserves 128 KiB for amplitudes and needs separate hardware qualification.

For browser tests, run the following in a Python virtual environment after building the site.

```sh
python -m pip install playwright==1.66.1
python -m playwright install chromium --only-shell
python scripts/check_studio.py
```

The [CI workflow](../.github/workflows/test.yml) runs the software checks, builds both firmware variants and archives the standard application and static site. Hardware tests require an explicit local invocation.

## Hosted USB client

The browser checks cover the horizontal board explorer, UART labels on both faces, the architecture diagram, all 21 guide entries, the locked editor, legacy offline URLs, cancelled selection, denied access, a busy port, unsupported USB devices, incorrect FPGA results and unavailable Web Serial. The live browser check also switches between lessons in all three labs and changes the double slit sample size. Node tests cover split frames, stale replies, bad checksums, unplugging, timeouts and unsupported commands.

For a hardware test of the static build, first close all other USB clients. Install pyserial and Playwright using the steps above and in the README, then run

```sh
make site
python scripts/check_usb.py --port /dev/cu.usbserial-XXXXX
```

Replace the example path with the CH9102 port. The harness runs the built site locally and adapts only the chooser and serial streams to pyserial. Studio performs framing, reads hardware replies, compares all amplitudes for 2, 10 and 12 wires, runs the board PQC checks, and returns to the quantum image on success. It rejects network requests. To test the native permission dialog, follow the [hosted connection steps](../README.md#connect-a-shrike-fi-to-the-hosted-studio) in a desktop browser.

## Live tests on a configured board

Start Studio with the [updated application](PROTOCOL.md) and both LittleFS images already present. Keep the server on localhost. The lab displays intermediate values and demo keys. Use disposable inputs only.

```sh
python host/studio_server.py
```

In a second terminal with the same environment, run the live checks. The browser check also needs Qiskit and Chromium.

```sh
python host/live_checks.py
python scripts/check_studio.py --live
```

The regression suite checks FPGA against MCU and floating point at 2, 9, 10, 11 and 12 qubits, full shot counts, concurrent readbacks, high controls, SWAP, 64 operations, NTT/INTT, all three paired ML-KEM parameter sets, hybrid agreement and SLH-DSA verification including a modified signature. It switches the active FPGA image in volatile logic and restores the quantum image in a cleanup step. Neither command writes flash.

### Direct serial tests and benchmarks

Stop Studio with Ctrl+C first. Choose the correct port from the list. Replace the example value of `PORT` below.

```sh
python host/sqc_cli.py ports
PORT=/dev/cu.usbserial-XXXXX
python host/sqc_cli.py --port "$PORT" selftest
mkdir -p build
python host/bench_board.py --port "$PORT" --repeats 10 --output build/board-local.json
```

Each series uses one software reference and checks all 1,024 amplitudes after each FPGA run. The two circuits are defined in [bench_board.py](../host/bench_board.py). The v1 samples were taken **before** the update using `--legacy` on the original application. Passing that flag on updated firmware only changes the encoding and still runs the new scheduler. For an independent comparison use the recorded [v1](data/board-v1.json) and [v2](data/board-v2.json) samples. Keep new runs separate so existing measurements stay reproducible. Restart Studio when finished.

## Public known-answer cases

[ref/acvp.txt.gz](../ref/acvp.txt.gz) is a compact offline subset of the public [NIST ACVP-Server vectors at c719d09](https://github.com/usnistgov/ACVP-Server/tree/c719d09ba78c58c8a2083f0967c23fafb2e088bc/gen-val/json-files). Each line begins with operation, parameter set and test case ID followed by hex fields. A dash denotes an empty field. The inputs include public test keys only.

| Source directory under `gen-val/json-files` | Selection from `internalProjection.json` | Fields in order |
|---|---|---|
| `ML-KEM-keyGen-FIPS203` | All three parameter sets | d, z, ek, dk |
| `ML-KEM-encapDecap-FIPS203` | Encapsulation | ek, m, c, k |
| `ML-KEM-encapDecap-FIPS203` | Decapsulation, excluding separate key checks | dk, c, k |
| `SLH-DSA-keyGen-FIPS205` | SHA2-128f | skSeed, skPrf, pkSeed, sk, pk |
| `SLH-DSA-sigGen-FIPS205` | SHA2-128f, group 1, cases 1–7, deterministic pure external interface | sk, pk, message, context, signature |

[The C++ runner](../ref/test_acvp.cpp) checks 180 ML-KEM cases, 10 SLH key generations and seven complete signatures including verification. These tests cover selected [FIPS 203](https://doi.org/10.6028/NIST.FIPS.203) and [FIPS 205](https://doi.org/10.6028/NIST.FIPS.205) outputs on the host. They confer no certification or production assurance.

## Firmware release checks

Build in the default PlatformIO environment and assemble the release files.

```bash
pio run -d firmware -e shrike_fi
pio run -d firmware -e shrike_fi -t buildfs
python3 scripts/package_firmware.py
```

The packager checks image headers, sizes and the standard partition map. See `build/release/` for the ZIP, standalone application and checksums. Extract the ZIP and follow the [dry-run instructions](FIRMWARE.md) before publishing. The dry run performs no flash writes.
