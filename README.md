# remote_bootloader

## Layout: bootloader + two app slots

The bootloader is kept minimal. It only decides which of two programs to boot:

| Partition    | Type / subtype | Offset     | Size   | Purpose                                  |
|--------------|----------------|------------|--------|------------------------------------------|
| `otadata`    | data / ota     | `0xe000`   | 8K     | OTA selection data                       |
| `ota_part`   | app / ota_1    | `0x10000`  | 512K   | OTA / recovery program (`src/ota_part/`) |
| `nvs_ota`    | data / nvs     | `0x90000`  | 20K    | Separate NVS for ota_part                |
| `log_append` | data / `0x40`  | `0x95000`  | 4K     | Append-only boot counter     |
| `nvs`        | data / nvs     | `0x96000`  | 20K    | NVS (used by main_app)                   |
| `main_app`   | app / ota_0    | `0xa0000`  | 7552K  | Main program (`src/main_app/`)           |

`main_app` is the last partition, so a growing main image can't overwrite
anything. See [partitions.csv](partitions.csv), the layout for an 8 MB board (Heltec V3).
[partitions_4mb.csv](partitions_4mb.csv) is the same layout for a 4 MB board
(NodeMCU-32S); only `main_app` is smaller (3456K). See [Boards](#boards).

The partition table is at `0xD000` (`CONFIG_PARTITION_TABLE_OFFSET`), not the
default `0x8000`. The second-stage bootloader starts at `0x0` on ESP32-S3 and at
`0x1000` on ESP32, so the custom bootloader has 52K (`0x0`-`0xCFFF`) on the Heltec V3
and 48K (`0x1000`-`0xCFFF`) on the NodeMCU. Nothing may be placed below `0xE000`.
PlatformIO doesn't run ESP-IDF's bootloader size check, so after bootloader changes
make sure `bootloader.bin` stays under `0xC000`.

The bootloader chooses the slot in `selected_boot_partition()` in
[bootloader_start.c](bootloader_components/main/bootloader_start.c).
`get_boot_target()` is currently a placeholder that returns a constant. 

### Building and flashing

#### TL;DR

use `flash_all` for the entire board.
use `ota_part`/`main_app` to flash only that partition (and all other partitions
such as the bootloader).

`ota_part` and `main_app` are the targets(envs) for the OTA partition
and the normal app, respectively. Each one builds its
program for the partition named by `board_build.app_partition_name` in
[platformio.ini](platformio.ini). The slot's offset and size limit come from
[partitions.csv](partitions.csv). A third env, `flash_all`, handles the whole
board:

```sh
pio run                              # build both apps
pio run -e flash_all -t upload       # build both apps and flash the whole board
pio run -e ota_part -t upload        # flash only ota_part's slot (same for main_app)
```

`flash_all` has no program of its own. Building it builds every env listed in
`custom_flash_envs`. Uploading it flashes **everything in one esptool call**.
This is useful for devices where you physically have to press a button
to enter boot mode and saves hassle.

A per-app upload writes the bootloader, partition table and otadata, plus that
env's own slot only. Use it while iterating on one app. A plain
`pio run -t upload` runs both per-app uploads one after the other, so you would
press BOOT twice; use `flash_all` instead.

All of this is handled by [scripts/flash_slots.py](scripts/flash_slots.py)
(and [scripts/skip_own_build.py](scripts/skip_own_build.py) for `flash_all`).

Each env has its own sdkconfig (`sdkconfig.main_app`, `sdkconfig.ota_part`),
generated from [sdkconfig.defaults](sdkconfig.defaults) and `sdkconfig.defaults.<target>`
(flash size: [esp32s3](sdkconfig.defaults.esp32s3) 8 MB, [esp32](sdkconfig.defaults.esp32)
4 MB) when missing. Put project settings in `sdkconfig.defaults`, then delete the env
sdkconfigs to regenerate them.
There is only one bootloader and partition table on the board, so the sdkconfigs
must stay identical. `flash_all` refuses to flash if they differ.

### Backend device (`env:backend`)

`backend` is the program for a **second board** that serves ota_part over LoRa.
It lives in `src/backend/` and is separate from everything above:

- It uses the **stock** ESP-IDF bootloader. PlatformIO builds the bootloader
  subproject directly, so `BOOTLOADER_IGNORE_EXTRA_COMPONENT` can't be used.
  Instead, [bootloader_components/main/CMakeLists.txt](bootloader_components/main/CMakeLists.txt)
  builds IDF's own `bootloader_start.c` when the sdkconfig is `sdkconfig.backend`.
- It uses its own partition table, [partitions_backend.csv](partitions_backend.csv)
  (one factory app; fits both boards).
- It isn't in `default_envs` or `flash_all`. Build and flash it explicitly:

```sh
pio run -e backend -t upload --upload-port COMx
```

With both boards connected, pass the port (or set `upload_port` / `monitor_port`
in the env) so you don't flash the wrong board.

### Boards

Either board can be either unit. Today the front unit (`ota_part`, `main_app`,
`flash_all`) is a **Heltec WiFi LoRa 32 V3** and the backend a **NodeMCU-32S** with an
external SX1262.

| Board                          | PIO board                | MCU, flash       | LoRa board flag                  |
|--------------------------------|--------------------------|------------------|----------------------------------|
| Heltec WiFi LoRa 32 V3         | `heltec_wifi_lora_32_V3` | ESP32-S3, 8 MB   | `-DLORA_LINK_BOARD_HELTEC_V3`     |
| NodeMCU-32S + SX1262 module    | `nodemcu-32s`            | ESP32, 4 MB      | `-DLORA_LINK_BOARD_NODEMCU_SX1262` |

[platformio.ini](platformio.ini) has one section per board (`[board_heltec_v3]`,
`[board_nodemcu]`: PIO board + LoRa flag) and one per unit (`[frontend]`,
`[backend_unit]`: which board, which partition table). The envs only reference the
unit sections.

To move a unit to the other board:

1. In its unit section, point both `${board_...}` references at the other board.
2. Front unit only: set `partitions` to the table for the board's flash size,
   `partitions.csv` (8 MB, Heltec V3) or `partitions_4mb.csv` (4 MB, NodeMCU).
   The backend keeps `partitions_backend.csv` on either board.
3. Delete the unit's sdkconfigs (`sdkconfig.ota_part` and `sdkconfig.main_app`, or
   `sdkconfig.backend`); they are regenerated for the new chip on the next build.
   A sdkconfig for the wrong chip does not build.
