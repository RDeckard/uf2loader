/* RAM-only update page for the RP2040 and RP2350 SD menus. Stage3 can independently request recovery. */
#include "key_event.h"
#include "language.h"
#include "lighting.h"
#include "lcdspi.h"
#include "ff.h"
#include "ui.h"
#include "text_directory_ui.h"
#include "usb_msc.h"
#include "tusb.h"
#include "update.h"
#include "menu_core.h"

static bool recovery_page, rescue_file;
static struct { int version, features, capacity, reason, error, trial, power; } diag;
#define IO_LIMIT_US 80000u
#define ACTIVE_PROBE 0x01c1u
#define RESCUE_PROBE 0x81c1u
/* Optional. The current BIOS advertises the resident extension. The new
 * image independently declares a warm entry in its CRC-covered trailer. */
#define CAP_REG 0x17u
#define LIVE_CAP 0x0217
#define SESSION 0x6eu
#define RETURN_MENU 0xb5u
#define LIVE_TAG 0x324d4350u
static FIL file;
static uint8_t sector[512];

static bool send_bytes(const uint8_t *p, unsigned n)
{
  return i2c_write_timeout_us(I2C_KBD_MOD, I2C_KBD_ADDR, p, n, false, IO_LIMIT_US) == (int)n;
}
static bool command(uint8_t arg)
{
  const uint8_t msg[] = {CONTROL,arg};
  return send_bytes(msg, sizeof msg);
}
static bool query(uint8_t reg, uint8_t *p, unsigned n)
{
  if (!send_bytes(&reg, 1)) return false;
  sleep_us(300);
  return i2c_read_timeout_us(I2C_KBD_MOD, I2C_KBD_ADDR, p, n, false, IO_LIMIT_US) == (int)n;
}
static int info(uint8_t reg)
{
  uint8_t p[2];
  return query(reg,p,2) ? get16(p) : -1;
}
void controller_cancel_registration(void)
{
  /* 0x14 is also used by the BIOS recovery loader (0x1041). */
  const uint8_t cancel[]={0x94,0x64};
  if (info(0x14)==0xd914) send_bytes(cancel,sizeof cancel);
}
bool controller_in_recovery(void)
{
  return info(PROBE_REG)==RESCUE_PROBE;
}
static void raw_line(int y, int color, const char *s)
{
  lcd_set_cursor(28,y);
  lcd_print_string_color((char *)s,color,BLACK);
}
static void line(int y, int color, const char *s)
{
  raw_line(y,color,tr(s));
}
static void version(int y,const char *label, unsigned v)
{
  char s[34];
  int width=language_french()?10:9;
  label=tr_fit(label,width);
  if (!v) snprintf(s,sizeof s,"%-*s    %s",width,label,tr_fit("Unavailable",18));
  else snprintf(s,sizeof s,"%-*s    %u.%u RD%u",width,label,v>>12,(v>>8)&15,v&255);
  raw_line(y,WHITE,s);
}
/* The legacy resident returns zero for unknown selectors. Require the
 * register echo before using an optional diagnostic. */
