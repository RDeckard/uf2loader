# UF2 Loader

`UF2 Loader` is a custom bootloader for the RP2040 and RP2350 on the PicoCalc. With UF2 Loader installed, applications can be loaded directly from the SD card at will without needing to plug into a PC.

<div align="center">
    <img src="img/uf2loader.jpg" alt="UF2 Loader" width="80%">
</div>

## Features

* On Pico 1 and Pico 2 W, an OS can declare its internal storage in the UF2. The SD menu saves that volume before a switch and verifies the copy before erasing flash.
* Other compatible UF2 applications can be installed from the same menu with a data-loss warning.
* F4 on the menu updates the BIOS on machines with the compatible recovery loader.
* USB Mass Storage support for accessing the SD card from a PC.

## Compilation
Set PICO_SDK_PATH to Pico SDK 2.2.0 with TinyUSB. Use GNU Arm 14.2,
CMake, Ninja and picotool 2.2.0. Choose pico or pico2_w. Build in a
separate directory for each board.

    cmake -S . -B build-pico -G Ninja -DPICO_BOARD=pico
    cmake --build build-pico --target ui stage3

The output directory contains the SD menu and resident as separate files.
Use the menu file in the table below to update the SD.

## Installation

For a machine with this fork’s recovery-aware resident, updating the menu only requires the matching SD file. Back up the entire flash before a first installation of the resident. Save important files before switching from an undeclared OS. Use the files from **one** matching build on each machine.

| Board | Root menu | OS directory |
| --- | --- | --- |
| Pico 1 | `BOOT2040.UF2` | `pico1-apps` |
| Pico 2 W | `BOOT2350.UF2` | `pico2-apps` |

Copy a compatible UF2 into the OS directory. You can rename it or replace it with a newer release. Use the same SD with each Pico and allow space for two copies of each volume.

# Usage

An OS can request the menu once with bl_stage3_command(BOOT_SD, 0). Save and sync storage before requesting the restart. Leave the matching card inserted. A normal restart then boots the installed OS.

Power on normally, with or without the SD, to start the installed OS. Hold F1 at power-on with the SD inserted for the menu. Use Up and Down to choose an entry. **Installed** shows the version running from flash. **SD version** shows the build in the selected file. **Unknown** means the version could not be determined. **Run** starts the current OS. The bracketed entry does this directly. A UF2 with the same declaration is checked first.

When the menu shows **Review**, press Enter to inspect a switch. Check both names. The entire declared internal volume of the outgoing OS is copied to the SD. Only data already written to that volume can travel with it. An empty volume belongs to the incoming OS. Press Esc if that is unexpected. Otherwise press Enter again to switch. After 30 seconds the menu returns without starting the switch.

If the current or incoming OS has no declaration, the warning requires **F2**. A recognized outgoing volume is still saved. Copy data from an undeclared OS yourself before leaving it. A switch may overwrite internal storage.

Keep power and the SD connected until the restart. **Check copy** compares the new SD copy with internal storage. **Check resume** checks the saved volume against the switch record before the first erase. A restore also checks the incoming copy again after confirmation.

If interrupted, return with the same card. The menu selects the matching UF2 after verifying its contents. Press Enter to review and use the indicated key to resume. Esc or a timeout leaves the switch unfinished. If the file is missing or different, put the original build back. Keep the entire `UF2Loader` folder with its journal and backups. If verification fails, preserve a copy of the SD before investigating.

Only this SD menu protects internal data during a switch. Older menus, direct USB programming and Picotool bypass the backup. Hold F3 for BOOTSEL. F1 without a readable SD menu also enters BOOTSEL. Entering this mode alone does not erase the flash.

F4 checks `UF2Loader/STM32/UPDATE.PCR` and asks for confirmation before updating the BIOS that controls the keyboard and power. Disconnect USB data first.

To use the USB Mass Storage mode, connect the PC to the pico's micro-usb port *after* the UI has been entered. Eject or unplug the usb cable to resume using the menu.
If the Pico is connected to the PC before turning on PicoCalc, the Pico will power up before the keyboard is available and things will get confused. Unplug and power-cycle the PicoCalc, enter the menu, then connect USB.

## Technical Implementation Notes
On the RP2040, the top 16k of flash is occupied and must not be overwritten by the application. 8k is for the bootloader, and 8k is used by the bluetooth stack on the W.

As the RP2040 does not have a mechanism for write protecting flash regions, the application has to manually avoid flashing this area, and so the bootloader stores some information in the application vector table for use by the developer to know how much free flash space is available in place of the `PICO_FLASH_SIZE_BYTES` macro.

If the magic number (`0xe98cc638`) is present at `XIP_BASE+0x110`, then the word at `XIP_BASE+0x114` is the size of the safe flash area. For automatic backup, reserve one extra 256-byte page immediately after the executable and before the volume. See [the declaration format](PCVOL1.md).

On the RP2350, a flash partition is used, and the application can't directly overwrite (or even see) the bootloader in the normal case (please use RP2350's `rom_flash_op` instead of the old `flash_range_erase/flash_range_program` apis, which do not care about the partition table.) The application can get the size of the partition via the bootrom API. (see `bl_app_partition_get_info()` in proginfo.c for an implementation.)

## Credits
- [adwuard](https://github.com/adwuard/Picocalc_SD_Boot): Special thanks for the Picocalc SD Boot application that UF2 Loader is heavily based on.
- [Hiroyuki Oyama](https://github.com/oyama/pico-sdcard-boot): Special thanks for the bootloader that SD-Boot is based on.
- [muzkr](https://github.com/muzkr/hachi/): Special thanks for the boot2/high-mem code
- [cuu](https://github.com/clockworkpi/PicoCalc): Various UI improvements taken from their SD Boot fork
- [nipo](https://github.com/nipo/picore): Pico Binary Information parser library
- [ChaN](https://elm-chan.org/): because everyone uses their FatFS and Petit FatFS libraries. E. v. e. r. y. o. n. e.

## Read More
- Forum Page and Discussion: [Clockwork Pi Forum](https://forum.clockworkpi.com/t/uf2-loader-release/18479)
