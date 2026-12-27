/* Exercise the menu, key decoder, confirmation, remount and F4 code itself.
 * The OS installer is deliberately simulated. No hardware or personal UF2. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "swap.h"
#include "language.h"
#include "handoff.h"

static host_watchdog_t watchdog;
host_watchdog_t *watchdog_hw=&watchdog;
bool os_language_handoff(void) { return false; }
#include "ui.h"
#include "key_event.h"
#include "text_directory_ui.h"
#include "lcdspi.h"
#include "ff.h"
#include "sdmmc.h"
#include "usb_msc.h"
#define SEAL CONTROLLER_SEAL
#include "controller/wire.h"
#undef SEAL

void final_selection_callback(const char *path);

static uint64_t now, started, status_time;
uint64_t time_us_64(void) { return now; }
void sleep_ms(unsigned ms) { now+=(uint64_t)ms*1000; }
void sleep_us(unsigned us) { now+=us; }
static bool inserted=true, ready=true, usb;
static uint64_t reinsert_at;
bool gpio_get(unsigned pin) {
    if (reinsert_at && now>=reinsert_at) {
        inserted=true;
        reinsert_at=0;
    }
    return inserted;
}
void gpio_set_function(unsigned pin,unsigned fn) {}
void gpio_pull_up(unsigned pin) {}
void i2c_init(unsigned port,unsigned speed) {}
void i2c_set_baudrate(unsigned port,unsigned speed) {}
void tud_task(void) {}
bool tud_mounted(void) { return usb; }
void tud_connect(void) {}
void usb_msc_stop(void) {}
void usb_msc_init(void) {}
bool usb_msc_is_mounted(void) { return false; }
bool MMC_disk_ready(void) { return ready; }
void __wfe(void) { abort(); }
void watchdog_reboot(unsigned pc,unsigned sp,unsigned ms) { abort(); }

/* Character cell geometry is 8 x 12 in common/lcdspi/fonts/font1.h. */
static char status[35], heading[35], selected[35], page[1024];
static char displayed[20], source[20];
static unsigned file_hints;
static int x,y,rows[24],bottom,seconds;
static bool ram_hint,ram_write,ram_return,lights,help_title,help_sd,bios_source,missing_bios;
static bool prompt,working,f4_seen,f4_info,menu_hint,basic,resuming,arrows;
static bool title_cleared,title_drawn,removal_notice;
void lcd_set_cursor(int col,int row) { x=col; y=row; }
void draw_rect_spi(int x1,int y1,int x2,int y2,int color) {
    if (!inserted && prompt && x1==20 && x2==299 && y1==20 && y2>=39 && color==BLACK) {
        title_cleared=true;
        prompt=false;
    }
    if (x1==20 && x2==299 && y1==20 && y2==299) {
        prompt=false;
        sleep_ms(90);
    }
}
void draw_line_spi(int x1,int y1,int x2,int y2,int color) {}
void draw_battery_icon(int x,int y,int level) {
    // All pixels must be inside the area cleared on entering F4 and Switch OS.
    assert(x>=20 && x+16<=299 && y>=20 && y+6<=299);
}
void lcd_print_string_color(char *s,int fg,int bg) {
    int width=8*(int)strlen(s);
    assert(x>=20 && x+width<=300 && y>=20 && y+12<=300);
    sleep_us(100+width*10);
    if (!inserted && y==22 && !strcmp(s,"PicoCalc  Boot menu")) {
        assert(title_cleared);
        title_drawn=true;
    }
    if (!inserted && !strcmp(s,"SD card removed.")) removal_notice=true;
    if (y==286) { strcpy(status,s); status_time=now; }
    if (y==42 && x==22) { strcpy(heading,s); arrows=false; }
    if (y==42 && (!strcmp(s,"Up/Down") || !strcmp(s,"Haut/Bas"))) {
        assert(x>=22+(int)strlen(heading)*8+8);
        arrows=true;
    }
    if (x==24 && bg==LITEGRAY) strcpy(selected,s);
    if (!strcmp(s,"Mainboard BIOS (STM32)") || !strncmp(s,"BIOS de la carte",16)) f4_seen=true;
    if (!strcmp(s,"Keyboard and power control") || !strcmp(s,"Clavier et alimentation")) f4_info=true;
    if (!strcmp(s,"F1 Help   Hold F1 at boot with SD")) menu_hint=true;
    if (!strcmp(s,"Installed") || !strcmp(s,"SD version")) {
        assert(x==24 && y+12<=268 && fg==CYAN);
        strcpy(source,s);
        displayed[0]=0;
    }
    if (x==136 && y%14==4) {
        assert(y+12<=268 && strlen(s)<=19 && bg==BLACK);
        strcpy(displayed,s);
    }
    if (!strcmp(s,"BASIC") || !strcmp(s,"12345678901")) {
        assert(x==136 && x+width<230 && y%14==0);
        basic=true;
    }
    if (!strcmp(s,"Switch OS") || !strcmp(s,"Resume switch") || !strcmp(s,"Reprendre")) {
        resuming=!strcmp(s,"Resume switch") || !strcmp(s,"Reprendre");
        prompt=true;
        working=false;
        bottom=0;
        page[0]=0;
        seconds=31;
    }
    if (!strcmp(s,"Temporary run. No installation.")) ram_hint=true;
    if (!strcmp(s,"Can write to flash and SD.")) ram_write=true;
    if (!strcmp(s,"Restart to return to the OS.")) ram_return=true;
    if (!strcmp(s,"Alt+Space  Keyboard light")) lights=true;
    if (!strcmp(s,"Boot menu  Help")) help_title=true;
    if (!strcmp(s,"French: SD:/UF2Loader/i18n.fr.txt")) help_sd=true;
    if (!strcmp(s,"SD:/UF2Loader/STM32/UPDATE.PCR")) bios_source=true;
    if (!prompt) return;
    if (x>28 && y==32) {
        char expected_text[17];
        if (language_french())
            snprintf(expected_text,sizeof expected_text,resuming?"Retour dans %2d s":"Annul\xe9 dans %2d s",seconds-1);
        else snprintf(expected_text,sizeof expected_text,resuming?"Back in %2d s":"Cancels in %2d s",seconds-1);
        assert(x+width==292 && !strcmp(s,expected_text));
        assert(seconds>1 && fg==CYAN && bg==BLACK);
        if (--seconds==30) {
            if (language_french()) assert(strstr(page,resuming?"Esc  Retour":"Esc  Annuler"));
            else assert(strstr(page,resuming?"Esc  Back":"Esc  Cancel"));
            started=now;
        }
        uint64_t delta=(now/1000-started/1000)*1000;
        uint64_t expected=(30-seconds)*1000000u;
        assert(delta>=expected && delta<=expected+40000);
        return;
    }
    if (!strncmp(s,"Working",7) || !strncmp(s,"En cours...",11)) {
        assert(y==260 && width==31*8);
        working=true;
        prompt=false;
        return;
    }
    assert(x==28 && width<=264 && (y!=32 || x+width<=172));
    for (int i=0;i<bottom;i++) assert(abs(y-rows[i])>=12);
    assert(bottom<24);
    rows[bottom++]=y;
    assert(strlen(s)+strlen(page)+2<sizeof page);
    strcat(page,s);
    strcat(page,"\n");
}

