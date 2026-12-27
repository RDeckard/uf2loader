/**
 * PicoCalc UF2 Firmware Loader
 *
 * Originally by : Hsuan Han Lai
 * Email: hsuan.han.lai@gmail.com
 * Website: https://hsuanhanlai.com
 * Year: 2025
 *
 *
 * This project is a bootloader for the PicoCalc device, designed to load and execute
 * firmware applications from an SD card.
 *
 */

#include <pico.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#include "hardware/gpio.h"
#include "debug.h"
#include "i2ckbd.h"
#include "lcdspi.h"
#include <hardware/flash.h>
#include <hardware/watchdog.h>
#include "pico/bootrom.h"
#include "config.h"

#include "ff.h"

#if ENABLE_USB
#include "usb_msc.h"
#include "tusb.h"
#endif

#include "text_directory_ui.h"
#include "key_event.h"

#include "proginfo.h"
#include "lighting.h"
#include "swap.h"
#include "language.h"
#include "handoff.h"
#include "sdmmc.h"
#include "controller/update.h"
#include "ui.h"

FATFS fat;

#define DEBOUNCE_LIMIT 25

// SD card guaranteed present on initial startup
volatile bool sd_insert_state = true;

bool sd_card_inserted(void)
{
  static uint32_t debounce = 0;

  bool new_state = gpio_get(SD_DET_PIN);

  if (!new_state)
  {
    debounce = 0;
    sd_insert_state = false;
  }
  else if (!sd_insert_state && new_state)
  {
    // FIXME: should just use system time instead of a loop count
    if (debounce >= DEBOUNCE_LIMIT)
    {
      sd_insert_state = true;
    }
    else
    {
      debounce++;
    }
  }

  return sd_insert_state;
}

void fs_deinit(void) { f_unmount("/"); }

bool fs_init(void)
{
  DEBUG_PRINT("fs init SD\n");
  FRESULT res = f_mount(&fat, "/", 1);
  if (res != FR_OK)
  {
    DEBUG_PRINT("mount err: %s\n", res);
    fs_deinit();
    return false;
  }

  return true;
}

void reboot(void) {
#if ENABLE_USB
  usb_msc_init();
#endif
  fs_deinit();

  watchdog_reboot(0, 0, 0);
}

static void sd_changed(uint gpio, uint32_t events)
{
  (void)gpio;
  (void)events;
  MMC_removed();
  sd_insert_state=false;
}

void load_firmware_by_path(const char *path)
{
  tud_task();
  if (usb_msc_is_mounted() || tud_mounted()) {
    text_directory_ui_set_status("Disconnect USB storage first");
    return;
  }
  if (!os_online()) {
    text_directory_ui_set_status("Insert SD card");
    return;
  }
  usb_msc_stop();
  const char *error=os_switch(path);
  if (!error) {
    if (os_ram_path()) bl_stage3_command(BOOT_RAM, (uintptr_t)os_ram_path());
    else if (os_language_handoff()) language_send(language_french());
    reboot();
    return;
  }
  /* Reading the resume hint may reuse the switcher's message buffer. */
  char result[35];
  strlcpy(result,error,sizeof result);
  bool same_card=os_online();
  /* Reinitialize after FAT errors. Never flush a stale window to another SD. */
  fs_deinit();
  if (sd_card_inserted() && fs_init() && sd_card_inserted()) {
    text_directory_ui_init(same_card ? path : NULL);
    text_directory_ui_switch_result(result);
  } else sd_insert_state=false;
  tud_connect();
}

void final_selection_callback(const char *path)
{
  if (!path) {
    if (os_bootable()) reboot();
    else text_directory_ui_set_status("Select a UF2 and press Enter");
    return;
  }
  load_firmware_by_path(path);
}

int main()
{
  /* F1 can intercept the first boot after a switch. Don't forward that
   * one-shot request to a later Run, or to a different OS. */
  language_discard();
  stdio_init_all();

  uart_init(uart0, 115200);
  uart_set_format(uart0, 8, 1, UART_PARITY_NONE);  // 8-N-1
  uart_set_fifo_enabled(uart0, false);

  // Initialize SD card detection pin
  gpio_init(SD_DET_PIN);
  gpio_set_dir(SD_DET_PIN, GPIO_IN);
  gpio_pull_up(SD_DET_PIN);  // Enable pull-up resistor
  gpio_set_inover(SD_DET_PIN, GPIO_OVERRIDE_INVERT);
  gpio_set_irq_enabled_with_callback(SD_DET_PIN, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL,
                                     true, sd_changed);

#if PICO_RP2350
  {
    // The aligned ROM scratch area alone would fill the whole CPU stack.
    static uint8_t __attribute__((aligned(4))) workarea[4 * 1024];
    uintptr_t app_start_offset = 0;
    uint32_t app_size = 0;

    if (!bl_app_partition_get_info(workarea, sizeof(workarea), &app_start_offset, &app_size))
    {
      // FIXME: this should be an explicit infinite loop...
      return false;
    }
    // After this 0x10000000 should be remapped to the start of the app partition
    if (app_start_offset!=8192 || app_size!=APP_END) reset_usb_boot(0,0);
    bl_remap_flash(app_start_offset, app_size);
  }
#endif

  lcd_init();

  // Initialize filesystem
  if (!fs_init())
  {
    text_directory_ui_set_status("Failed to mount SD card!");
    DEBUG_PRINT("Failed to mount SD card\n");
    sleep_ms(2000);
    reboot();
  }

#if ENABLE_USB
  usb_msc_init();
#endif

  keypad_init();
  controller_cancel_registration();
  lighting_start(true);
  text_directory_ui_init(NULL);
  text_directory_ui_set_final_callback(final_selection_callback);

  while (keypad_get_key() > 0)
  {
    // drain the keypad input buffer
  }

  text_directory_ui_update_title();
#if ENABLE_STM32_UPDATE
  text_directory_ui_check_controller();
#endif
  while (true)
  {
    text_directory_ui_run();
  }
}
