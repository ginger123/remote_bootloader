# Uploading your app over LoRa (development)

`pio run -t upload` sends your app to the target over LoRa instead of a cable. Your PC is
connected to the **backend board**; the target only needs power.

## Prerequisites

- Target (front unit): flashed once by cable with this repo's `pio run -e flash_all -t upload`.
- Backend board: flashed with `pio run -e backend -t upload`, connected over USB.
- Your app is built for the same board and `partitions.csv` as `main_app`.

## Install (once)

Into PlatformIO's own Python, which runs the upload command:

```sh
~/.platformio/penv/Scripts/pip install -e <path-to-this-repo>/server   # Windows
~/.platformio/penv/bin/pip install -e <path-to-this-repo>/server       # Linux / macOS
```

## Use

In your `platformio.ini` env:

```ini
upload_protocol = custom
custom_lora_backend_port = COM6     ; the backend board's port
upload_command = $PYTHONEXE -m lora_backend.dev_upload --port ${this.custom_lora_backend_port} $SOURCE
; Or use the port picked in the IDE's port selector (or upload_port) instead:
; upload_command = $PYTHONEXE -m lora_backend.dev_upload --port $UPLOAD_PORT $SOURCE
```

Use `custom_lora_backend_port`, not `upload_port`: the IDE's port selector overrides `upload_port`.

Then `pio run -t upload` and reset the target (it asks for an update when its bootloader starts
`ota_part`). The command exits `0` once the target reports success, non-zero otherwise.
An image takes roughly 45 s per 4 KB sector.

Options (append to `upload_command`):

| Option | Meaning |
|---|---|
| `--device-id N` | Update only target `N`; others are ignored. Default: any target. |
| `--ver N` | Image version. Default: one above the target's, so every upload is taken. |
| `--timeout S` | Fail if no target asks within `S` seconds. Default: wait forever. |

Limit: the image must fit `main_app` (7.375 MB on the 8 MB Heltec layout) and the OTA protocol's
4 MB maximum.
