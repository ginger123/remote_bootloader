"""Run the OTA server: python -m lora_prod_server --port COM6, then open http://127.0.0.1:5000"""
from __future__ import annotations

import argparse
import logging

from lora_backend.device import DEFAULT_BAUDRATE

from .app import create_app
from .backend_link import BackendLink
from .serving import ResponderRouter
from .store import Store

DEFAULT_HTTP_PORT = 5000
DEFAULT_DB_PATH = "lora_prod_server.db"


def main() -> None:
    parser = argparse.ArgumentParser(description="LoRa OTA server: serves each front unit its assigned image")
    parser.add_argument("--port", required=True, help="serial port of the backend board, e.g. COM6 or /dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUDRATE)
    parser.add_argument("--host", default="127.0.0.1", help="address the web server listens on (0.0.0.0 for all)")
    parser.add_argument("--http-port", type=int, default=DEFAULT_HTTP_PORT)
    parser.add_argument("--db", default=DEFAULT_DB_PATH, help="SQLite file with the firmwares and device history")
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)-7s %(name)s: %(message)s")
    router = ResponderRouter(Store(args.db))
    link = BackendLink(args.port, router, args.baud)
    link.start()
    # Flask's development server: enough for now. TODO: a production WSGI server (e.g. waitress).
    create_app(router, link).run(host=args.host, port=args.http_port)


if __name__ == "__main__":
    main()