/* Keyboard FIFO and card failures. The controller accepts only an offer
 * in this test. Any attempt to send a BIOS data frame fails the test. */
enum { PRESS_ENTER=0x0a01, HOLD_ENTER=0x0a02, RELEASE_ENTER=0x0a03,
       PRESS_F2=0x8201, ESCAPE=0xb101, DOWN=0xb601, PRESS_F4=0x8401,
       LOST_KEYBOARD=-1, DROP_CARD=-2, LOST_DISK=-3 };
static int queue[32],count,reg,late_key;
#include "lighting.h"
static unsigned lcd=16,kbd,lcd_writes;
static char setting[5];
static bool fail_write,controller_recovery;
static unsigned deadline,cancels,restarts,offers;
static uint8_t offered[FRAME];
static void push(int key) {
    assert(count<(int)(sizeof queue/sizeof queue[0]));
    queue[count++]=key;
}
static int next_key(void) {
    if (deadline && now-started>=29950000u) {
        assert(now<=started+deadline*1000u);
        now=started+deadline*1000u;
        deadline=0;
        return late_key;
    }
    if (!count) return 0;
    int key=queue[0];
    memmove(queue,queue+1,--count*sizeof queue[0]);
    if (key==DROP_CARD) { inserted=false; return PRESS_ENTER; }
    if (key==LOST_DISK) { ready=false; return PRESS_ENTER; }
    return key;
}
int i2c_write_timeout_us(int port,int addr,const uint8_t *p,size_t n,bool stop,unsigned limit) {
    sleep_ms(2);
    if (fail_write) { fail_write=false; return 0; }
    if (n==1) reg=p[0];
    else if (n==2 && p[0]==0x85) lcd=p[1];
    else if (n==2 && p[0]==0x8a) kbd=p[1];
    else if (n==2 && p[0]==CONTROL) {
        if (p[1]==ENTER_LOADER) controller_recovery=true;
        else if (p[1]==CANCEL) cancels++;
        else { assert(p[1]==RESTART); controller_recovery=false; restarts++; }
    } else {
        assert(n==FRAME && p[0]==OFFER && controller_recovery);
        memcpy(offered,p,FRAME);
        offers++;
    }
    return (int)n;
}
int i2c_read_timeout_us(int port,int addr,uint8_t *out,size_t n,bool stop,unsigned limit) {
    sleep_ms(3);
    if (reg==STATE_REG) {
        assert(n==STATUS);
        memset(out,0,n);
        out[0]=0xc1;
        out[1]=ASK;
        put16(out+2,1);
        put32(out+4,get32(offered+24));
        put32(out+8,get32(offered+28));
        put32(out+12,crc32(out,12));
        return STATUS;
    }
    int r=0;
    assert(n==2);
    switch (reg) {
        case FIFO_REG: r=next_key(); break;
        case PROBE_REG: r=controller_recovery?0x81c1:0x01c1; break;
        case VERSION_REG: r=0x1304; break;
        case 5: r=(lcd<<8)|5; break;
        case 10: r=(kbd<<8)|10; break;
        case 0x14: r=0x1041; break;
        case 0x0b: r=(75<<8)|0x0b; break;
        default: abort();
    }
    if (r==LOST_KEYBOARD) return 1;
    put16(out,r);
    return 2;
}

