"""Serial connection to the backend board."""
from __future__ import annotations

import logging
import queue
import re
import threading

import serial

from . import protocol
from .protocol import Frame, FrameDecoder, LoraPacket, TlvType

log = logging.getLogger(__name__)
device_log = logging.getLogger("device")
raw_log = logging.getLogger("device.raw")

DEFAULT_BAUDRATE = 115200
_READ_TIMEOUT_S = 0.1
# Covers the LoRa airtime of the largest packet the backend sends (76-byte DATA: ~5.1 s at SF12 /
# 125 kHz, CR 4/8, preamble 16) with room to spare. RadioLib gives up on its own after 5x airtime.
DEFAULT_TX_TIMEOUT_S = 20.0

# ESP_LOGx lines look like "I (1234) tag: message".
_ESP_LOG_LINE = re.compile(r"^([EWIDV]) \(\d+\) ")
_ESP_LOG_LEVELS = {
    "E": logging.ERROR,
    "W": logging.WARNING,
    "I": logging.INFO,
    "D": logging.DEBUG,
    "V": logging.DEBUG,
}


class DeviceError(Exception):
    pass


class _LineBuffer:
    """Collects text that may arrive split at any byte and hands out complete lines."""

    def __init__(self) -> None:
        self._buf = bytearray()

    def feed(self, data: bytes) -> list[str]:
        self._buf += data
        *lines, rest = self._buf.split(b"\n")
        self._buf = bytearray(rest)
        return [line.decode("utf-8", errors="replace").rstrip("\r") for line in lines]


class BackendDevice:
    """Owns the serial port. A reader thread decodes frames; LoRa packets are queued for recv_lora()."""

    def __init__(self, port: str, baudrate: int = DEFAULT_BAUDRATE) -> None:
        self._serial = serial.Serial()
        self._serial.port = port
        self._serial.baudrate = baudrate
        self._serial.timeout = _READ_TIMEOUT_S
        # On ESP32 dev boards DTR/RTS drive EN/IO0; leaving them asserted would hold or reset the chip.
        self._serial.dtr = False
        self._serial.rts = False

        self._decoder = FrameDecoder()
        self._log_lines = _LineBuffer()
        self._raw_lines = _LineBuffer()
        self._rx_packets: queue.Queue[LoraPacket] = queue.Queue()
        self._tx_results: queue.Queue[int] = queue.Queue()
        self._write_lock = threading.Lock()
        self._stop = threading.Event()
        self._reader: threading.Thread | None = None
        self._reader_error: Exception | None = None

    def __enter__(self) -> BackendDevice:
        self.open()
        return self

    def __exit__(self, *exc_info: object) -> None:
        self.close()

    def open(self) -> None:
        self._serial.open()
        self._stop.clear()
        self._reader = threading.Thread(target=self._read_loop, name="backend-serial", daemon=True)
        self._reader.start()

    def close(self) -> None:
        self._stop.set()
        if self._reader is not None:
            self._reader.join()
            self._reader = None
        self._serial.close()

    def send_frame(self, type_: int, value: bytes = b"") -> None:
        with self._write_lock:
            self._serial.write(protocol.encode_frame(type_, value))

    def send_lora(self, payload: bytes, timeout: float = DEFAULT_TX_TIMEOUT_S) -> None:
        """Transmit one LoRa packet and wait until the device reports it sent."""
        if not 0 < len(payload) <= protocol.MAX_LORA_PAYLOAD:
            raise ValueError(f"LoRa payload must be 1..{protocol.MAX_LORA_PAYLOAD} bytes, got {len(payload)}")
        # A result that arrived after an earlier timeout must not be taken for this packet's.
        while not self._tx_results.empty():
            self._tx_results.get_nowait()
        self.send_frame(TlvType.LORA_TX, payload)
        try:
            err = self._tx_results.get(timeout=timeout)
        except queue.Empty:
            self._check_reader()
            raise DeviceError("no TX result from the device") from None
        if 0 != err:
            raise DeviceError(f"device failed to transmit, esp_err_t 0x{err & 0xFFFFFFFF:x}")

    def recv_lora(self, timeout: float | None = None) -> LoraPacket | None:
        """Next received LoRa packet, or None if none arrived within timeout seconds."""
        try:
            return self._rx_packets.get(timeout=timeout)
        except queue.Empty:
            self._check_reader()
            return None

    def _check_reader(self) -> None:
        if self._reader_error is not None:
            raise DeviceError(f"serial port failed: {self._reader_error}") from self._reader_error

    def _read_loop(self) -> None:
        try:
            while not self._stop.is_set():
                data = self._serial.read(self._serial.in_waiting or 1)
                for item in self._decoder.feed(data):
                    if isinstance(item, Frame):
                        self._handle_frame(item)
                    else:
                        for line in self._raw_lines.feed(item.data):
                            raw_log.info("%s", line)
        except Exception as exc:  # the thread must report, not die silently
            self._reader_error = exc
            log.error("serial reader stopped: %s", exc)

    def _handle_frame(self, frame: Frame) -> None:
        if TlvType.LORA_RX == frame.type:
            self._rx_packets.put(protocol.parse_lora_rx(frame.value))
        elif TlvType.LORA_TX_RESULT == frame.type:
            self._tx_results.put(protocol.parse_lora_tx_result(frame.value))
        elif TlvType.LOG == frame.type:
            for line in self._log_lines.feed(frame.value):
                match = _ESP_LOG_LINE.match(line)
                level = _ESP_LOG_LEVELS[match.group(1)] if match else logging.INFO
                device_log.log(level, "%s", line)
        elif TlvType.READY == frame.type:
            version = protocol.parse_ready(frame.value)
            log.info("device ready (protocol v%d)", version)
            if protocol.PROTOCOL_VERSION != version:
                log.warning("protocol mismatch: host v%d, device v%d", protocol.PROTOCOL_VERSION, version)
        else:
            # Probably a newer device; skip so both sides can be upgraded separately.
            log.warning("unknown frame type 0x%02x (%d bytes) ignored", frame.type, len(frame.value))
