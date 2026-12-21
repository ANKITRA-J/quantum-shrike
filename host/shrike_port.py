"""Choose the Shrike-Fi UART, never a generic serial or native debug port."""
import sys
from serial.tools.list_ports import comports

UART = (0x1A86, 0x55D4)


def choose_port(requested=None):
    devices = list(comports())
    candidates = [item.device for item in devices if (item.vid, item.pid) == UART]
    if requested:
        if requested not in candidates:
            raise ValueError("This port is not a detected CH9102 (1A86:55D4). Check the UART socket and cable.")
        return requested
    if not candidates:
        raise ValueError("No Shrike-Fi UART found. Use a data cable in the USB-C socket marked UART on the back.")
    if len(candidates) > 1:
        raise ValueError("Multiple CH9102 ports found. Pass --port followed by one of " + ", ".join(candidates))
    return candidates[0]


if __name__ == "__main__":
    try:
        print(choose_port(sys.argv[1] if len(sys.argv) > 1 else None))
    except ValueError as exc:
        sys.exit(str(exc))