static int detail(unsigned reg)
{
  int v=info(reg);
  return v>=0 && (v&255)==(int)reg ? v>>8 : -1;
}
int controller_light(unsigned reg,int value)
{
  if (value>=0) {
    const uint8_t msg[]={0x80|reg,value};
    if (!send_bytes(msg,sizeof msg)) return -1;
    sleep_us(1000);
  }
  return detail(reg);
}
static void diagnostics(void)
{
  diag.version=detail(0x18);
  if (diag.version<3) return;
  diag.features=detail(0x19);
  diag.capacity=detail(0x1a);
  diag.reason=detail(0x1b);
  diag.error=detail(0x1c);
  diag.trial=detail(0x1d);
  diag.power=detail(0x1e);
}
#include "previous.h"
static const char *fault_message(int code)
{
  switch (code) {
    case 1:return "BIOS transfer interrupted";
    case 2:return "BIOS erase failed";
    case 3:return "BIOS write failed";
    case 4:return "BIOS verification failed";
    case 5:return "Charge before updating BIOS";
    case 6:return "BIOS request expired";
    case 7:return "Boot marker failed";
    case 8:return "Battery reading lost";
    case 9:return "BIOS backup failed";
    case 10:return "Internal restore failed";
    default:return NULL;
  }
}
static void recovery_info(void)
{
  char s[34];
  if (diag.version<3) {
    line(129,YELLOW,"BIOS recovery");
    line(153,WHITE,"Keep power connected.");
    line(181,CYAN,"Release, then press Enter.");
    return;
  }
  snprintf(s,sizeof s,"%s v%d    %d KiB",tr_fit("Resident",12),diag.version,diag.capacity);
  raw_line(126,CYAN,s);
  const char *why=diag.reason==3 ? "BIOS startup not confirmed" :
                  diag.reason==2 ? "No valid BIOS installed" :
                  diag.reason==1 ? "Manual recovery" : "BIOS maintenance";
  line(147,YELLOW,why);
  const char *last=fault_message(diag.error);
  if (last) line(167,YELLOW,last);
  else if (selected_copy>=0) line(167,WHITE,"Previous BIOS from SD");
  else if (!rescue_file) line(167,WHITE,"Using UPDATE.PCR");
  else if (diag.trial==3) line(167,WHITE,"Last BIOS startup confirmed");
  else if (diag.trial==0) line(167,WHITE,"Startup check unavailable");
  if (diag.power>=0 && diag.power<=100) {
    snprintf(s,sizeof s,"%s %d%%",tr_fit("Battery",20),diag.power);
    raw_line(194,WHITE,s);
  } else if (diag.power==254) line(194,WHITE,"USB power only");
  else line(194,YELLOW,"Battery unknown. Connect USB-C");
  line(218,WHITE,diag.power==255?"Hold Enter for 2 seconds.":"Keep power connected.");
}
static void page(int installed_version, bool preview, bool live)
{
  draw_rect_spi(20,20,299,299,BLACK);
  line(28,CYAN,"Mainboard BIOS (STM32)");
  if (!recovery_page) line(44,WHITE,"Keyboard and power control");
  draw_rect_spi(28,60,291,60,WHITE);
  version(68,"Current",installed_version);
  version(84,selected_copy>=0?"Previous":rescue_file?"Rescue":"Available",get16(ui.cache+6));
  char source[34];
  const char *path=selected_copy>=0 ? paths[selected_copy] : rescue_file ? RESCUE_PATH : IMAGE_PATH;
  snprintf(source,sizeof source,"SD:%s",path);
  raw_line(106,CYAN,source);
  if (!recovery_page) line(124,WHITE,"Copy new versions from a PC.");
  if (live) {
    line(169,YELLOW,"Keep power connected.");
  } else if (preview) {
    line(166,WHITE,"Next: confirm the update.");
    line(187,WHITE,"The display will brighten.");
    line(208,WHITE,"Keep power connected.");
  } else if (recovery_page) {
    recovery_info();
  } else {
    line(143,YELLOW,"Keep power connected.");
    line(160,WHITE,"The PicoCalc will restart.");
    line(177,CYAN,"Release, then press Enter.");
    if (installed_version) line(194,WHITE,"Esc cancels and restarts.");
  }
  draw_rect_spi(28,252,291,252,WHITE);
  if (live)
    line(268,CYAN,get16(ui.cache+6)==installed_version ?
         "Enter  Reinstall    Esc  Back" : "Enter  Update       Esc  Back");
  else if (preview)
    line(268,CYAN,"Enter  Continue     Esc  Back");
  else if (recovery_page && rescue_file)
    line(268,CYAN,"Enter  Restore      Esc  Back");
  else if (get16(ui.cache+6)==installed_version)
    line(268,CYAN,"Enter  Reinstall    Esc  Cancel");
  else
    line(268,CYAN,"Enter  Update       Esc  Cancel");
}
static void progress(unsigned percent)
{
  char msg[34];
  snprintf(msg,sizeof msg,"%-23s%3u%%",tr_fit("Writing BIOS",22),percent);
  raw_line(198,WHITE,msg);
  if (percent) draw_rect_spi(28,225,27+264*percent/100,232,CYAN);
}

/* Read once into SRAM, then compare the card again on Enter.
 * Never reopen the file or service an MSC transfer during programming. */
