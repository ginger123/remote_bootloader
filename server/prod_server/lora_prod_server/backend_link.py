"""The backend board: owns its serial port and answers the front units in a background thread."""
from __future__ import annotations

import logging
import threading

import serial

from lora_backend.device import DEFAULT_BAUDRATE, BackendDevice, DeviceError
from lora_backend.ota_responder import recv_packet, send_replies

from .serving import ResponderRouter

log = logging.getLogger("backend_link")


class BackendLink:
    """Answers every front unit through the router, so each unit gets its own image."""

    def __init__(self, com_port: str, router: ResponderRouter, baud: int = DEFAULT_BAUDRATE) -> None:
        self.com_port = com_port
        self._router = router
        self._baud = baud
        self._thread: threading.Thread | None = None
        self.error: str | None = None

    def start(self) -> None:
        # Daemon: the loop never returns, the process ends when the web server does.
        self._thread = threading.Thread(target=self._run, name="backend-link", daemon=True)
        self._thread.start()

    def status(self) -> dict:
        running = self._thread is not None and self._thread.is_alive()
        return {"port": self.com_port, "connected": running and self.error is None, "error": self.error}

    def _run(self) -> None:
        # TODO: reconnect when the board is unplugged or resets.
        try:
            with BackendDevice(self.com_port, self._baud) as device:
                log.info("serving front units through %s", self.com_port)
                self._serve(device)
        except (serial.SerialException, DeviceError) as exc:
            self.error = str(exc)
            log.error("backend board on %s: %s", self.com_port, exc)

    def _serve(self, device: BackendDevice) -> None:
        # Unlike the dev respond_loop() this never stops: units keep asking for as long as the server runs.
        while True:
            packet = recv_packet(device)
            if packet is not None:
                send_replies(device, self._router.handle(packet))