/* Small directory, a synthetic F4 package, and OS state. */
static int index_in_dir,mounts;
static bool big_dir,folder;
static char max_name[256];
static bool reordered,read_bios,bootable=true;
static char shared[35],last_path[512];
static const char *hint;
static unsigned switches,accepted;
static const prompt_t base={.from="Previous OS",.to="New OS",.owner="Data of another OS",
                            .action=RESTORE,.generation=UINT32_MAX};
FRESULT f_mount(FATFS *fs,const TCHAR *path,BYTE option) {
    if (fs) { ready=inserted; mounts++; }
    return FR_OK;
}
FRESULT f_opendir(DIR *d,const TCHAR *path) {
    assert(!strcmp(path,PICO_RP2040?"/pico1-apps":"/pico2-apps"));
    index_in_dir=0;
    return FR_OK;
}
FRESULT f_readdir(DIR *d,FILINFO *info) {
    if (big_dir) {
        int i=index_in_dir++;
        *info=(FILINFO){.fsize=12345};
        if (!i) strcpy(info->fname,"._macOS-sidecar.uf2");
        else if (i==1) strcpy(info->fname,max_name);
        else if (i<=127) snprintf(info->fname,sizeof info->fname,"test-%03d.UF2",i);
        return FR_OK;
    }
    const char *names[]={"readme.txt","Zulu #7.UF2","Another.uf2",""};
    int i=index_in_dir++;
    if (reordered && (i==1 || i==2)) i=3-i;
    *info=(FILINFO){.fsize=12345};
    if (folder && i==1) info->fattrib=AM_DIR;
    strcpy(info->fname,names[i]);
    return FR_OK;
}
FRESULT f_closedir(DIR *d) { return FR_OK; }
static char pack[12000],pref[8];
static char *pack_source,*reading;
static unsigned saves;
static bool deny_language_write;
FRESULT f_open(FIL *f,const TCHAR *path,BYTE mode) {
    reading=NULL;
    if (!strcmp(path,"/UF2Loader/LCD.TXT")) {
        assert(!usb);
        if (mode==FA_READ && !*setting) return FR_NO_FILE;
        reading=setting;
    } else if (!strcmp(path,"/UF2Loader/i18n.fr.txt")) {
        assert(mode==FA_READ);
        if (!pack_source) return FR_NO_FILE;
        reading=pack_source;
    } else if (!strcmp(path,"/UF2Loader/LANG.TXT")) {
        if (mode!=FA_READ) {
            assert(mode==(FA_WRITE|FA_CREATE_ALWAYS));
            if (deny_language_write) return FR_DENIED;
        } else if (!pref[0]) return FR_NO_FILE;
        reading=pref;
    }
    if (reading) {
        f->obj.objsize=strlen(reading);
        return FR_OK;
    }
    assert(!strcmp(path,"/UF2Loader/STM32/UPDATE.PCR") && mode==FA_READ);
    if (missing_bios) return FR_NO_FILE;
    read_bios=false;
    return FR_OK;
}
FRESULT f_read(FIL *f,void *buf,UINT size,UINT *bytes) {
    if (reading) {
        *bytes=strlen(reading);
        assert(*bytes<=size);
        memcpy(buf,reading,*bytes);
        return FR_OK;
    }
    if (read_bios) { *bytes=0; return FR_OK; }
    uint8_t *p=buf;
    enum { BODY=300 };
    assert(size>=HEADER+BODY);
    *bytes=HEADER+BODY;
    memset(p,0,*bytes);
    put32(p,0x31524350u);
    p[4]=BOARD; p[5]=PROTOCOL;
    put16(p+6,0x1304);
    put32(p+8,BASE+FIRST);
    put32(p+12,BODY);
    put32(p+HEADER,RAM+RAM_SIZE);
    for (int i=1;i<59;i++) put32(p+HEADER+4*i,BASE+FIRST+273);
    put32(p+16,crc32(p+HEADER,BODY));
    put32(p+20,crc32(p,20));
    read_bios=true;
    return FR_OK;
}
FRESULT f_close(FIL *f) { return FR_OK; }
/* Only menu preferences can write to this simulated SD. */
FRESULT f_write(FIL *f,const void *p,UINT n,UINT *done) {
    if (reading==setting) {
        assert(n==4 && !usb); lcd_writes++;
        memcpy(setting,p,n); *done=n;
        return FR_OK;
    }
    assert(reading==pref && n==3);
    saves++;
    memcpy(pref,p,n);
    *done=n;
    return FR_OK;
}
FRESULT f_sync(FIL *f) { assert(reading==pref || reading==setting); return FR_OK; }
bool os_bootable(void) { return bootable; }
const char *bl_proginfo_filename(void) { return NULL; }
static bool mismatch,deleted,show_names,ram_image;
static const char *wanted;
static unsigned probes;
const char *os_menu_info(menu_info_t *info) {
    memset(info,0,sizeof *info);
    if (show_names) {
        strcpy(info->current,"TestOS");
        strcpy(info->installed.release,"1.7.9");
    }
    if (wanted) {
        strcpy(info->wanted,wanted);
        info->wanted_bytes=deleted?30000:12345;
    }
    strcpy(shared,hint?hint:"");
    return hint?shared:NULL;
}
enum uf2_hint os_file_hint(const char *path,os_details_t *details) {
    file_hints++;
    if (ram_image) return UF2_RAM;
    *details=(os_details_t){0};
    if (big_dir) {
        strcpy(details->description,"12345678901");
        strcpy(details->release,"1234567890123456789");
        return UF2_REVIEW;
    }
    if (!show_names || !strstr(path,"/Another.uf2")) return UF2_REVIEW;
    strcpy(details->release,"2.0.1");
    strcpy(details->description,"BASIC");
    return UF2_RUN;
}
bool os_matches_pending(const char *path) {
    probes++;
    return !mismatch && strstr(path,"/Zulu #7.UF2");
}
#include "proginfo.h"
const char *os_ram_path(void) { return NULL; }
void bl_stage3_command(enum bootmode_e mode, uint32_t arg) { assert(0); }
const char *os_switch(const char *path) {
    switches++;
    strcpy(last_path,path);
    prompt_t p=base;
    p.recovery=wanted!=NULL;
    if (!os_confirm(&p)) return p.recovery?RESUME_REQUIRED:SWITCH_CANCELLED;
    accepted++;
    strcpy(shared,"Flash verify failed. Retry UF2");
    return shared;
}

