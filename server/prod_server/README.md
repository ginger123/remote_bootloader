# prod_server

Production OTA server: one backend board serves many front units, each its own image, and a small
web server shows the devices and takes uploads. Separate from `server/` (`lora-backend`) so the dev
install never pulls Flask.

## Install

Both packages in one command (`lora-backend` is the local `server/`, not on PyPI):

```sh
cd server
pip install -e . -e prod_server
```

## Run

```sh
python -m lora_prod_server --port COM6            # or: lora-prod-server --port COM6
```

Open http://127.0.0.1:5000. Reset a front unit so it asks; it appears under Devices. Assign it a
`firmware.bin` and a version above the one it runs; it updates the next time it asks.
`--host 0.0.0.0` to reach the page from other machines, `--http-port` to change the port.

## API

| Method | Path | |
|---|---|---|
| GET | `/api/status` | Backend link status and every seen or assigned device |
| POST | `/api/devices/<id>/image` | Multipart `file` (firmware.bin) + `ver`: serve it to device `<id>` |
| DELETE | `/api/devices/<id>/image` | Stop serving device `<id>` |

For `POST`'ing a new image run
```sh
curl -F file=@.pio/build/main_app/firmware.bin -F ver=2 http://127.0.0.1:5000/api/devices/1/image
```

Assignments are in memory only for now (lost on restart). Devices without an image get no reply.

## Tests

```sh
cd server/prod_server
python -m unittest
```
