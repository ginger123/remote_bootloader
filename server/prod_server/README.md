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
| POST | `/api/devices/<id>/image` | Multipart `file` (firmware.bin) + `ver` + `name`: serve it to device `<id>` |
| DELETE | `/api/devices/<id>/image` | Stop serving device `<id>` |

For `POST`'ing a new image run
```sh
curl -F file=@.pio/build/main_app/firmware.bin -F ver=2 -F "name=sensor fw" http://127.0.0.1:5000/api/devices/1/image
```

Devices without an image get no reply.

## Database

Everything that must survive a restart is in one SQLite file, `lora_prod_server.db` in the current
directory (`--db` to change it); the schema is `lora_prod_server/schema.sql`:

- `firmwares`: every uploaded firmware.bin, with its name and sha256. Never changed or deleted by the server.
- `assignments`: which firmware and version each device is served now.
- `devices`: the latest state of each front unit (last seen, running version, last update status).
- `device_events`: append-only history of version changes, update results and (un)assignments.

Each change is one transaction and is committed before the server acts on it, so the file never holds
half of an upload. Back it up while the server runs with `sqlite3 lora_prod_server.db ".backup copy.db"`.

## Tests

```sh
cd server/prod_server
python -m unittest
```