static void test_prompt(void) {
    prompt_t p=base;
    p.from="ABCDEFGHIJKLMNOPQRSTUVW";
    p.to="abcdefghijklmno12345678";
    p.owner="12345678901234567890123";
    push(PRESS_ENTER); push(0); push(HOLD_ENTER); push(RELEASE_ENTER);
    push(PRESS_F2); push(PRESS_ENTER);
    assert(os_confirm(&p) && !count && working);
    assert(strstr(page,p.from) && strstr(page,p.to) && strstr(page,p.owner));
    assert(strstr(page,"RAM variables are not saved."));
    assert(strstr(page,"A: internal disk    B: SD card") && strstr(page,"Includes files already saved."));
    assert(strstr(page,"Owner: 12345678901234567890123\nConfirm to copy all A: to SD."));
    assert(strstr(page,"Restore A: from this SD card.") && !strstr(page,"copy #") && strstr(page,"Enter  Switch"));
    p.owner=p.from;
    p.action=BLANK;
    p.target_name=p.to;
    push(ESCAPE);
    assert(!os_confirm(&p) && !strstr(page,"Owner: "));
    assert(strstr(page,"This OS starts with A: empty.") && !strstr(page,"draft"));
    p.target_name="Other OS";
    p.to="Other OS 1.0";
    push(ESCAPE);
    assert(!os_confirm(&p) && strstr(page,"Starting\nOther OS 1.0\nNo SD copy for this OS yet.\nEmpty A: for Other OS\n"));
    p.recovery=true;
    push(ESCAPE);
    assert(!os_confirm(&p) && strstr(page,"A: already copied to SD.") && strstr(page,"Enter  Resume"));
    assert(!strstr(page,"Cancel") && !strstr(page,"Confirm to copy"));
    p.owner=NULL;
    p.action=NONE;
    push(0); push(HOLD_ENTER); push(ESCAPE);
    assert(!os_confirm(&p) && !ui_confirmation_error());
    assert(strstr(page,"No internal storage") && !strstr(page,"(null)"));
    p.action=KEEP;
    p.recovery=p.rollback=true;
    push(0x1b01);
    assert(!os_confirm(&p) && strstr(page,"Resume switch"));
    assert(strstr(page,"Keep files and settings on A:") && strstr(page,"Older copy!"));
    for (int flags=1;flags<=3;flags++) {
        p.outside=flags&1;
        p.returning=flags&2;
        p.action=BLANK;
        p.to=p.outside?"12345678901234567890123456789.UF2":base.to;
        p.from=p.returning?"abcdefghij0123456789012345678.uf2":base.from;
        p.owner=p.returning?NULL:base.owner;
        push(0); push(PRESS_ENTER); push(0x8202); push(ESCAPE);
        assert(!os_confirm(&p) && !count && !working);
        assert(strstr(page,"F2  Resume") && strstr(page,"hold F1 on boot"));
        assert(strstr(page,p.from) && strstr(page,p.to));
        if (p.outside) assert(strstr(page,"No automatic backup on exit."));
        else assert(strstr(page,"Empty A: for Other OS"));
        if (p.returning) assert(strstr(page,"No backup. Local data may be lost"));
        p.recovery=false;
        push(0); push(PRESS_F2);
        assert(os_confirm(&p) && working && strstr(page,"F2  Install"));
        p.recovery=true;
    }
    push(0); push(LOST_KEYBOARD);
    assert(!os_confirm(&base) && strstr(ui_confirmation_error(),"Keyboard"));
    fail_write=true;
    assert(!os_confirm(&base) && strstr(ui_confirmation_error(),"Keyboard"));
    push(0); push(DROP_CARD);
    assert(!os_confirm(&base) && strstr(ui_confirmation_error(),"SD"));
    sd_insert_state=inserted=true;
    push(0); push(LOST_DISK);
    assert(!os_confirm(&base) && strstr(ui_confirmation_error(),"SD"));
    ready=true;
}

