#!/bin/sh
# Run against the unpacked sources or the menu archive shipped with the kit.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/picocalc-ui.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp"/pico "$tmp"/hardware/structs
for header in pico tusb pico/stdio pico/stdlib pico/time pico/platform pico/bootrom \
    pico/multicore hardware/watchdog hardware/structs/watchdog hardware/spi hardware/gpio hardware/i2c \
    hardware/flash hardware/sync hardware/structs/io_qspi hardware/structs/ssi \
    binary_info_reader; do
    : > "$tmp/$header.h"
done
menu=..
if [ ! -f "$menu/ui/swap.c" ]; then
    menu=$tmp/menu
    mkdir "$menu"
    tar xf ../loader/source/menu.tar.gz -C "$menu"
fi
ui=$menu/ui
for rp2040 in 1 0; do
    set -- -std=gnu11 -O1 -g -Wall -Werror -ffunction-sections -fdata-sections \
        -DPICO_RP2040=$rp2040 -DPICO_RP2350=$((1-rp2040)) -DENABLE_USB=1 \
        -DENABLE_STM32_UPDATE=1 -include host.h -I"$tmp" -I"$ui" \
        -I"$ui/lib/sdmmc" -I"$ui/lib/fatfs" -I"$ui/lib/usb_msc" \
        -I"$menu/common/lcdspi" -I"$menu/common/bootloader" -I"$menu/common/i2ckbd"
    ${CC:-cc} ${CFLAGS:-} "$@" -Dmain=menu_main -c "$ui/main.c" -o "$tmp/main.o"
    ${CC:-cc} ${CFLAGS:-} "$@" -Wl,--gc-sections "$tmp/main.o" "$ui/language.c" "$ui/lighting.c" "$ui/swap_port.c" \
        "$ui/text_directory_ui.c" "$ui/controller/update.c" "$ui/key_event.c" \
        "$menu/common/i2ckbd/i2ckbd.c" test.c -o "$tmp/check"
    "$tmp/check"
    ${CC:-cc} ${CFLAGS:-} "$@" -Wl,--gc-sections images.c -o "$tmp/images"
    "$tmp/images"
done
