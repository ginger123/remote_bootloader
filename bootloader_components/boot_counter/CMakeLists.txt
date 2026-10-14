idf_component_register(SRCS "boot_counter.c"
                    INCLUDE_DIRS "include"
                    PRIV_REQUIRES bootloader_support esp_partition log)