static void test_deadline(void) {
    for (int i=0;i<4;i++) {
        prompt_t p=base;
        p.outside=i&1;
        p.recovery=i&2;
        late_key=p.outside?PRESS_F2:PRESS_ENTER;
        for (unsigned t=29999;t<=30001;t++) {
            now=((uint64_t)UINT32_MAX-900)*1000;
            deadline=t;
            assert(os_confirm(&p)==(t<30000));
            assert(!deadline && !ui_confirmation_error() && seconds==1);
            assert(working==(t<30000));
        }
    }
    assert(!os_confirm(&base) && seconds==1 && !working);
    assert(now-started>=30000000 && now-started<30040000);
}

static void key(int event) { push(event); text_directory_ui_run(); }
static void test_menu(void) {
    now=((uint64_t)UINT32_MAX-900)*1000;
    text_directory_ui_init(NULL);
    text_directory_ui_set_final_callback(final_selection_callback);
    assert(!strcmp(selected,"[Current OS]"));
    assert(arrows && !strcmp(status,"Enter  Run       F4  Check BIOS"));
    key(DOWN);
    assert(!strcmp(selected,"Zulu #7.UF2") && !strcmp(status,"Enter  Review    F4  Check BIOS"));
    reordered=true;
    push(PRESS_ENTER); key(ESCAPE);
    assert(!strcmp(status,"Switch cancelled") && mounts==1 && switches==1 && !accepted);
    assert(!strcmp(selected,"Zulu #7.UF2") && strstr(last_path,"/Zulu #7.UF2"));
    /* A directory FIFO poll takes 21 ms on this simulated 10 kHz bus. */
    now=status_time+1478000;
    key(0);
    assert(!strcmp(status,"Switch cancelled"));
    key(0);
    assert(strstr(status,"F4  Check BIOS"));
    push(PRESS_ENTER); key(ESCAPE);
    key(0xb501);
    assert(!strcmp(selected,"Another.uf2") && arrows && strstr(status,"Enter  Review"));
    push(PRESS_ENTER); key(ESCAPE);
    text_directory_ui_set_status("Newer alert");
    sleep_ms(2000); key(0);
    assert(!strcmp(status,"Newer alert"));
    push(PRESS_ENTER); key(LOST_KEYBOARD);
    sleep_ms(3000); key(0);
    assert(strstr(status,"Keyboard error"));
    key(ESCAPE);
    assert(arrows && strstr(status,"Enter  Review"));
    key(PRESS_ENTER);
    assert(!strcmp(status,"Switch cancelled") && !accepted);
    unsigned before=switches;
    key(HOLD_ENTER); key(RELEASE_ENTER);
    assert(switches==before);
    wanted="Zulu #7.uf2";
    bootable=false;
    push(PRESS_ENTER); push(0); key(PRESS_ENTER);
    assert(accepted==1 && switches==before+1 && !strcmp(heading,"Verified: Zulu #7.UF2"));
    sleep_ms(65000); key(0);
    assert(!strcmp(status,"Flash verify failed. Retry UF2"));
    key(ESCAPE);
    assert(!arrows && !strcmp(status,"Enter  Review    F4  Check BIOS") && !strcmp(heading,"Verified: Zulu #7.UF2"));
    usb=true;
    key(PRESS_ENTER);
    assert(strstr(status,"Disconnect USB") && switches==before+1);
    usb=false;
    /* The menu may offer the exact interrupted UF2, but opening the
     * preselection must still take the user through confirmation. */
    assert(!strcmp(selected,"Zulu #7.UF2") && probes==1 && menu_hint);
    key(DOWN);
    assert(!strcmp(selected,"Zulu #7.UF2"));
    push(PRESS_ENTER); key(ESCAPE);
    assert(!strcmp(status,"Resume still required") && accepted==1 && switches==before+2);
    assert(!strcmp(selected,"Zulu #7.UF2") && !strcmp(heading,"Verified: Zulu #7.UF2"));
    sleep_ms(1500); key(0);
    assert(strstr(status,"Enter  Review"));
    key(PRESS_ENTER); /* No confirmation until the 30-second deadline. */
    assert(!strcmp(status,"Resume still required") && seconds==1 && accepted==1);
    assert(!strcmp(selected,"Zulu #7.UF2") && !strcmp(heading,"Verified: Zulu #7.UF2"));
    before++;
    wanted="OldName.uf2";
    text_directory_ui_init(NULL);
    assert(!strcmp(selected,"Zulu #7.UF2") && probes==5 && !strcmp(heading,"Verified: Zulu #7.UF2"));
    mismatch=true;
    wanted="Zulu #7.UF2";
    text_directory_ui_init(NULL);
    assert(strstr(status,"Reinsert SD") && !strcmp(heading,"Zulu #7.UF2"));
    key(PRESS_ENTER);
    assert(switches==before+2 && accepted==1);
    deleted=true;
    text_directory_ui_init(NULL);
    key(PRESS_ENTER);
    assert(probes==7 && switches==before+2 && accepted==1);
    mismatch=deleted=false; wanted=NULL;
    hint="Check SD and recovery record";
    text_directory_ui_init(NULL);
    assert(!strcmp(heading,hint) && !strcmp(selected,"Another.uf2") && strstr(status,"Enter  Check"));
    hint=NULL; bootable=show_names=true;
    text_directory_ui_init(NULL);
    assert(!strcmp(selected,"[Run TestOS]") && basic);
    assert(!strcmp(source,"Installed") && !strcmp(displayed,"1.7.9"));
    unsigned reads=file_hints;
    key(DOWN);
    assert(!strcmp(selected,"Another.uf2") && strstr(status,"Enter  Run") && !strstr(status,"Review"));
    assert(!strcmp(source,"SD version") && !strcmp(displayed,"2.0.1"));
    key(DOWN);
    assert(!strcmp(displayed,"Unknown"));
    key(DOWN);
    assert(!strcmp(source,"Installed") && !strcmp(displayed,"1.7.9") && file_hints==reads);
    folder=true;
    text_directory_ui_init(NULL);
    key(0xb501);
    assert(!strcmp(selected,"Zulu #7.UF2/") && strstr(status,"Enter  Open") && !strstr(status,"Review"));
    folder=false;
    os_progress("Verifying recovery",72);
    assert(!strcmp(status,"Verifying recovery  72%"));
    show_names=false;
    text_directory_ui_init(NULL);
}

