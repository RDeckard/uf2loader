# Declaring storage in a PicoCalc UF2

Choose a UUID once for your application. Keep it across compatible releases, even when changing the filename. Reserve a sector-aligned contiguous interval for persistent bytes. The OS owns the contents. A program with no private storage can declare that explicitly.

Add this step to the release build. The command uses only the Python standard library. The example uses the application mapping of a Pico 1 with 2 MiB of flash.

~~~sh
python3 declare.py build/app.uf2 MyApp.uf2 --model 1 \
  --id c89edaca-84a4-4c15-96c3-10cd25200dd1 --name MyApp --description Studio --release 1.0 \
  --volume 0x100000 0x1fc000 1
~~~

Publish the resulting **one UF2**. For an app with no storage, use --no-volume in place of --volume. Generate your own UUID. The last number is the data format. With a matching UUID the menu requires the same format and exact bounds. If they change, supply a migration or a separate UUID with explicit user instructions. Never reuse another project's UUID. Use the OS name for `--name` and its full build identifier for `--release` (up to 19 characters). The optional `--description` is the middle column of the menu (up to 11 characters). Pick a concise purpose or language. The highlighted row shows the release from the selected SD file or from the installed OS. None of these display fields owns the volume.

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

The menu validates the descriptor, code, target and storage bounds. Copies are kept by UUID under UF2Loader, tied to the device and SD. A bad descriptor or expected backup stops the switch. A declaration gives no proof of authorship. Only install UF2 files from sources you trust. No-volume apps agree to leave other data alone. There is no hardware isolation between applications.

Install a matching SD menu before using new declarations. Use a single UF2 per OS. No catalog or importer is needed. An installation without a declaration has no automatic backup. Save any data you want to keep before leaving it.

## Switching and resuming

Hold F1 at startup with the SD inserted. **Run** starts the installed OS. For a UF2 marked **Review**, press Enter to inspect the proposed switch. The menu copies the entire declared internal volume of the outgoing OS to the SD. The empty volume, if shown, belongs to the incoming OS. Cancel with Esc if you expected a restore. The offer expires after 30 seconds. An external OS without a declaration may lose its internal data on the next switch. Transitions involving one need a separate press of F2.

If interrupted, return with the same SD. The menu selects the exact UF2 after checking its contents. Press Enter to review and use the indicated key to resume. Esc or a timeout returns to the menu and leaves the switch unfinished. If the file is missing or has changed, put the original build back in the applications folder on the card. A different build with the same name cannot resume a partial installation.
