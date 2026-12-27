/* The menu runs from SRAM. Read the optional UTF-8 pack once at mount.
 * Never reopen it during a switch, a BIOS update or USB mass storage. */
#include "language.h"
#include "ff.h"
#include <string.h>
#include <stdint.h>

#define PREF "/UF2Loader/LANG.TXT"
static bool french, available;
static char text[12288];

/* Accept the whole pack or use English throughout. Validate even the
 * fields that only appear during recovery before making L available. */
static const struct { const char *english; uint8_t columns; } catalog[] = {
#include "catalog.inc"
};
enum { MESSAGES=sizeof catalog/sizeof catalog[0] };
static uint16_t offsets[MESSAGES];

static unsigned find_message(const char *key)
{
    unsigned lo=0, hi=MESSAGES;
    while (lo<hi) {
        unsigned i=(lo+hi)/2;
        int order=strcmp(key,catalog[i].english);
        if (!order) return i;
        if (order<0) hi=i;
        else lo=i+1;
    }
    return MESSAGES;
}

const char *tr_fit(const char *english, unsigned columns)
{
    if (!french) return english;
    unsigned i=find_message(english);
    if (i==MESSAGES) return english; /* formatted text */
    const char *s=text+offsets[i];
    return strlen(s)<=columns ? s : english;
}

/* Exactly one display cell per letter. Reject unprintable text, unsupported
 * glyphs and malformed UTF-8. Translations are data, never printf formats. */
static bool decode(char *s, unsigned columns)
{
    const unsigned char *src=(const unsigned char *)s;
    unsigned n=0;
    while (*src) {
        unsigned c=*src++;
        if (c==0xc3) {
            unsigned tail=*src++;
            if (tail<0x80 || tail>0xbf) return false;
            c=tail+0x40;
            switch (c) {
            case 0xc9: case 0xe0: case 0xe2: case 0xe7: case 0xe8: case 0xe9:
            case 0xea: case 0xee: case 0xf4: case 0xf9: case 0xfb: break;
            default: return false;
            }
        } else if (c<32 || c>126) return false;
        if (n==columns) return false;
        s[n++]=(char)c;
    }
    s[n]=0;
    return n!=0;
}

static bool parse(void)
{
    memset(offsets,0,sizeof offsets);
    unsigned count=0;
    char *p=text;
    bool header=true;
    while (*p) {
        char *line=p;
        p=strchr(line,'\n');
        if (p) *p++=0;
        else p=line+strlen(line);
        size_t n=strlen(line);
        if (n && line[n-1]=='\r') line[--n]=0;
        if (header) {
            if (strcmp(line,"PCMENU2 fr")) return false;
            header=false;
            continue;
        }
        if (!strcmp(line,"END")) return !*p && count==MESSAGES;
        char *v=strchr(line,'=');
        if (!v || v==line) return false;
        *v++=0;
        unsigned i=find_message(line);
        if (i==MESSAGES || offsets[i] || !decode(v,catalog[i].columns)) return false;
        offsets[i]=v-text;
        count++;
    }
    return false;
}

static bool read_file(const char *name,char *dst,UINT capacity)
{
    FIL file;
    if (f_open(&file,name,FA_READ)!=FR_OK) return false;
    UINT n=0;
    bool ok=f_size(&file)<capacity && f_read(&file,dst,capacity,&n)==FR_OK &&
            n==f_size(&file) && n<capacity && !memchr(dst,0,n);
    if (f_close(&file)!=FR_OK || !ok) return false;
    dst[n]=0;
    return true;
}

void language_load(void)
{
    french=false;
    available=read_file(LANGUAGE_PACK,text,sizeof text) && parse();
    if (!available) return;
    char setting[5];
    french=read_file(PREF,setting,sizeof setting) && !strcmp(setting,"fr\n");
}

bool language_available(void) { return available; }
bool language_french(void) { return french; }

bool language_toggle(void)
{
    if (!available) return false;
    const char *value=french ? "en\n" : "fr\n";
    FIL file;
    if (f_open(&file,PREF,FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK) return false;
    UINT n=0;
    bool ok=f_write(&file,value,3,&n)==FR_OK && n==3 && f_sync(&file)==FR_OK;
    if (f_close(&file)!=FR_OK || !ok) return false;
    char setting[5];
    if (!read_file(PREF,setting,sizeof setting) || strcmp(setting,value)) return false;
    french=!french;
    return true;
}