static void test_f4(void) {
    /* Preview cancellation stays in the same live list, without even an offer. */
    key(DOWN);
    push(PRESS_F4); push(0); key(ESCAPE);
    assert(bios_source && f4_seen && f4_info && !offers && !controller_recovery && !cancels && !restarts);
    assert(!strcmp(status,"Update cancelled") && !strcmp(selected,"Another.uf2"));
    now=status_time+1478000;
    key(0);
    assert(!strcmp(status,"Update cancelled"));
    key(0);
    assert(strstr(status,"F4  Check BIOS"));
    push(PRESS_F4); push(HOLD_ENTER); push(RELEASE_ENTER); key(ESCAPE);
    assert(!strcmp(status,"Update cancelled") && !controller_recovery && !restarts && !offers);
    push(PRESS_F4); push(PRESS_ENTER); push(0); key(ESCAPE);
    assert(!strcmp(status,"Update cancelled") && offers==1 && cancels==2 && restarts==1);
    key(DOWN);
    assert(!strcmp(selected,"Zulu #7.UF2") && arrows && strstr(status,"Enter  Review"));
}

static void test_help(void) {
    unsigned before=switches;
    ram_image=true;
    lights=false;
    text_directory_ui_init(NULL);
    assert(lights);
    key(DOWN);
    assert(ram_hint && ram_write && ram_return && strstr(status,"Run RAM"));
    char saved[35];
    strcpy(saved,selected);
    unsigned reads=file_hints;
    int help[]={0x8101,'H'<<8|1,'?'<<8|1};
    for (unsigned i=0;i<sizeof help/sizeof *help;i++) {
        help_title=help_sd=bios_source=lights=false;
        key(help[i]);
        assert(help_title && help_sd && bios_source && lights);
        key(PRESS_ENTER); key(PRESS_F4); key(DOWN);
        key(i==1?0x8101:ESCAPE);
        assert(!strcmp(saved,selected) && strstr(status,"Run RAM"));
        assert(before==switches && file_hints==reads);
    }
    missing_bios=true;
    key(PRESS_F4);
    assert(!strcmp(status,"No UPDATE.PCR on SD. See F1 Help"));
    missing_bios=ram_image=false;
    puts("F1/H/?, inactive Enter and F4 in Help, restored selection, RAM limits, SD source and lights OK");
}

