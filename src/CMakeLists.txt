# APP_ROLE selects which program to build (set per env in platformio.ini via
# board_build.cmake_extra_args). Each program lives in its own src/<APP_ROLE>/ dir.
if(NOT DEFINED APP_ROLE)
    set(APP_ROLE main_app)
endif()

FILE(GLOB_RECURSE app_sources ${CMAKE_CURRENT_LIST_DIR}/${APP_ROLE}/*.*)

set(app_include_dirs ${APP_ROLE})
set(app_requires "")
if(APP_ROLE STREQUAL "ota_part")
    # NvState writes nvs_ota; its key format is shared with the bootloader's nv_state component.
    list(APPEND app_include_dirs ${CMAKE_CURRENT_LIST_DIR}/../bootloader_components/nv_state/include)
    # BootCounter reads log_append; its format is shared with the bootloader's boot_counter component.
    list(APPEND app_include_dirs ${CMAKE_CURRENT_LIST_DIR}/../bootloader_components/boot_counter/include)
    # OtaUpdate writes the image to the main_app partition and checks its SHA256.
    list(APPEND app_requires nvs_flash esp_partition mbedtls)
    # Battery reads the battery voltage via ADC1, its divider switched by a GPIO.
    list(APPEND app_requires esp_adc esp_driver_gpio)
    # lib/oled_display shows the download progress on the SSD1306.
    list(APPEND app_requires esp_lcd esp_driver_i2c)
elseif(APP_ROLE STREQUAL "main_app")
    # Heartbeat LED.
    list(APPEND app_requires esp_driver_gpio)
    # lib/oled_display shows the version and the uptime counter.
    list(APPEND app_requires esp_lcd esp_driver_i2c)
elseif(APP_ROLE STREQUAL "backend")
    # SerialTlv talks to the host over the console UART.
    list(APPEND app_requires esp_driver_uart)
endif()

idf_component_register(SRCS ${app_sources}
                       INCLUDE_DIRS ${app_include_dirs}
                       REQUIRES ${app_requires})
