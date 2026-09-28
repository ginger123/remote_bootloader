idf_component_register(SRCS "bootloader_start.c"
                    INCLUDE_DIRS "."
                    REQUIRES bootloader bootloader_support nv_state)

# Use the linker scripts of the actual bootloader
idf_build_get_property(scripts BOOTLOADER_LINKER_SCRIPT)
target_linker_script(${COMPONENT_LIB} INTERFACE "${scripts}")

target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bootloader_hooks_include")