static void test_removal(void) {
    big_dir=bootable=true;
    hint=NULL;
    memset(max_name,'Z',251);
    strcpy(max_name+251,".UF2");
    text_directory_ui_init(NULL);
    key(DOWN);
    assert(strstr(status,"Enter  Review"));
    assert(strlen(selected)==13 && !strcmp(displayed,"1234567890123456789"));
    push(PRESS_ENTER); key(ESCAPE);
    assert(!strcmp(strrchr(last_path,'/')+1,max_name));
    key(0xb501); key(0xb501);
    assert(!strcmp(selected,"test-127.UF2"));
    reinsert_at=now+1000000;
    unsigned before=accepted;
    push(PRESS_ENTER); key(DROP_CARD);
    assert(title_cleared && title_drawn && removal_notice);
    assert(!reinsert_at && inserted && accepted==before);
    assert(!strcmp(selected,"[Current OS]") && strstr(status,"F4  Check BIOS"));
}

static void test_language(void) {
    assert(!saves);
    FILE *f=fopen("../translations/i18n.fr.txt","rb");
    assert(f && fread(pack,1,sizeof pack,f)<sizeof pack && feof(f));
    fclose(f);
    big_dir=false;
    pack_source=pack;
    text_directory_ui_init(NULL);
    assert(language_available() && !language_french() && !saves);
    key(DOWN);
    char before[35];
    strcpy(before,selected);
    usb=true;
    key('l'<<8|1);
    assert(!saves);
    usb=false;
    key('l'<<8|1);
    assert(!strcmp(pref,"fr\n") && language_french() && saves==1 && !strcmp(before,selected));
    assert(strstr(status,"Examiner") && arrows);
    help_title=bios_source=false;
    key(0x8101);
    assert(help_title && bios_source);
    key(0x1b01);
    assert(!strcmp(before,selected) && strstr(status,"Examiner"));
    key('l'<<8|2);
    key('l'<<8|3);
    assert(saves==1);
    f4_seen=f4_info=false;
    push(PRESS_F4); push(0); key(ESCAPE);
    assert(f4_seen && f4_info && !strcmp(status,"Mise \xe0 jour annul\xe9""e"));
    missing_bios=true;
    key(PRESS_F4);
    assert(!strcmp(status,"SD sans UPDATE.PCR. Aide par F1"));
    missing_bios=false;
    push(PRESS_ENTER); key(ESCAPE);
    assert(!strcmp(status,"Changement annul\xe9") && saves==1);
    assert(strstr(page,"A: sera restaur\xe9 depuis la SD."));
    text_directory_ui_init(NULL);
    assert(language_french() && !strcmp(selected,"[OS actuel]"));
    assert(!strcmp(tr("BIOS updated"),"BIOS mis \xe0 jour"));
    assert(!strcmp(tr_fit("Unknown",1),"Unknown"));
    deny_language_write=true;
    key('L'<<8|1);
    assert(language_french() && saves==1 && strstr(status,"Langue non"));
    deny_language_write=false;
    /* A stale release, missing line, unknown key or too-wide field must
     * not leave an English message inside a French confirmation. */
    char stale[sizeof pack],bad_key[sizeof pack],too_long[sizeof pack],incomplete[sizeof pack];
    strcpy(stale,pack);
    stale[6]='1';
    strcpy(bad_key,pack);
    *strstr(bad_key,"Restore A: from this SD card.")='X';
    strcpy(too_long,pack);
    char *field=strstr(too_long,"KB=Ko");
    memmove(field+6,field+5,strlen(field+5)+1);
    field[5]='o';
    strcpy(incomplete,pack);
    strcpy(strstr(incomplete,"Check LCD brightness="),"END\n");
    char *bad[]={NULL,"",stale,bad_key,too_long,incomplete,"PCMENU2 fr\nRun=Lancer\n",
                 "PCMENU2 fr\nRun=x\nRun=y\nEND", "PCMENU2 fr\nx=\xc3\nEND",
                 "PCMENU2 fr\nx=\x1b\nEND","PCMENU2 fr\nx=0123456789012345678901234567890123\nEND"};
    for (unsigned i=0;i<sizeof bad/sizeof bad[0];i++) {
        pack_source=bad[i];
        text_directory_ui_init(NULL);
        key('l'<<8|1);
        assert(!language_french() && !language_available() && !strcmp(pref,"fr\n") && saves==1);
    }
    pack_source=pack;
    text_directory_ui_init(NULL);
    assert(language_french());
    key('L'<<8|1);
    assert(!language_french() && saves==2 && !strcmp(pref,"en\n"));
    text_directory_ui_init(NULL);
    assert(language_available() && !language_french() && saves==2);

    watchdog.scratch[0]=42;
    watchdog.scratch[1]=7;
    watchdog.scratch[2]=8;
    language_discard();
    assert(watchdog.scratch[1]==7 && watchdog.scratch[2]==8);
    language_send(true);
    assert(watchdog.scratch[1]==0x50434c31 && watchdog.scratch[2]==0x4c316672);
    language_send(false);
    assert(watchdog.scratch[1]==0x50434c31 && watchdog.scratch[2]==0x4c31656e);
    language_discard();
    assert(!watchdog.scratch[1] && !watchdog.scratch[2] && watchdog.scratch[0]==42);
    puts("PCLANG1, French menu, F4, switch, SD fallback, write error, key repeat and USB OK");
}

