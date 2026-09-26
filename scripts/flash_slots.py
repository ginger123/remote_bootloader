# Flash each app to its own partition, and flash every app in one esptool call
# from a combined env (so the board's BOOT button only has to be pressed once).
#
# App env:       board_build.app_partition_name = <partition>
#                    Upload writes firmware.bin at that partition's offset in the
#                    partition table. The env also writes $BUILD_DIR/flash_images.json
#                    listing everything its upload flashes.
# Combined env:  custom_flash_envs = <env> ...
#                    Has no program of its own (see skip_own_build.py). Building it
#                    builds the listed envs and merges their flash_images.json;
#                    uploading it flashes the merged image list.
#
# Note that the manifest json files are an internal mechanism
import csv
import filecmp
import json
import subprocess
import sys
from pathlib import Path

from SCons.Script import AlwaysBuild, Default

Import("env")

MANIFEST = "flash_images.json"


def fail(msg):
    sys.stderr.write(f"Error: {msg}\n")
    env.Exit(1)


def partition_offset(csv_path, name):
    with open(csv_path, newline="") as fp:
        for row in csv.reader(fp, skipinitialspace=True):
            row = [cell.strip() for cell in row]
            if not row or row[0].startswith("#"):
                continue
            if row[0] == name:
                if len(row) < 4 or not row[3]:
                    fail(f"partition '{name}' in {csv_path} needs an explicit offset")
                return row[3]
    fail(f"partition '{name}' not found in {csv_path}")


def setup_app_env(partition):
    """Point this env's upload at its own partition and record what it flashes.

    Runs when the build scripts load, before anything is compiled; env.subst()
    expands SCons variables such as $BUILD_DIR into real paths.
    Note that this function doesn't have any functionality other than making the manifest
    to support setup_combined_env
    """
    # The platform's upload command writes firmware.bin at $ESP32_APP_OFFSET, which
    # the ESP-IDF builder sets to the default boot partition (ota_0) for every env.
    offset = partition_offset(env.subst("$PARTITIONS_TABLE_CSV"), partition)
    env.Replace(ESP32_APP_OFFSET=offset)

    # FLASH_EXTRA_IMAGES is the platform's list of (offset, path) images uploaded
    # alongside the app: bootloader, partition table, otadata.
    build_dir = Path(env.subst("$BUILD_DIR"))
    build_dir.mkdir(parents=True, exist_ok=True)
    manifest = {
        "shared": [[f"{int(str(o), 0):#x}", env.subst(p)]
                   for o, p in env.get("FLASH_EXTRA_IMAGES", [])],
        "app": [offset, str(build_dir / env.subst("${PROGNAME}.bin"))],
        # What the shared images are built from, to check that all envs agree.
        "sdkconfig": str(build_dir / "config" / "sdkconfig.json"),
        "partitions": env.subst("$PARTITIONS_TABLE_CSV"),
    }
    (build_dir / MANIFEST).write_text(json.dumps(manifest, indent=2))


def shared_images_match(manifests):
    """Check that all envs' shared images (bootloader, partition table, otadata) are equivalent.

    A board has one of each. The envs' copies aren't byte-identical (the bootloader
    embeds its compile time), so compare what they're built from instead.
    manifests is a list of (env name, flash_images.json contents).
    """
    first_env, first = manifests[0]
    for flash_env, manifest in manifests[1:]:
        if (not filecmp.cmp(manifest["sdkconfig"], first["sdkconfig"], shallow=False)
                or manifest["partitions"] != first["partitions"]
                or [o for o, _ in manifest["shared"]] != [o for o, _ in first["shared"]]):
            sys.stderr.write(
                f"Error: {first_env} and {flash_env} must share one bootloader and "
                "partition table, but their sdkconfig or partition table differ.\n")
            return False
    return True


def setup_combined_env(flash_envs):
    """Make this env's build build all flash_envs, and its upload flash all of them.

    skip_own_build.py leaves $BUILD_DIR/firmware.bin as a bare path with no rule
    to make it. The platform's "upload" target still depends on that file, so we
    attach build_all as its builder: build -> build_all, upload -> build_all then
    UPLOADCMD.
    """
    project_dir = env.subst("$PROJECT_DIR")
    build_root = Path(env.subst("$PROJECT_BUILD_DIR"))
    manifest_path = Path(env.subst("$BUILD_DIR")) / MANIFEST

    # SCons action: returning non-zero fails the build.
    def build_all(target, source, env):
        # Each env is a separate ESP-IDF project with its own sdkconfig, and
        # PlatformIO has no cross-env dependencies, so build them via pio itself.
        for flash_env in flash_envs:
            print(f"Building {flash_env}")
            cmd = [env.subst("$PYTHONEXE"), "-m", "platformio", "run",
                   "-e", flash_env, "-d", project_dir]
            if subprocess.call(cmd) != 0:
                return 1

        manifests = [(flash_env, json.loads((build_root / flash_env / MANIFEST).read_text()))
                     for flash_env in flash_envs]

        if not shared_images_match(manifests):
            return 1

        # Shared images are equivalent across envs, so take the first env's.
        first = manifests[0][1]
        images = {int(o, 0): p for o, p in first["shared"]}
        for flash_env, manifest in manifests:
            offset, path = manifest["app"]
            if int(offset, 0) in images:
                sys.stderr.write(f"Error: {flash_env}'s app offset {offset} is already "
                                 "flashed by another image.\n")
                return 1
            images[int(offset, 0)] = path

        merged = [[f"{key:#x}", images[key]] for key in sorted(images)]
        manifest_path.write_text(json.dumps(merged, indent=2))
        # firmware.bin is only a stamp: the upload target depends on it.
        Path(str(target[0])).touch()
        return 0

    def flash_images(env):
        # Expanded when the upload command runs, after build_all wrote the list.
        if not manifest_path.is_file():
            return ""
        return " ".join(f'{o} "{p}"' for o, p in json.loads(manifest_path.read_text()))

    # AlwaysBuild: SCons can't see the other envs' sources, so never skip build_all.
    # The path is an SCons string ($-variables are expanded by SCons), not a Path.
    firmware = env.Command("$BUILD_DIR/${PROGNAME}.bin", [],
                           env.VerboseAction(build_all, f"Building {', '.join(flash_envs)}"))
    AlwaysBuild(firmware)
    # The platform's defaults include the size of a program this env doesn't have.
    Default(None)
    Default(firmware)

    # Same esptool call the platform builds (port, baud, flash mode are in
    # $UPLOADERFLAGS), but with the merged image list instead of one app.
    # ${FLASH_ALL_IMAGES(__env__)} tells SCons to call flash_images() while expanding.
    env.Replace(
        FLASH_ALL_IMAGES=flash_images,
        UPLOADCMD='"$PYTHONEXE" "$UPLOADER" $UPLOADERFLAGS ${FLASH_ALL_IMAGES(__env__)}',
    )


flash_envs = env.GetProjectOption("custom_flash_envs", "").split()
app_partition = env.BoardConfig().get("build.app_partition_name", "")

if flash_envs:
    setup_combined_env(flash_envs)
elif app_partition:
    setup_app_env(app_partition)
