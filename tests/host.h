/* Only SDK declarations. Hardware setup and flash access are dead sections.
 * The simulator below defines every SDK call used by the tested UI paths. */
#pragma once
typedef struct { unsigned scratch[8]; } host_watchdog_t;
extern host_watchdog_t *watchdog_hw;
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

typedef int spi_inst_t;
#define __not_in_flash_func(x) x
enum {
    XIP_BASE=0x10000000, i2c1=1, GPIO_FUNC_I2C=1, GPIO_IN=0,
    GPIO_IRQ_EDGE_RISE=1, GPIO_IRQ_EDGE_FALL=2, GPIO_OVERRIDE_INVERT=3,
    PICO_ERROR_GENERIC=-1, PICO_ERROR_TIMEOUT=-2, uart0=0, UART_PARITY_NONE=0
};
uint64_t time_us_64(void);
void sleep_ms(unsigned);
void sleep_us(unsigned);
bool gpio_get(unsigned);
void gpio_init(unsigned);
void gpio_set_dir(unsigned,bool);
void gpio_pull_up(unsigned);
void gpio_set_inover(unsigned,unsigned);
void gpio_set_function(unsigned,unsigned);
void gpio_set_irq_enabled_with_callback(unsigned,unsigned,bool,void(*)(unsigned,uint32_t));
void stdio_init_all(void);
void uart_init(int,int);
void uart_set_format(int,int,int,int);
void uart_set_fifo_enabled(int,bool);
void i2c_init(unsigned,unsigned);
void i2c_set_baudrate(unsigned,unsigned);
int i2c_write_timeout_us(int,int,const uint8_t *,size_t,bool,unsigned);
int i2c_read_timeout_us(int,int,uint8_t *,size_t,bool,unsigned);
void tud_task(void);
bool tud_mounted(void);
void tud_connect(void);
void watchdog_reboot(unsigned,unsigned,unsigned);
void __wfe(void);
void reset_usb_boot(unsigned,unsigned);
uint32_t save_and_disable_interrupts(void);
void restore_interrupts(uint32_t);
#if PICO_RP2040
struct io_hw { struct { uint32_t ctrl; } io[2]; };
extern struct io_hw *io_qspi_hw;
struct ssi_hw_regs { uint32_t sr,dr0; };
extern struct ssi_hw_regs *ssi_hw;
enum { GPIO_OVERRIDE_LOW, GPIO_OVERRIDE_HIGH, IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_LSB,
       IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_BITS, SSI_SR_TFNF_BITS, SSI_SR_RFNE_BITS };
void hw_write_masked(uint32_t *,unsigned,unsigned);
void rom_connect_internal_flash(void);
void rom_flash_exit_xip(void);
void rom_flash_flush_cache(void);
void rom_flash_enter_cmd_xip(void);
void flash_range_erase(unsigned,unsigned);
void flash_range_program(unsigned,const uint8_t *,unsigned);
#else
typedef struct { uint32_t value; } cflash_flags_t;
enum { SYS_INFO_CHIP_INFO, CFLASH_OP_VALUE_ERASE, CFLASH_OP_VALUE_PROGRAM,
       CFLASH_OP_LSB, CFLASH_SECLEVEL_VALUE_SECURE, CFLASH_SECLEVEL_LSB,
       CFLASH_ASPACE_VALUE_RUNTIME, CFLASH_ASPACE_LSB, BOOTROM_OK };
int rom_get_sys_info(uint32_t *,unsigned,int);
int rom_flash_op(cflash_flags_t,unsigned,unsigned,void *);
void flash_flush_cache(void);
#endif
