// Storage format of the boot counter in the log_append partition (one flash sector).
// Shared by the bootloader ADT (boot_counter.h, read/write) and the ota_part BootCounter class
// (read only).
//
// The sector is an append-only log, so it is erased once per BOOT_COUNTER_CAPACITY boots:
//   [0, BOOT_COUNTER_CAPACITY)  one slot per boot: BOOT_COUNTER_MARK once counted,
//                               BOOT_COUNTER_ERASED while free. The count is the length of the
//                               leading run of BOOT_COUNTER_MARK.
//   BOOT_COUNTER_MAGIC_OFFSET   BOOT_COUNTER_MAGIC once the sector is initialized.
#pragma once

#define BOOT_COUNTER_PARTITION         "log_append"
#define BOOT_COUNTER_PARTITION_SUBTYPE 0x40 // custom data subtype, see partitions.csv
#define BOOT_COUNTER_SECTOR_SIZE       4096

// Doubles as the format version: a sector with another last byte is erased and initialized anew.
#define BOOT_COUNTER_MAGIC  0xFE
#define BOOT_COUNTER_MARK   0x01
#define BOOT_COUNTER_ERASED 0xFF

#define BOOT_COUNTER_MAGIC_OFFSET (BOOT_COUNTER_SECTOR_SIZE - 1)
// Number of slots, and so the highest count before the sector wraps around.
#define BOOT_COUNTER_CAPACITY     BOOT_COUNTER_MAGIC_OFFSET
