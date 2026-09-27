# Pre script for envs that have no program of their own (flash_all).
# The "nobuild" target makes the platform skip BuildProgram(), so no ESP-IDF
# project is configured or compiled for this env; $BUILD_DIR/firmware.bin is then
# a plain path, which flash_slots.py gives a builder.
from SCons.Script import COMMAND_LINE_TARGETS

Import("env")

if "nobuild" not in COMMAND_LINE_TARGETS:
    COMMAND_LINE_TARGETS.insert(0, "nobuild")
