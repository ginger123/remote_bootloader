"""LoRa pong test: answer each "PING <n>" from ota_part with "PONG <n>".

Run from server/:  python -m lora_backend.ping_pong --port COM6
"""
from __future__ import annotations

import argparse
import logging
import re

from serial.tools import list_ports

from .device import DEFAULT_BAUDRATE, BackendDevice, DeviceError

log = logging.getLogger("ping_pong")

RX_WAIT_S = 5.0
_PING = re.compile(rb"^PING (\d+)$")


def pong_loop(device: BackendDevice) -> None:
    pongs = 0
    while True:
        packet = device.recv_lora(timeout=RX_WAIT_S)
        if packet is None:
            log.info("waiting for PING...")
            continue
        log.info('RX "%s" rssi=%.1f dBm snr=%.1f dB',
                 packet.payload.decode("ascii", errors="replace"), packet.rssi_dbm, packet.snr_db)

        match = _PING.match(packet.payload)
        if match is None:
            log.warning("not a PING, ignored")
            continue
        seq = int(match.group(1))
        try:
            device.send_lora(b"PONG %d" % seq)
        except DeviceError as exc:
            log.error("TX PONG %d failed: %s", seq, exc)
            continue
        pongs += 1
        log.info("TX PONG %d ok (total %d)", seq, pongs)


def main() -> None:
    # TODO: consider moving to typer
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", help="serial port of the backend board, e.g. COM6 or /dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUDRATE)
    parser.add_argument("--list", action="store_true", help="list serial ports and exit")
    args = parser.parse_args()

    if args.list:
        for port in list_ports.comports():
            print(f"{port.device}\t{port.description}")
        return
    if args.port is None:
        parser.error("--port is required (use --list to see the ports)")

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)-7s %(name)s: %(message)s")
    with BackendDevice(args.port, args.baud) as device:
        try:
            pong_loop(device)
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
