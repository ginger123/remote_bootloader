# server

Host side of the backend board. The board is a serial <-> LoRa bridge
(`src/backend/`); everything that decides what to send lives here.

## Setup

Python 3.10+. The only third-party dependency is `pyserial`.

```sh
cd server
python -m venv .venv
.venv\Scripts\activate          # Windows
source .venv/bin/activate       # Linux / macOS
pip install -r requirements.txt
```

## Run

From `server/`, with the venv active and no serial monitor open on the port:

```sh
python -m lora_backend.ping_pong --list              # show serial ports
python -m lora_backend.ping_pong --port COM6         # Windows
python -m lora_backend.ping_pong --port /dev/ttyUSB0 # Linux
```

It answers each `PING <n>` from ota_part with `PONG <n>`. Device logs are printed
under the `device` logger; text that isn't in a frame (boot output, panics) under
`device.raw`.

The OTA process (ota_part built with `OTA_PART_LORA_PING_TEST` 0):

```sh
python -m lora_backend.ota_responder --port COM6 --ver 1 --seed 1
```

It generates a random 7-sector image and serves it: version, the requested blocks (448 `DATA`
packets, about 5 minutes), the sector hash requests and `UPDATE_COMPLETE`. Start it, then reset
the front unit, which runs the process once per boot and **writes the image to its `main_app`
partition**.

- `--ver N`: the image is version N, offered only to a front unit on an older version. Without
  it every `VERSION_REQ` is answered with a version one above the front unit's, so every boot
  updates again.
- `--seed N`: the same image on every run. Needed to resume an update after restarting the
  script, because the front unit refuses an image whose SHA256 changed under the same version.

On Linux the user needs access to the port (usually the `dialout` group).

## Tests

```sh
python -m unittest
```

## Layout

| File | Purpose |
|---|---|
| `lora_backend/protocol.py` | TLV frame encode/decode. No I/O. Mirror of `src/backend/serial_tlv_proto.h` |
| `lora_backend/ota_protocol.py` | OTA packet encode/decode. No I/O. Mirror of `src/ota_part/ota_proto.h`, see `docs/ota_protocol.md` |
| `lora_backend/device.py` | `BackendDevice`: serial port, reader thread, `send_lora()` / `recv_lora()` |
| `lora_backend/ping_pong.py` | The pong test (ota_part built with `OTA_PART_LORA_PING_TEST` 1) |
| `lora_backend/version_responder.py` | OTA packet test: answers `VERSION_REQ` with a fixed `VERSION_RESP`, or `ABORT` with `--abort` |
| `lora_backend/ota_responder.py` | OTA test backend: serves a random 7-sector image (version, data, sector hash, update complete) |
| `tests/` | Unit tests of both protocols and of the OTA responder (no hardware) |
