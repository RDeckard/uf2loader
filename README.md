# UF2 Loader for PicoCalc

**Hold F1 while powering on** with the SD card inserted. Use Up and Down to
select an entry, then press Enter. Power on without holding a key to start the
installed OS, even without the card. **F1** in the menu opens **Help**.
**Esc** returns to the same selection. For a new device, see [Installation](#installation).

| Menu action | What happens when you press Enter |
| --- | --- |
| **Run** | Starts the installed OS. The bracketed row runs it directly. A matching UF2 is checked first. |
| **Review** | Shows what will happen to your data before you install the selected UF2. |
| **Run RAM** | Starts a temporary application. Restart to return to the installed OS. |
| **Check** | Checks a file the menu could not identify from its last block. |

To install an update, select **the UF2 file**. Compare **SD version** on that
row with **Installed** on the bracketed row. **Unknown** means that the
version is unavailable. Replacing a file on the card leaves the installed OS
unchanged until you switch.

| Select the OS file (Pico 2 W simulation) | Review the switch (Pico 2 W simulation) |
| --- | --- |
| ![PicoLua selected in the boot menu](img/boot-menu.png) | ![Review before switching from PicoMite to PicoLua](img/switch-os.png) |

The menu remembers its last visible LCD level on the card. Use **Alt+,**
to dim and **Alt+.** to brighten. With a compatible BIOS you can dim to
zero. **Alt+Space** cycles the keyboard light independently. Restarting
restores a visible display and turns the keyboard light off. If the screen
is dark in the boot menu, the first Enter lights it so you can check your
selection.

For **Run RAM**, use a trusted SDK `no_flash` UF2 built for your board.
The menu checks the image before asking the resident to load it from SD.
Launching it leaves the OS and backups alone. The program itself can still
write to flash and the SD card. To leave a tool that does not restart
itself, finish any writes, then restart the PicoCalc. Hold **F1** during
startup to return to the menu instead of the installed OS.

### Menu language

For French, copy [i18n.fr.txt](translations/i18n.fr.txt) to
`/UF2Loader/i18n.fr.txt` on the SD card. Press **L** in the boot menu.
**L FR** switches to French and **L EN** to English. The menu remembers
your choice on that card. Update the menu and the language file together.
If the file is absent, incomplete or incompatible, the whole menu uses
built-in English and keeps your saved choice. OS names and descriptions
come from the UF2. Menu titles and key names stay in English.

On a first install or a switch to another OS, a [participating OS](PCVOL1.md#optional-language-hint)
can use the menu language until you choose one in that OS. **Run** and
updates of the same OS keep its settings.

## Switching OS

Save your work in the current OS first. Check **Leaving** and **Starting** on
the review screen. **A:** means the OS’s internal storage and **B:** means
the SD card. An OS can use other names. Press Esc to cancel, or wait 30 seconds.

- **Leaving** shows whether the menu can copy the entire internal volume to
  the SD card. The copy starts after confirmation, before installation.
  It includes files already saved to **A:**. Variables in RAM are lost.
  Files on **B:** stay on the card. Use the same card when switching back.
- **Starting** shows whether the selected OS will keep its internal data,
  restore a copy from this card or start with an empty volume. If you expected
  a restore and see an empty volume, cancel and check the card.
- Press **Enter** again to switch. **F2** is required when the current or
  incoming OS has no storage declaration, including some first installs.
  Internal data from an undeclared OS can be overwritten. Export it yourself
  before you leave that OS. A recognized outgoing volume is still saved.

For external UF2 files with address gaps, whole sectors absent from the
file remain intact. Missing pages **inside a written 4 KiB sector are
erased**. Check that the OS supports the bootloader's flash layout before
confirming with **F2**. A valid UF2 alone cannot establish this.

Keep power connected and the card inserted until the restart. The menu
compares the new backup with internal storage and verifies the recovery
record before erasing flash. Older menus, direct USB programming and
picotool writes bypass these checks.

### Interrupted installation

Hold F1 at startup with the **same card**. The menu looks for the exact UF2.
If it is missing or different, put the original build back in the OS folder.
A different build with the same filename cannot resume an installation.
Press Enter to review and use the key shown for **Resume**. Esc or a timeout
leaves the switch unfinished. If verification fails, make a copy of the
whole card before investigating. Keep the entire `UF2Loader/` folder,
including the journal and backups.

## Installation

This fork has two parts. A small bootloader stays in the Pico's flash and
loads a menu from the SD card. Use the files for your board from the same
[build](#compilation).

| Board | Pico bootloader (first install only) | Menu at the SD root | OS folder on the SD |
| --- | --- | --- | --- |
| Pico 1 (RP2040) | `bootloader_pico.uf2` | `BOOT2040.UF2` | `pico1-apps/` |
| Pico 2 W (RP2350) | `bootloader_pico2_w.uf2` | `BOOT2350.UF2` | `pico2-apps/` |

1. Back up your files. For an existing installation of this fork's
   recovery-aware bootloader, **update the menu on the SD card only**.
   On Pico 1 the full bootloader installer overwrites the start of the OS.
2. Use a writable FAT32 card. The bootloader cannot read exFAT. Copy the
   matching menu file to the root, create the OS folder and add at least one
   trusted, board-specific OS UF2. Use the OS publisher's **SD package** for
   automatic backups. Keep the same card with each device and leave room for
   two copies of each internal volume.
3. **First installation only.** Back up the entire Pico flash before
   replacing existing firmware. With the device off, hold BOOTSEL on the Pico
   module while connecting its micro-USB port to a computer. Copy only the
   matching `bootloader_*.uf2` to the USB drive that appears. Wait for the
   transfer to finish and the Pico to restart, then disconnect USB.
4. Insert the prepared card, hold F1 and power on. Follow
   [Switching OS](#switching-os) to install your first OS.

## USB access and BIOS updates

- **Access the SD card from a computer.** Open the menu on battery power
  first, then connect the Pico's micro-USB port. Connecting it before startup
  can power the Pico before the keyboard is ready. Eject the card on the
  computer and disconnect USB before using the menu again.
- **Enter USB BOOTSEL.** Hold F3 at power-on. F1 also falls back to BOOTSEL
  if the menu cannot load. Entering this mode alone leaves flash intact.
  If you wanted the menu, disconnect USB, check the card and root filename,
  then try F1 again.
- **Update the motherboard BIOS.** F4 requires a compatible recovery
  loader on the STM32 controller. Installing UF2 Loader on the Pico does
  not install it. Read the [BIOS guide](https://github.com/RDeckard/PicoCalc/tree/master/Code/picocalc_keyboard)
  before proceeding. Use battery power or the motherboard USB-C supply, disconnect the Pico USB cable and press F4
  in the SD menu to check `UF2Loader/STM32/UPDATE.PCR`. If the file is
  missing, use a computer to copy the compatible update to that exact path
  on the SD card. Compare the current and available versions before
  confirming. F4 alone never installs the update.

## Compilation

Set `PICO_SDK_PATH` to Pico SDK 2.2.0 with TinyUSB. Use GNU Arm 14.2,
CMake, Ninja and picotool 2.2.0. Set `picotool_DIR` to the folder containing
`picotoolConfig.cmake`. From the repository root, choose `pico` or `pico2_w`.

~~~sh
board=pico
cmake -S . -B "build-$board" -G Ninja -DPICO_BOARD="$board" -Dpicotool_DIR="$picotool_DIR"
cmake --build "build-$board" --target ui stage3
~~~

Both targets write to `output/` next to the build directory. Use the menu
file (`BOOT2040.uf2` or `BOOT2350.uf2`) and bootloader listed in
[Installation](#installation). Run `sh tests/run.sh` with a host C compiler
to test the menu controls for both boards.

For OS developers, the [integration guide](PCVOL1.md) covers flash limits,
automatic backups and requesting the menu from a running OS.

## Credits

This fork extends [pelrun/uf2loader](https://github.com/pelrun/uf2loader) for PicoCalc.

- [adwuard](https://github.com/adwuard/Picocalc_SD_Boot): Special thanks for the Picocalc SD Boot application that UF2 Loader is heavily based on.
- [Hiroyuki Oyama](https://github.com/oyama/pico-sdcard-boot): Special thanks for the bootloader that SD-Boot is based on.
- [muzkr](https://github.com/muzkr/hachi/): Special thanks for the boot2/high-mem code
- [cuu](https://github.com/clockworkpi/PicoCalc): Various UI improvements taken from their SD Boot fork
- [nipo](https://github.com/nipo/picore): Pico Binary Information parser library
- [ChaN](https://elm-chan.org/): FatFs and Petit FatFs libraries.

## Read More
- Forum Page and Discussion: [Clockwork Pi Forum](https://forum.clockworkpi.com/t/uf2-loader-release/18479)
