# env:backend runs on its own board and must get the stock bootloader.
# PlatformIO configures this bootloader subproject directly with fixed arguments,
# so IDF's BOOTLOADER_IGNORE_EXTRA_COMPONENT can't be set from the app project;
# the only per-env input visible here is the sdkconfig path (sdkconfig.<env>).

# TODO: find a better way to match than sdkconfig.backend, for example via an app_role
if(SDKCONFIG MATCHES "sdkconfig\.backend$")
    idf_build_get_property(idf_path IDF_PATH)
    set(stock_main_dir "${idf_path}/components/bootloader/subproject/main")
    idf_component_register(SRCS "${stock_main_dir}/bootloader_start.c"
                        INCLUDE_DIRS "${stock_main_dir}"
                        REQUIRES bootloader bootloader_support)
else()
    idf_component_register(SRCS "bootloader_start.c"
                        INCLUDE_DIRS "."
                        REQUIRES bootloader bootloader_support nv_state boot_counter)
endif()

# Use the linker scripts of the actual bootloader
idf_build_get_property(scripts BOOTLOADER_LINKER_SCRIPT)
target_linker_script(${COMPONENT_LIB} INTERFACE "${scripts}")

target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bootloader_hooks_include")
