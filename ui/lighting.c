/* Menu preference only. The BIOS owns the Alt shortcuts, so sample its
 * last visible LCD setting rather than intercepting keyboard events. */
#include "lighting.h"
#include "controller/update.h"
#include "text_directory_ui.h"
#include "swap.h"
#include "ff.h"
#include "usb_msc.h"
#include "tusb.h"

#define PREF "/UF2Loader/LCD.TXT"
static bool active, failed;
static unsigned saved, visible;
static uint32_t sampled, changed;

static bool available(void) {
    return os_online() && !usb_msc_is_mounted() && !tud_mounted();
}
static bool valid(int v) { return v>=16 && v<=240 && !(v%16); }

static int load_level(void) {
    FIL f;
    char s[4];
    UINT n=0;
    if (f_open(&f,PREF,FA_READ)!=FR_OK) return 0;
    bool ok=f_size(&f)==4 && f_read(&f,s,sizeof s,&n)==FR_OK && n==sizeof s;
    if (f_close(&f)!=FR_OK || !ok || s[3]!='\n') return 0;
    int v=0;
    for (unsigned i=0;i<3;i++) {
        if (s[i]<'0' || s[i]>'9') return 0;
        v=v*10+s[i]-'0';
    }
    return valid(v) ? v : 0;
}
static bool save_level(int v) {
    FIL f;
    char s[4]={'0'+v/100,'0'+v/10%10,'0'+v%10,'\n'};
    UINT n=0;
    if (!valid(v) || !available() || f_open(&f,PREF,FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK)
        return false;
    bool ok=f_write(&f,s,sizeof s,&n)==FR_OK && n==sizeof s && f_sync(&f)==FR_OK;
    return f_close(&f)==FR_OK && ok && available() && load_level()==v;
}
void lighting_start(bool reset_keyboard) {
    active=failed=false;
    if (controller_in_recovery()) return;
    if (reset_keyboard) controller_light(10,0);
    int level=available() ? load_level() : 0;
    saved=visible=level ? level : 16;
    active=controller_light(5,visible)==(int)visible;
    sampled=ui_millis();
}
void lighting_poll(bool leaving) {
    uint32_t now=ui_millis();
    if (!active || (!leaving && now-sampled<150) || !available()) return;
    sampled=now;
    int v=controller_light(5,-1);
    if (valid(v) && visible!=(unsigned)v) {
        visible=v;
        changed=now;
        failed=false;
    }
    if (visible!=saved && !failed && (leaving || now-changed>=1500)) {
        if (save_level(visible)) saved=visible;
        else {
            failed=true; /* avoid a write loop on a read-only or full card */
            text_directory_ui_set_status("LCD setting not saved");
        }
    }
}
/* Never approve a destructive operation on an intentionally dark LCD. */
bool lighting_visible(void) {
    if (!active) return true;
    int v=controller_light(5,-1);
    return v>0 || (!v && controller_light(5,visible)>0);
}

bool lighting_confirm(void) {
    if (!active || controller_light(5,-1)>0) return true;
    lighting_visible();
    return false; /* consume a key pressed in the dark */
}