4. Check `upload_port` / `monitor_port` (the backend pins `COM6`).

The Heltec V3's USB port is a CP2102 on UART0, so console, upload (auto-reset into
download mode) and the backend's serial TLV link work as on the NodeMCU.

### LoRa link (`lib/lora_link`)

`LoraLink` ([lib/lora_link/include/lora_link.hpp](lib/lora_link/include/lora_link.hpp))
sends and receives LoRa packets between ota_part and backend. It uses RadioLib
(`lib_deps` of those two envs only; `main_app` has `lib_ignore = lora_link`)
through a small HAL on ESP-IDF drivers (`EspIdfHal`).

- SX1262 wiring, selected by the `LORA_LINK_BOARD_*` flag (see [Boards](#boards)):

  | Board              | SPI host  | SCK | MISO | MOSI | CS | DIO1 | RST | BUSY | TCXO (DIO3) |
  |--------------------|-----------|-----|------|------|----|------|-----|------|-------------|
  | Heltec V3 (on-board) | SPI2    | 9   | 11   | 10   | 8  | 14   | 12  | 13   | 1.8 V       |
  | NodeMCU (module)   | SPI3/VSPI | 18  | 19   | 23   | 5  | 33   | 14  | 32   | 1.6 V       |

  DIO2 drives the RF switch on both (RadioLib's default). A wrong TCXO voltage makes
  `begin()` fail with -706/-707.
- 917.5 MHz, BW 500 kHz, SF7; RadioLib defaults otherwise (CR 4/7, private sync word,
  10 dBm, preamble 8), spelled out in `lora_link.hpp`.
- One instance only (the DIO1 callback has no argument).

Current test: ota_part sends `PING <n>` every 2 s and waits for `PONG <n>`.
The pong is sent by the Python script behind the backend board (next section).
Expected logs:

- ota_part: `TX PING n ok`, `RX "PONG n" rssi=...`, `sent=... pong=... missed=...`
- Python: `RX "PING n" rssi=...`, `TX PONG n ok`

### Backend serial bridge and Python host (`server/`)

The backend board has no logic of its own: it is a bridge between its USB serial
port and `LoraLink`. The logic is in Python, in [server/](server/README.md).

Both sides exchange TLV frames at 115200 baud (little-endian):

| Field   | Size | Notes                                             |
|---------|------|---------------------------------------------------|
| SOF     | 2    | `0xA5 0x5A`                                       |
| type    | 1    |                                                   |
| len     | 2    | length of value                                   |
| value   | len  |                                                   |
| crc32   | 4    | zlib CRC-32 over type, len and value              |

| Type                  | Direction   | Value                                              |
|-----------------------|-------------|----------------------------------------------------|
| `0x01 LORA_TX`        | host -> dev | LoRa payload, 1..255 bytes                         |
| `0x02 LORA_TX_RESULT` | dev -> host | `int32` esp_err_t of that transmit                 |
| `0x03 LORA_RX`        | dev -> host | `int16` RSSI x10, `int16` SNR x10, LoRa payload    |
| `0x10 LOG`            | dev -> host | `ESP_LOGx` text                                    |
| `0x11 READY`          | dev -> host | `uint8` protocol version, sent once after boot     |

The board has a single UART, so `ESP_LOGx` output is sent as `LOG` frames
(`esp_log_set_vprintf`). Bytes outside a frame (boot ROM and bootloader output,
panics) are shown by the host as raw text. Unknown types are skipped on both
sides, so new commands can be added without breaking the other side.

The format is defined twice and must be kept in sync:
[src/backend/serial_tlv_proto.h](src/backend/serial_tlv_proto.h) and
[server/lora_backend/protocol.py](server/lora_backend/protocol.py).

`pio device monitor` on the backend shows binary frames; use the Python script
to see its logs.

## Custom bootloader and ESP-IDF version

[bootloader_components/main/bootloader_start.c](bootloader_components/main/bootloader_start.c)
is a modified copy of ESP-IDF's stock second-stage bootloader entry point:

- **Source:** `components/bootloader/subproject/main/bootloader_start.c`
- **ESP-IDF version:** **v5.5.3**
  ([upstream file](https://github.com/espressif/esp-idf/blob/v5.5.3/components/bootloader/subproject/main/bootloader_start.c))

Putting it in `bootloader_components/main` replaces the stock bootloader `main`
component. The file calls internal bootloader APIs (`bootloader_utility`,
`bootloader_common`, and so on) that change between IDF releases. The
[CMakeLists.txt](bootloader_components/main/CMakeLists.txt) also links against the
linker scripts of the IDF being built. The project must therefore build with the
same IDF version the file was copied from.

### Version lock

[platformio.ini](platformio.ini) pins the toolchain so the IDF can't change without
anyone noticing:

| Package                         | Pinned version     | Provides              |
|---------------------------------|--------------------|-----------------------|
| `espressif32` (platform)        | `6.13.0`           |                       |
| `framework-espidf`              | `3.50503.0`        | ESP-IDF v5.5.3        |

The project uses pure ESP-IDF (no Arduino).

Do not change these versions on their own. To move to another IDF version:

1. Diff the new IDF's `components/bootloader/subproject/main/bootloader_start.c`
   against the v5.5.3 original.
2. Apply those upstream changes to our copy, keeping our modifications.
3. Update the version in the file's header comment, in this README and in
   `platformio.ini`.
