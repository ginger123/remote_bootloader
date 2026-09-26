# remote_bootloader

## Custom bootloader and ESP-IDF version

[bootloader_components/main/bootloader_start.c](bootloader_components/main/bootloader_start.c)
is a modified copy of ESP-IDF's stock second-stage bootloader entry point:

- **Source:** `components/bootloader/subproject/main/bootloader_start.c`
- **ESP-IDF version:** **v4.4.7**
  ([upstream file](https://github.com/espressif/esp-idf/blob/v4.4.7/components/bootloader/subproject/main/bootloader_start.c))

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
| `espressif32` (platform)        | `6.12.0`           |                       |
| `framework-espidf`              | `3.40407.240606`   | ESP-IDF v4.4.7        |
| `framework-arduinoespressif32`  | `3.20017.241212`   | Arduino-ESP32 v2.0.17 |

Do not change these versions on their own. To move to another IDF version:

1. Diff the new IDF's `components/bootloader/subproject/main/bootloader_start.c`
   against the v4.4.7 original.
2. Apply those upstream changes to our copy, keeping our modifications.
3. Update the version in the file's header comment, in this README and in
   `platformio.ini`.