static void test_lighting(void) {
    usb=controller_recovery=false;
    ready=inserted=true;
    lcd=192; kbd=128;
    *setting=0;
    lighting_start(true);
    assert(lcd==16 && !kbd && !lcd_writes);
    lcd=96; sleep_ms(200); lighting_poll(false);
    lcd=0; sleep_ms(1600); lighting_poll(false);
    assert(!lcd && lcd_writes==1 && !strcmp(setting,"096\n"));
    unsigned before=switches;
    key(PRESS_ENTER);
    assert(lcd==96 && switches==before);
    lcd=0;
    kbd=64;
    assert(!lighting_confirm() && lcd==96 && kbd==64 && lighting_confirm());
    lcd=0;
    lighting_start(true);
    assert(lcd==96 && !kbd);
    lcd=80; usb=true; lighting_poll(true);
    assert(lcd_writes==1);
    usb=false; lighting_poll(true);
    assert(lcd_writes==2 && !strcmp(setting,"080\n"));
    lcd=0; lighting_poll(true);
    assert(!lcd && lcd_writes==2);
    strcpy(setting,"000\n");
    lighting_start(true); assert(lcd==16);
    strcpy(setting,"016x");
    lighting_start(true); assert(lcd==16 && lcd_writes==2);
    lcd=224; kbd=32; controller_recovery=true;
    lighting_start(true); assert(lcd==224 && kbd==32);
    puts("LCD last visible, zero, restart, keyboard, USB, recovery and invalid preferences OK");
}

int main(void) {
    keypad_init();
    test_prompt();
    test_deadline();
    test_menu();
    test_f4();
    test_help();
    test_removal();
    test_language();
    test_lighting();
    assert(!count);
    printf("RP%s: confirmation, 30..1 s, 29999/30000/30001 ms, keyboard, SD removal, menu, F4 Esc OK\n",
           PICO_RP2040?"2040":"2350");
    return 0;
}
