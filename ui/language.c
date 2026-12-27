/* The menu runs from SRAM. Read the optional UTF-8 pack once at mount.
 * Never reopen it during a switch, a BIOS update or USB mass storage. */
#include "language.h"
#include "ff.h"
#include <string.h>
#include <stdint.h>

#define PACK "/UF2Loader/i18n.fr.txt"
#define PREF "/UF2Loader/LANG.TXT"
static bool french;
static char text[11264];
static struct { uint16_t key, value; } rows[224];
static unsigned count;

static const char *lookup(const char *key)
{
    for (unsigned i=0;i<count;i++)
        if (!strcmp(text+rows[i].key,key)) return text+rows[i].value;
    return NULL;
}

const char *tr_fit(const char *english, unsigned columns)
{
    const char *s=french ? lookup(english) : NULL;
    return s && strlen(s)<=columns ? s : english;
}

/* Exactly one display cell per letter. Reject unprintable text, unsupported
 * glyphs and malformed UTF-8. Translations are data, never printf formats. */
static bool decode(char *s)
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
        if (n==33) return false;
        s[n++]=(char)c;
    }
    s[n]=0;
    return n!=0;
}

static bool parse(void)
{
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
            if (strcmp(line,"PCMENU1 fr")) return false;
            header=false;
            continue;
        }
        if (!strcmp(line,"END")) return !*p && count>0;
        char *v=strchr(line,'=');
        if (!v || v==line || count>=sizeof rows/sizeof rows[0]) return false;
        *v++=0;
        for (const char *k=line;*k;k++) if (*k<32 || *k>126) return false;
        if (lookup(line) || !decode(v)) return false;
        rows[count].key=line-text;
        rows[count++].value=v-text;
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
    count=0;
    french=false;
    if (!read_file(PACK,text,sizeof text) || !parse()) {
        count=0;
        return;
    }
    char setting[5];
    french=read_file(PREF,setting,sizeof setting) && !strcmp(setting,"fr\n");
}

bool language_available(void) { return count>0; }
bool language_french(void) { return french; }

bool language_toggle(void)
{
    if (!count) return false;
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