static const char *read_image(bool compare)
{
  if (!sd_card_inserted()) return compare?"SD removed. No update":"Insert SD card";
  if (selected_copy>=0) return read_previous(compare);
  FRESULT r=f_open(&file,rescue_file?RESCUE_PATH:IMAGE_PATH,FA_READ);
  /* Fallback only for a missing rescue file. A bad or swapped file must
     never silently change which image the user approved. */
  if (rescue_file && !compare && r==FR_NO_FILE) {
    rescue_file=false;
    r=f_open(&file,IMAGE_PATH,FA_READ);
  }
  if (r==FR_NO_FILE || r==FR_NO_PATH) return recovery_page ? "BIOS update file missing" : "No UPDATE.PCR on SD. See F1 Help";
  if (r!=FR_OK) return "Cannot read BIOS update";
  const char *error=NULL;
  unsigned offset=0;
  for (;;) {
    UINT n=0;
    if (!sd_card_inserted() || f_read(&file,sector,sizeof sector,&n)!=FR_OK ||
        n>sizeof sector) { error="Cannot read BIOS update"; break; }
    if (!n) break;
    if (compare) {
      if (n>ui.used-offset || !equal(ui.cache+offset,sector,n)) {
        error="Update changed. Try F4 again";
        break;
      }
    } else if (sd_chunk(sector,n,1)!=LOADING) {
      error="BIOS update too large";
      break;
    }
    offset+=n;
  }
  if (f_close(&file)!=FR_OK || !sd_card_inserted()) return "SD card read failed";
  if (error) return error;
  if (compare) return offset==ui.used ? NULL : "Update changed. Try F4 again";
  return sd_close(true)==OFFERING ? NULL :
         (rescue_file?"Invalid RESCUE.PCR":"Invalid BIOS update");
}

static bool exchange(void)
{
  uint8_t packet[FRAME], status[STATUS];
  while (next_frame(packet)) {
    if (!send_bytes(packet,FRAME)) { sleep_ms(20); continue; }
    /* Leave time for the F1 to erase pages and check the final image. */
    if (packet[0]==FINISH) sleep_ms(1800);
    else if (packet[0]==BLOCK && (ui.seq-1)%(PAGE/DATA)==0) sleep_ms(100);
    else sleep_us(900);
    for (;;) {
      unsigned rc=on_reply(status,query(STATE_REG,status,STATUS) ? STATUS : 0);
      if (rc==2) return true;
      if (rc==3) return false;
      if (!rc) break;
      sleep_ms(10);
    }
    sleep_ms(20);
  }
  return false;
}
static bool ready(void)
{
  uint8_t s[STATUS];
  return query(STATE_REG,s,sizeof s) && s[0]==0xc1 && s[1]==READY &&
         get16(s+2)==1 && get32(s+4)==get32(ui.cache+20) && get32(s+12)==crc32(s,12);
}
static const char *confirm(bool live)
{
  unsigned start=ui_millis(), shown=0;
  for (unsigned i=0;i<520;i++) {
    if (live || recovery_page) {
      unsigned elapsed=ui_millis()-start;
      if (elapsed>=10000u) return "Update timed out";
      unsigned remaining=10-elapsed/1000;
      if (remaining!=shown) {
        char text[32];
        snprintf(text,sizeof text,"%s %2u s",tr_fit("Back to menu in",24),remaining);
        int y=recovery_page?235:213;
        draw_rect_spi(28,y-1,275,y+12,BLACK);
        raw_line(y,WHITE,text);
        shown=remaining;
      }
    }
    if (!sd_card_inserted()) return "SD removed. No update";
    int key=info(FIFO_REG);
    if (live && key<0) return "Cannot read BIOS keyboard";
    if (live && ui_millis()-start>=10000u) return "Update timed out";
    if (key==(ESC<<8|1) || key==0x1b01) return "Update cancelled";
    if (recovery_page && diag.version>=3 && !(i%10)) {
      int fault=detail(0x1c);
      if (fault==5) return "Charge before updating BIOS";
      if (fault==8) return "Power changed. Retry F4";
    }
    if (key==(ENTER<<8|1)) {
      if (!ready()) return "Confirm again with F4";
      const char *error=read_image(true);
      if (error) return error;
      if (menu_key(ENTER,1,usb_msc_is_mounted())!=UPDATING) return "Update cancelled";
      if (!ready()) return "Confirmation expired";
      return NULL;
    }
    sleep_ms(20);
  }
  return "Update timed out";
}
/* Stay with the running BIOS while browsing. No change to power, PWM,
 * keyboard mode or flash on Escape. The subsequent resident still needs
 * a fresh physical press after release, even if Enter was held here. */
