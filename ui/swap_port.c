/* Only the RAM menu owns the SD and flash during an OS transition. */
#include "swap.h"
#include "language.h"
#include "lighting.h"
#include "config.h"
#include "ui.h"
#include "key_event.h"
#include "lcdspi.h"
#include "proginfo.h"
#include "sdmmc.h"
#include "text_directory_ui.h"
#include "pico/bootrom.h"
#include "pico/time.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#if PICO_RP2040
#include "hardware/structs/io_qspi.h"
#include "hardware/structs/ssi.h"
#endif

const uint8_t *const os_flash=(const uint8_t *)XIP_BASE;

#if PICO_RP2040
/* The SDK's NO_FLASH build returns eight 0xee bytes for a Pico 1. Read
 * the same flash RUID as a normal XIP app directly, twice, from SRAM. */
static bool read_board_id(uint8_t board[8]) {
    uint8_t reply[13]={0};
    uint32_t irq=save_and_disable_interrupts();
    rom_connect_internal_flash();
    rom_flash_exit_xip();
    hw_write_masked(&io_qspi_hw->io[1].ctrl,
                    GPIO_OVERRIDE_LOW<<IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_BITS);
    unsigned tx=0,rx=0,limit=500000;
    while (rx<sizeof reply && limit--) {
        uint32_t status=ssi_hw->sr;
        if (tx<sizeof reply && (status&SSI_SR_TFNF_BITS)) {
            ssi_hw->dr0=tx ? 0 : 0x4bu;
            tx++;
        }
        if (status&SSI_SR_RFNE_BITS) reply[rx++]=(uint8_t)ssi_hw->dr0;
    }
    hw_write_masked(&io_qspi_hw->io[1].ctrl,
                    GPIO_OVERRIDE_HIGH<<IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_BITS);
    rom_flash_flush_cache();
    rom_flash_enter_cmd_xip();
    restore_interrupts(irq);
    memcpy(board,reply+5,8);
    return rx==sizeof reply;
}
#else
static bool read_board_id(uint8_t board[8]) {
    uint32_t out[9]={0};
    if (rom_get_sys_info(out,9,SYS_INFO_CHIP_INFO)!=4) return false;
    for (unsigned i=0;i<8;i++) board[i]=((uint8_t *)out)[15-i];
    return true;
}
#endif

bool os_online(void) {
    return sd_card_inserted() && MMC_disk_ready();
}

static bool distinct_bytes(const uint8_t *s,unsigned len) {
    for (unsigned i=1;i<len;i++) if (s[i]!=s[0]) return true;
    return false;
}

bool os_card(uint8_t cid[16]) {
    return os_online() && MMC_cid(cid) && distinct_bytes(cid,16);
}

bool os_identify(device_t *id) {
    uint8_t confirm[8];
    return (uintptr_t)bl_info_get_flash_end()==XIP_BASE+APP_END &&
           read_board_id(id->board) && read_board_id(confirm) &&
           !memcmp(confirm,id->board,8) && distinct_bytes(id->board,8) && os_card(id->card);
}

bool os_erase(uint32_t offset) {
    if (offset>APP_END-SECTOR_BYTES || offset%SECTOR_BYTES) return false;
    uint32_t irq=save_and_disable_interrupts();
#if PICO_RP2040
    flash_range_erase(offset,SECTOR_BYTES);
    bool ok=true;
#else
    cflash_flags_t flags={(CFLASH_OP_VALUE_ERASE<<CFLASH_OP_LSB) |
                           (CFLASH_SECLEVEL_VALUE_SECURE<<CFLASH_SECLEVEL_LSB) |
                           (CFLASH_ASPACE_VALUE_RUNTIME<<CFLASH_ASPACE_LSB)};
    bool ok=rom_flash_op(flags,XIP_BASE+offset,SECTOR_BYTES,NULL)==BOOTROM_OK;
    /* The menu reads through XIP immediately to verify each operation.
     * The checked RP2350 ROM calls do not invalidate cached flash lines. */
    flash_flush_cache();
#endif
    restore_interrupts(irq);
    return ok;
}

bool os_program(uint32_t offset,const uint8_t *page) {
    if (offset>APP_END-PAGE_BYTES || offset%PAGE_BYTES) return false;
    uint32_t irq=save_and_disable_interrupts();
#if PICO_RP2040
    flash_range_program(offset,page,PAGE_BYTES);
    bool ok=true;
#else
    cflash_flags_t flags={(CFLASH_OP_VALUE_PROGRAM<<CFLASH_OP_LSB) |
                           (CFLASH_SECLEVEL_VALUE_SECURE<<CFLASH_SECLEVEL_LSB) |
                           (CFLASH_ASPACE_VALUE_RUNTIME<<CFLASH_ASPACE_LSB)};
    bool ok=rom_flash_op(flags,XIP_BASE+offset,PAGE_BYTES,(void *)page)==BOOTROM_OK;
    flash_flush_cache();
#endif
    restore_interrupts(irq);
    return ok;
}

static void raw_line(unsigned y,unsigned color,const char *s) {
    lcd_set_cursor(28,y);
    lcd_print_string_color((char *)s,color,BLACK);
}

static void line(unsigned y,unsigned color,const char *s) {
    raw_line(y,color,tr(s));
}

void os_progress(const char *text,unsigned percent) {
    char message[35];
    snprintf(message,sizeof message,"%s  %u%%",tr_fit(text,28),percent);
    text_directory_ui_set_status(message);
}

/* No USB polling while the SD is owned by FatFs. Accept a fresh key-down
 * after the FIFO has drained, including when Enter was held at selection. */
