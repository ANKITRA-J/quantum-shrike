"""Package only the standard 8 MB Shrike-Fi build after pio run and buildfs."""
import hashlib
import os
import struct
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "firmware/.pio/build/shrike_fi"
OUT = ROOT / "build/release"
CORE = Path(os.environ.get("PLATFORMIO_CORE_DIR", "~/.platformio")).expanduser()
KIT = "quantum-shrike-firmware"


def checksums(files):
    return "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n"
                   for name, data in sorted(files.items())).encode()


def validate(files):
    for name in ("bootloader.bin", "firmware.bin"):
        header = files[name][:24]
        if len(header) != 24 or header[0] != 0xe9 or header[3] >> 4 != 3 or header[12:14] != b"\x09\x00":
            raise ValueError(f"{name} is not an 8 MB ESP32-S3 image")
    table = files["partitions.bin"]
    layout = {}
    for pos in range(0, len(table), 32):
        magic, kind, sub, addr, size, label, _ = struct.unpack_from("<HBBII16sI", table, pos)
        if magic != 0x50aa:
            break
        layout[label.rstrip(b"\0")] = kind, sub, addr, size
    if (layout.get(b"app0") != (0, 16, 0x10000, 0x330000) or
            layout.get(b"otadata") != (1, 0, 0xe000, 8192) or
            layout.get(b"spiffs") != (1, 130, 0x670000, 0x180000)):
        raise ValueError("The partition table no longer matches the flash script.")
    if (len(files["littlefs.bin"]) != 0x180000 or len(files["firmware.bin"]) > 0x330000
            or len(files["bootloader.bin"]) > 0x8000 or len(files["boot_app0.bin"]) != 8192):
        raise ValueError("Wrong image size for the standard partitions.")


def main():
    files = {name + ".bin": (BUILD / (name + ".bin")).read_bytes()
             for name in ("firmware", "partitions", "bootloader", "littlefs")}
    files["boot_app0.bin"] = (CORE / "packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin").read_bytes()
    validate(files)
    files["flash.sh"] = (ROOT / "scripts/flash.sh").read_bytes()
    files["shrike_port.py"] = (ROOT / "host/shrike_port.py").read_bytes()
    files["README.md"] = (ROOT / "docs/FIRMWARE.md").read_bytes()
    files["SHA256SUMS"] = checksums(files)
    OUT.mkdir(exist_ok=True, parents=True)
    archive = OUT / (KIT + ".zip")
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as out:
        for name, data in sorted(files.items()):
            entry = zipfile.ZipInfo(KIT + "/" + name)
            entry.external_attr = (0o100755 if name == "flash.sh" else 0o100644) << 16
            out.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED)
    (OUT / "firmware.bin").write_bytes(files["firmware.bin"])
    (OUT / "SHA256SUMS").write_bytes(checksums({"firmware.bin": files["firmware.bin"], archive.name: archive.read_bytes()}))
    print(archive)


if __name__ == "__main__":
    main()
