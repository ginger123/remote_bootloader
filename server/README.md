# server

Host side of the OTA platform. The esp32 which is connected to the server is a serial <-> LoRa bridge
called the backend (`src/backend/`); it's a "dumb" component and only the server that runs on the computer decides
what to actually send.

For development: uploading over LoRa from PlatformIO: see [DEV_UPLOAD.md](DEV_UPLOAD.md)
(`pio run -e main_app_lora -t upload` is the example in this repo).

For production server (one backend, many front units, web UI): see [prod_server/README.md](prod_server/README.md).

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
packets, about 5 minutes), the sector hash requests and `UPDATE_COMPLETE`. The front unit asks
whenever its bootloader starts `ota_part`, **writes the image to its `main_app` partition** and
restarts. The bootloader accepts the random image by its SHA256, ESP-IDF then rejects it as not
bootable and `ota_part` runs again.

- `--ver N`: the image is version N and every `VERSION_REQ` is answered with it; the front unit
  decides (newer: update, same image: nothing or resume, same version with another image: update,
  older: refused with `UPDATE_COMPLETE(REFUSED_DOWNGRADE)`). Data or sector hash requests for any
  other version are answered with `ABORT`. Without `--ver` every `VERSION_REQ` is answered with a
  version one above the front unit's, so the unit updates again and again.
- `--image FILE`: serve this file, padded with 0xFF to whole sectors, instead of the random image.
  With the `main_app` image the front unit ends up running `main_app` (about 40 sectors, half an
  hour).
- `--device-id N`: answer only front unit `N`.

To build `main_app` and get that image file (the app image only, without the bootloader and the
partition table a build also produces):

```sh
python -m lora_backend.build_image          # builds, writes images/main_app.bin
python -m lora_backend.ota_responder --port COM6 --ver 1 --image images/main_app.bin
```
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
| `lora_backend/ota_responder.py` | OTA test backend: serves a random 7-sector image or an image file (version, data, sector hash, update complete) |
| `lora_backend/build_image.py` | Example: builds `main_app` and writes its image, padded to whole sectors, for `ota_responder --image` |
| `lora_backend/dev_upload.py` | PlatformIO upload command: serves one firmware.bin, exits on `UPDATE_COMPLETE` (see `DEV_UPLOAD.md`) |
| `pyproject.toml` | Makes `server/` pip-installable (into PlatformIO's Python for `dev_upload`) |
| `tests/` | Unit tests of both protocols and of the OTA responder (no hardware) |