static const char *preview_update(int installed)
{
  page(installed,true,false);
  for (unsigned i=0;i<1200;i++) {
    if (!sd_card_inserted()) return "SD removed. No update";
    int key=info(FIFO_REG);
    if (key<0) return "Cannot read BIOS keyboard";
    if (key==(ESC<<8|1) || key==0x1b01) return "Update cancelled";
    if (key==(ENTER<<8|1)) return lighting_confirm() ? NULL : "Update cancelled";
    sleep_ms(20);
  }
  return "Update cancelled";
}
static const char *check_battery(void)
{
  int battery=info(0x0b);
  if (battery<0 || (battery&255)!=0x0b) return "Cannot read battery";
  unsigned level=(battery>>8)&127;
  return level<=20 || level>100 ? "Charge before updating BIOS" : NULL;
}
static bool live_image(void)
{
  return ui.used>=HEADER+8 && get32(ui.cache+ui.used-8)==LIVE_TAG &&
         get32(ui.cache+ui.used-4)==~LIVE_TAG;
}
/* Do not reset the Pico to get back to a menu it is already executing.
 * Poll the BIOS itself. A lost final acknowledgement is not proof of failure. */
static const char *return_live(const char *error,unsigned version)
{
  i2c_set_baudrate(I2C_KBD_MOD,I2C_KBD_SPEED);
  if (error) command(CANCEL);
  command(RETURN_MENU);
  for (unsigned i=0;i<30;i++) {
    sleep_ms(100);
    int id=info(PROBE_REG);
    if (id==ACTIVE_PROBE && info(VERSION_REG)==(int)version)
      return error?error:"BIOS updated";
    if (id==RESCUE_PROBE && i==12) {
      if (error) command(CANCEL);
      command(RETURN_MENU);
    }
  }
  return "Check BIOS. Restart manually";
}
static const char *run_update(void)
{
  int id=info(PROBE_REG);
  if (id!=ACTIVE_PROBE && id!=RESCUE_PROBE) return "BIOS update unavailable";
  if (id==ACTIVE_PROBE) {
    if (!lighting_visible()) return "Check LCD brightness";
    const char *battery=check_battery();
    if (battery) return battery;
  }
  int version_id=info(VERSION_REG);
  if (version_id<0 || (!version_id && id==ACTIVE_PROBE)) return "Unknown BIOS version";
  if (menu_start(F4,id,1,false)!=LOADING) return "BIOS update unavailable";
  recovery_page=(id==RESCUE_PROBE);
  rescue_file=recovery_page;
  selected_copy=-1;
  if (recovery_page && detail(0x18)>=4 && detail(0x1a)==64) {
    struct archive_info a={0};
    selected_copy=newest(&a,false);
    if (selected_copy < -1) return "Check BIOS backup on SD";
    selected_generation=a.gen;
  }
  const char *error=read_image(false);
  if (error) return error;
  bool live=false;
  if (id==ACTIVE_PROBE) {
    live=live_image() && info(CAP_REG)==LIVE_CAP;
    if (!live) {
      error=preview_update(version_id);
      if (error) return error;
    }
    if (!sd_card_inserted()) return "SD removed. No update";
    error=check_battery();
    if (error) return error;
    if (info(PROBE_REG)!=ACTIVE_PROBE || info(VERSION_REG)!=version_id)
      return "BIOS changed. Try F4 again";
    if (!command(live ? SESSION : ENTER_LOADER)) return "No BIOS handover";
    bool found=false;
    for (unsigned i=0;i<30 && !found;i++) {
      sleep_ms(60);
      found=controller_in_recovery();
    }
    if (!found) return "BIOS not responding";
  }
  if (live && info(CAP_REG)!=LIVE_CAP)
    return return_live("BIOS mode changed",version_id);
  if (info(0x14)!=0x1041)
    return live ? return_live("Unsupported STM32 device",version_id) : "Unsupported STM32 device";
  if (!command(CANCEL))
    return live ? return_live("No BIOS response",version_id) : "No BIOS response";
  if (recovery_page) {
    diagnostics();
    if (diag.version>=3) {
      if (diag.features<0 || !(diag.features&4) || diag.power<0 ||
          (diag.power>100 && diag.power<254)) return "Cannot read rescue power";
      if (diag.power<=20) return "Charge before updating BIOS";
    }
  }
  page(version_id,false,live);
  /* The resident requires a release followed by a physical Enter; no
     command or replayed packet can arm it. Discard any old FIFO event. */
  info(FIFO_REG);
  if (!exchange()) error="Image rejected. Try F4 again";
  else {
    if (recovery_page && diag.version>=3) {
      int level=detail(0x1e);
      if (level<0 || (level>100 && level<254)) error="Cannot read rescue power";
      else if (level<=20) error="Charge before updating BIOS";
      else if ((diag.power==255)!=(level==255)) error="Power changed. Retry F4";
    }
    if (!error) error=confirm(live);
  }
  if (!error && !recovery_page) {
    int revision=detail(0x18);
    if (revision>=4) {
      int mode=detail(SNAP_MODE);
      int size=detail(0x1a);
      if ((mode!=1 || size!=128) && (mode!=2 || size!=64))
        error="Cannot confirm backup mode";
      else {
        draw_rect_spi(20,122,299,299,BLACK);
        line(165,WHITE,mode==1?"Saving BIOS internally...":"Saving BIOS to SD...");
        line(210,YELLOW,"Do not turn off.");
        i2c_set_baudrate(I2C_KBD_MOD,100000);
        if (!save_previous(mode) || !local_sd() || !ready())
          error=mode==1?"Backup failed. No update":"Check SD. No BIOS update";
      }
    } else if (revision<0 && info(0x18)!=0) error="Cannot check resident";
  }
  if (error) {
    if (live) return return_live(error,version_id);
    command(CANCEL);
    if (version_id && !recovery_page) {
      line(219,YELLOW,error);
      sleep_ms(1000);
      command(RESTART);
    }
    return error;
  }
  draw_rect_spi(20,122,299,299,BLACK);
  line(265,YELLOW,"Do not turn off.");
  unsigned last=0;
  progress(0);
  /* Faster transfers are confined to the resident. No USB polling or
     SD access here. Reads and writes have deadlines and bounded retries. */
  i2c_set_baudrate(I2C_KBD_MOD,100000);
  while (view()==UPDATING) {
    if (!exchange()) {
      /* Before the first erase a bus failure can still return safely.
       * Never jump into a partial application or claim an unverified success. */
      const char *why=fault_message(detail(0x1c));
      if (live) {
        i2c_set_baudrate(I2C_KBD_MOD,I2C_KBD_SPEED);
        if (info(VERSION_REG)==version_id && ui.seq==1)
          return return_live("Transfer failed. No update",version_id);
        return why?why:"Check BIOS. Retry F4";
      }
      return why?why:"Transfer failed. Try F4 again";
    }
    unsigned percent=(ui.seq-1)*DATA*100/(ui.used-HEADER);
    if (percent>=last+2 && percent<100) { progress(percent); last=percent; }
  }
  if (view()!=COMPLETE || info(VERSION_REG)!=get16(ui.cache+6))
    return "Could not verify BIOS";
  progress(100);
  draw_rect_spi(20,253,299,299,BLACK);
  if (live) {
    line(265,GREEN,"BIOS verified");
    sleep_ms(650);
    return return_live(NULL,get16(ui.cache+6));
  }
  line(265,GREEN,"Verified. Restarting...");
  sleep_ms(1200);
  if (!command(RESTART)) return "Verified. Restart manually";
  sleep_ms(1500);
  /* External power may keep the Pico running through the controller
   * reset. In this case the caller can redraw the main menu directly. */
  i2c_set_baudrate(I2C_KBD_MOD,I2C_KBD_SPEED);
  if (info(PROBE_REG)==ACTIVE_PROBE && info(VERSION_REG)==get16(ui.cache+6))
    return "BIOS updated";
  return "Verified. Restart manually";
}
const char *controller_update(void)
{
  tud_task();
  if (usb_msc_is_mounted() || tud_mounted()) return "Disconnect USB storage first";
  if (!sd_card_inserted()) return "Insert SD card";
  usb_msc_stop();
  const char *result=run_update();
  i2c_set_baudrate(I2C_KBD_MOD,I2C_KBD_SPEED);
  tud_connect();
  return result;
}
