#include <pico.h>
#include <pico/time.h>
#include <pico/bootrom.h>
#include <boot/picobin.h>
#include <hardware/flash.h>

#include "i2ckbd.h"
#include "proginfo.h"

#include "pff.h"
#include "uf2.h"

#include "debug.h"

void _Noreturn infinite_loop(void)
{
  while (1)
  {
    tight_loop_contents();
  }
}

#if PICO_RP2040

#include "hardware/regs/m0plus.h"

#define LOADER "BOOT2040.UF2"

// This function jumps to the application entry point
// It must update the vector table and stack pointer before jumping
void _Noreturn launch_application_from(uint32_t *app_location)
{
  // https://vanhunteradams.com/Pico/Bootloader/Bootloader.html
  uint32_t *new_vector_table = app_location;
  volatile uint32_t *vtor    = (uint32_t *)(PPB_BASE + M0PLUS_VTOR_OFFSET);
  *vtor                      = (uint32_t)new_vector_table;
  asm volatile(
      "msr msp, %0\n"
      "bx %1\n"
      :
      : "r"(new_vector_table[0]), "r"(new_vector_table[1])
      :);

  infinite_loop();
}

void launch_application(void)
{
  if (bl_proginfo_valid())
  {
#if ENABLE_DEBUG
    stdio_deinit_all();
#endif
    launch_application_from((void *)XIP_BASE + 0x100);
  }
}

void launch_application_from_ram(void)
{
#if ENABLE_DEBUG
  stdio_deinit_all();
#endif
  launch_application_from((void *)(SRAM_BASE + 0x100));
}

#elif PICO_RP2350

#define LOADER "BOOT2350.UF2"

uint8_t __attribute__((aligned(1024))) workarea[4 * 1024];

uintptr_t app_start_offset = 0;
uint32_t app_size          = 0;

void launch_application(void)
{
  stdio_deinit_all();
  rom_chain_image(workarea, sizeof(workarea), (XIP_BASE + app_start_offset), app_size);
}

void launch_application_from_ram(void)
{
  rom_chain_image(workarea, sizeof(workarea), SRAM_BASE, 0x1000);
}

#endif

#define KEY_UP 0xb5
#define KEY_DOWN 0xb6
#define KEY_F1 0x81
#define KEY_F2 0x82
#define KEY_F3 0x83
#define KEY_F4 0x84
#define KEY_F5 0x85
#define KEY_ENTER 0x0A

enum bootmode_e read_bootmode()
{
  // TODO: if keyboard isn't available, return BOOT_UPDATE
  // so we can just do bootsel without having to turn the picocalc on

  init_i2c_kbd();

  int key;
  uint32_t start = time_us_32(); // 0.5s

  while ((uint32_t)(time_us_32() - start) < 500000u)
  {
    key = read_i2c_kbd();
    switch (key)
    {
      case KEY_UP:
      case KEY_F1:
      case KEY_F5:
        return BOOT_SD;
      case KEY_DOWN:
      case KEY_F3:
        return BOOT_UPDATE;
      default:
        break;
    }
  }

  return BOOT_DEFAULT;
}

// Recovery outlives the one-shot F1 event on the controller. Only the
// exact recovery signature can redirect a boot. Unknown BIOSes and a
// missing controller keep the ordinary path. Bound each read separately.
static bool bios_recovery(void)
{
  uint8_t reg=0x10, reply[2];
  if (i2c_write_timeout_us(I2C_KBD_MOD,I2C_KBD_ADDR,&reg,1,false,12000)!=1)
    return false;
  sleep_ms(1);
  return i2c_read_timeout_us(I2C_KBD_MOD,I2C_KBD_ADDR,reply,2,false,12000)==2 &&
         reply[0]==0xc1 && reply[1]==0x81;
}

int main()
{
  char *filename = LOADER;

#ifdef ENABLE_DEBUG
  stdio_init_all();
#endif

  // FIXME: check SD card insert?

  enum bootmode_e mode = read_bootmode();

  uint32_t arg;
  enum bootmode_e requested;
  bool pending = bl_get_command(&requested, &arg);
  if (mode == BOOT_DEFAULT) {
    if (pending) mode=requested;
    if (mode!=BOOT_UPDATE && mode!=BOOT_SD && bios_recovery()) mode=BOOT_SD;
    if (mode==BOOT_RAM) filename=(char *)arg;
  }

#if PICO_RP2350
  if (!bl_app_partition_get_info(workarea, sizeof(workarea), &app_start_offset, &app_size))
  {
    // Can't function without a partition table, so force drop into BOOTSEL
    mode = BOOT_UPDATE;
  }
#endif

  if (mode == BOOT_UPDATE)
  {
    DEBUG_PRINT("Entering BOOTSEL mode\n");
    reset_usb_boot(0, 0);
  }

  // Boot application from flash
  if (mode == BOOT_DEFAULT)
  {
    DEBUG_PRINT("Boot application from flash\n");
    launch_application();
  }

  // Load UI from SD card
  DEBUG_PRINT("Loading UI\n");

  FATFS fs;
  FRESULT fr = FR_NOT_READY;

  // seems to take a couple of attempts from cold start
  for (int retry = 5; retry > 0; retry--)
  {
    fr = pf_mount(&fs);

    if (fr == FR_OK)
    {
      break;
    }

    sleep_ms(500);
  }

  if (fr == FR_OK)
  {
    if (load_application_from_uf2(filename))
    {
      DEBUG_PRINT("Launch UI\n");
      // launch ui app now in ram
      launch_application_from_ram();
    }
  }

  // just fall back to bootsel here on failure until LCD is implemented
  // falling back to the application gave misleading feedback to users
  reset_usb_boot(0, 0);
}
