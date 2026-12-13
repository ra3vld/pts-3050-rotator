"""Manual identification only. No flash/EEPROM image argument is accepted."""
import argparse
from datetime import datetime, timezone
from pathlib import Path
import re
import subprocess
import sys


def identify(port, folder):
    # Don't forward arbitrary flags, a filename, a reset command or trim options.
    command = [sys.executable, "-I", "-m", "stcgal", "-P", "auto", f"--port={port}"]
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
    log = folder / f"isp-info-{stamp}.txt"
    print(f"Ожидание ISP на {port}, до 45 с. Журнал {log}", flush=True)
    with log.open("x", encoding="utf-8") as out:
        out.write(f"ISP identification only, no firmware dump. UTC {stamp}, {port}\n")
        try:
            result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, timeout=45, check=False)
        except subprocess.TimeoutExpired:
            out.write("TIMEOUT\n")
            raise SystemExit("Нет ответа ISP за 45 с")
        out.write(result.stdout)
    print(result.stdout)
    if result.returncode or not re.search(r"(?m)^\s*Name: STC8G2K64S4\s*$", result.stdout) or not re.search(
            r"(?m)^\s*Magic: F764\s*$", result.stdout):
        raise SystemExit("Модель STC8G2K64S4 / F764 не подтверждена")
    print("Сохранены сведения ISP. Содержимое Flash и EEPROM не считано.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Сведения ISP. Сначала прочитайте docs/isp.md.")
    parser.add_argument("--port", required=True, type=Path, help="Явный путь к USB-UART в /dev")
    opts = parser.parse_args()
    device = opts.port.resolve()
    if not re.fullmatch(r"/dev/tty(?:USB|ACM)[0-9]+", str(device)) or not device.is_char_device():
        parser.error("Укажите существующий USB-UART, например /dev/serial/by-id/…")
    identify(device, Path("backups"))
