# Declaring storage in a PicoCalc UF2

Choose a UUID once for your application. Keep it across compatible releases, even when changing the filename. Reserve a sector-aligned contiguous interval for persistent bytes. The OS owns the contents. A program with no private storage can declare that explicitly.

Leave room for a 256-byte declaration page between the page-padded executable and the volume. Add this step to the release build from the UF2 Loader repository root, choosing an unused output path. The command uses only the Python standard library. The example uses the application mapping of a Pico 1 with 2 MiB of flash.

~~~sh
python3 declare.py build/app.uf2 MyApp.uf2 --model 1 \
  --id c89edaca-84a4-4c15-96c3-10cd25200dd1 --name MyApp --description Studio --release 1.0 \
  --volume 0x100000 0x1fc000 1
~~~

Publish the resulting **one UF2**. For an app with no storage, use `--no-volume` in place of `--volume`. Generate your own UUID. The last number is the data format. With a matching UUID the menu requires the same format and exact bounds. If they change, supply a migration or a separate UUID with explicit user instructions. Never reuse another project's UUID. Use the OS name for `--name` (up to 23 characters) and its full build identifier for `--release` (up to 19 characters). The optional `--description` is the middle column of the menu (up to 11 characters). Pick a concise purpose or language. The highlighted row shows the release from the selected SD file or from the installed OS. None of these display fields owns the volume.

## Flash limits

| Board | `--model` | Application mapping | Exclusive end offset |
| --- | --- | --- | --- |
| Pico 1 (2 MiB) | `1` | Flash starts at `0x10000000`, top 16 KiB reserved | `0x1fc000` |
| Pico 2 W (4 MiB) | `2` | App partition starts 8 KiB into flash, mapped at `0x10000000` | `0x3fe000` |

On Pico 1, check for `0xe98cc638` at `XIP_BASE + 0x110`. If present,
the word at `XIP_BASE + 0x114` holds the **exclusive address** of the
application limit. Subtract `XIP_BASE` to get its size in bytes. Enforce
the limit in the application, including when formatting storage. RP2040
cannot write-protect the reserved sectors.

On Pico 2 W, query the App partition as in
[`bl_app_partition_get_info()`](common/bootloader/proginfo.c).
Use `rom_flash_op` with runtime addresses for partition-aware writes.
Raw `flash_range_erase` and `flash_range_program` calls bypass the
partition table. See [the menu's flash operations](ui/swap_port.c).

## Returning to the SD menu

Check that the compatible bootloader and the correct root menu file are
present. Save pending changes and sync storage first. If any step fails,
keep the OS running. With the [bootloader helper](common/bootloader/proginfo.c)
linked, these calls request the menu on the next watchdog reset.

~~~c
#include "proginfo.h"
#include "hardware/watchdog.h"

void open_sd_menu(void)
{
    bl_stage3_command(BOOT_SD, 0);
    watchdog_reboot(0, 0, 0);
    for (;;) {}
}
~~~

The first call only sets a one-shot request. Leave the SD inserted through
the restart. The next normal power-on starts the installed OS. Opening
the menu does not save the volume. The backup happens when the user
confirms a switch.

## Optional language hint

If your OS accepts a default language, add `--boot-language` when declaring
its volume. The packager writes the seven ASCII bytes `PCLANG1` and a NUL
at offsets 288–295 of the final 512-byte UF2 block, outside the payload.
This leaves the flash layout unchanged. Older menus can ignore the hint.

After successfully initializing or restoring a volume, the menu sets
watchdog scratch word 2 to `0x4c31656e` (English) or `0x4c316672` (French),
then word 1 to `0x50434c31` before restarting. No hint is sent when
keeping an existing volume, running the installed OS or cancelling.

At startup, before reusing those registers, check word 1. Only when it
matches, read word 2 and clear both words, leaving word 0 alone. Ignore
unknown values. Keep an explicit user choice separate from an inherited
default so it survives a round trip through another OS.

## Wire format

An unsigned, dense application UF2 ends with one additional 256-byte payload immediately after the page-padded executable. Number that block in the same family, increment its family's numBlocks throughout, and leave the RP2350 E10 work-around block intact. Offsets below are in that final payload. Integers are unsigned 32-bit little endian. CRC is the usual zlib CRC32, initially zero.

| Offset | Value |
|---|---|
| 0 | Eight bytes PCVOL1 followed by CR LF |
| 8 | Model 1 for Pico 1 or 2 for Pico 2 W |
| 12, 16 | Length of page-padded executable without declaration, CRC32 of those bytes |
| 20, 24, 28 | Start, exclusive end, nonzero storage format. Three zeros mean no storage |
| 32 | 16 opaque UUID bytes in network order |
| 48, 72 | OS name (24 bytes) and release (20 bytes), printable ASCII, NUL-terminated and zero-padded |
| 92 | Optional description (12 bytes), same encoding or all zeros |
| 104 | 12 zero bytes |
| 116 | Eight bytes ENDVOL1! |
| 124 | CRC32 over bytes 0 through 123 |
| 128 | 128 bytes of FF reserved for the installed machine and transaction binding |

On Pico 1, treat the first 256 bytes and offsets 0x110 through 0x12b as zero for the code CRC. The resident owns those fields. Offsets are relative to the application, including on RP2350. The interval must start after the entire image including its declaration, be aligned to 4096 at both ends and end at or before 0x1fc000 or 0x3fe000 respectively. The helper accepts the standard ARM builds used here. Signed, sparse, multi-partition and encrypted images are outside its scope.

The menu validates the descriptor, code, target and storage bounds. Copies are kept by UUID under UF2Loader, tied to the device and SD. The menu stops if a declaration is invalid or an expected backup is missing or damaged. A declaration gives no proof of authorship. Only install UF2 files from sources you trust. No-volume apps agree to leave other data alone. There is no hardware isolation between applications.

Install a matching SD menu before using new declarations. Use a single UF2 per OS. No catalog or importer is needed. See [switching and recovery](README.md#switching-os) for the user workflow.