static int key_event(void) {
    uint8_t reg=9,pair[2]={0};
    if (i2c_write_timeout_us(I2C_KBD_MOD,I2C_KBD_ADDR,&reg,1,false,80000)!=1) return -1;
    sleep_us(1000);
    if (i2c_read_timeout_us(I2C_KBD_MOD,I2C_KBD_ADDR,pair,2,false,80000)!=2) return -1;
    return pair[0] | pair[1]<<8;
}

__attribute__((noinline,used)) uint32_t ui_millis(void) {
    return (uint32_t)(time_us_64()/1000u);
}

static const char *confirmation_error;

const char *ui_confirmation_error(void) {
    return confirmation_error;
}

static void countdown(unsigned seconds,bool recovery) {
    char timer[17];
    snprintf(timer,sizeof timer,"%s %2u s",tr_fit(recovery?"Back in":"Cancels in",11),seconds);
    lcd_set_cursor(292-8*strlen(timer),32);
    lcd_print_string_color(timer,CYAN,BLACK);
}

bool os_confirm(const prompt_t *p) {
    enum { WAIT_MS=30000 };
    char s[34];
    bool manual=p->outside || p->returning;
    confirmation_error=NULL;
    if (!lighting_visible()) {
        confirmation_error="Check LCD brightness";
        return false;
    }
    draw_rect_spi(20,20,299,299,BLACK);
    raw_line(32,CYAN,p->recovery?tr_fit("Resume switch",16):"Switch OS");
    draw_rect_spi(28,50,291,50,WHITE);
    if (p->owner || (!p->outside && p->action!=NONE))
        line(56,WHITE,"A: internal disk    B: SD card");
    /* Leave room for an owner independent of the OS display name.
     * A pending switch already has a verified backup. */
    line(70,CYAN,p->returning?"Leaving external OS":"Leaving");
    raw_line(83,WHITE,!strcmp(p->from,"Unidentified OS")?tr(p->from):p->from);
    if (p->owner) {
        size_t n=strlen(p->owner);
        bool different=strncmp(p->from,p->owner,n) || (p->from[n] && p->from[n]!=' ');
        int y=96;
        if (different) {
            snprintf(s,sizeof s,"%s: %.23s",tr_fit("Owner",8),p->owner);
            raw_line(y,WHITE,s);
            y+=13;
        }
        line(y,WHITE,p->recovery?"A: already copied to SD.":
                                 "Confirm to copy all A: to SD.");
        line(y+13,WHITE,"Includes files already saved.");
        line(y+26,WHITE,"RAM variables are not saved.");
    } else if (p->returning)
        line(102,YELLOW,"No backup. Local data may be lost");
    else line(102,WHITE,"No internal data to save");
    line(150,CYAN,p->outside?"Starting external UF2":"Starting");
    raw_line(163,WHITE,p->to);
    if (p->outside) {
        line(176,YELLOW,"No automatic backup on exit.");
        line(189,YELLOW,"Its internal data may be lost.");
    } else if (p->action==RESTORE) {
        line(176,WHITE,"Restore A: from this SD card.");
    } else if (p->action==BLANK) {
        line(176,WHITE,"No SD copy for this OS yet.");
        if (p->target_name && strlen(p->target_name)<=16) {
            snprintf(s,sizeof s,"%s %.16s",tr_fit("Empty A: for",16),p->target_name);
            raw_line(189,WHITE,s);
        } else line(189,WHITE,"This OS starts with A: empty.");
    } else if (p->action==NONE) line(176,WHITE,"No internal storage.");
    else line(176,WHITE,"Keep files and settings on A:");
    if (p->sparse) line(202,YELLOW,"Gaps in written sectors erased");
    else if (p->rollback) line(202,YELLOW,"Older copy! Latest unavailable.");
    line(216,WHITE,"Keep power and SD connected.");
    line(230,WHITE,"Return: hold F1 on boot, same SD");
    draw_rect_spi(28,247,291,247,WHITE);
    if (p->recovery) line(260,CYAN,manual?"F2  Resume          Esc  Back":
                                         "Enter  Resume       Esc  Back");
    else line(260,CYAN,manual?"F2  Install         Esc  Cancel":
                              "Enter  Switch       Esc  Cancel");

    unsigned shown=WAIT_MS/1000;
    countdown(shown,p->recovery);
    uint32_t start=ui_millis();
    bool drained=false;
    while (os_online()) {
        int key=key_event();
        /* A blocking I2C read can cross the deadline or an SD removal.
         * Unsigned subtraction also covers a wrap of the millisecond clock. */
        if (!os_online()) break;
        if (key<0) {
            confirmation_error="Keyboard error. Switch stopped";
            return false;
        }
        uint32_t elapsed=ui_millis()-start;
        if (elapsed>=WAIT_MS || key==0xb101 || key==0x1b01) return false;
        if (!key) drained=true;
        if (drained && key==(manual ? 0x8201 : 0x0a01)) {
            if (!lighting_confirm()) return false;
            draw_rect_spi(164,32,291,43,BLACK);
            snprintf(s,sizeof s,"%-31s",tr_fit("Working...",31));
            draw_rect_spi(28,260,291,271,BLACK);
            raw_line(260,YELLOW,s);
            if (os_online()) return true;
            break;
        }
        unsigned remaining=WAIT_MS-elapsed;
        unsigned seconds=(remaining+999)/1000;
        if (seconds!=shown) {
            countdown(seconds,p->recovery);
            shown=seconds;
        }
        sleep_ms(remaining<20 ? remaining : 20);
    }
    confirmation_error="SD unavailable. Switch stopped";
    return false;
}
