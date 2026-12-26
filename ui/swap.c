/* Protected SD menu. Only this file decides what may be erased. All offsets
 * are relative to the application mapping (including on RP2350). */
#include "swap.h"
#include "ff.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define ROOT "/UF2Loader/"
#define XIP 0x10000000u
#define BLOCK 512u
#define CRC(record) crc(0, &(record), offsetof(__typeof__(record), check))
#define REJECT_UNLESS(cond, error) do { if (!(cond)) return error; } while (0)

typedef struct {
    uint32_t length, code, file;
} image_t;

/* PCVOL1 lives in a normal, contiguous UF2 page. No filesystem parsing. */
typedef struct {
    uint32_t start, end, abi;
    uint8_t id[16];
} volume_t;
typedef struct {
    char magic[8];
    uint32_t model, size, code;
    volume_t volume;
    char name[24];
    os_details_t details;
    uint8_t reserved[12];
    char tail[8];
    uint32_t check;
} declaration_t;
typedef struct {
    uint32_t magic;
    device_t device;
    uint32_t serial, declaration_crc, check;
} binding_t;
typedef struct {
    uint32_t magic, model;
    device_t device;
    volume_t volume;
    uint32_t generation, data_crc, check;
} copy_t;
typedef struct {
    uint32_t magic, model;
    device_t device;
    uint32_t serial, source_serial, action, external, unmanaged, marker;
    image_t image;
    declaration_t target;
    volume_t source;
    char owner[24], from[34], leaf[34];
    uint32_t saved, source_crc, generation, data_crc, reserved, check;
} job_t;
#define BINDING 0x32444e42u
#define COPY_V2 0x324b4250u
#define JOB_V2  0x324a5350u
#define V2_PATH ROOT "SWITCH.V2"
_Static_assert(sizeof(declaration_t)==128 && sizeof(binding_t)<=128, "PCVOL1 ABI");
_Static_assert(sizeof(job_t)<=BLOCK && sizeof(copy_t)<=BLOCK, "single sector metadata");
static job_t job, previous;
static declaration_t incoming, active;
static image_t image;
static binding_t binding;
static uint32_t live_serial;
static bool external;
static char hint[36];

static FIL file;
static device_t device;
static uint8_t sector[SECTOR_BYTES] __attribute__((aligned(4)));
static uint8_t block[BLOCK] __attribute__((aligned(4)));
static uint8_t commit[PAGE_BYTES] __attribute__((aligned(4)));
static uint32_t sectors[APP_END/SECTOR_BYTES], crc_table[256];
static uint32_t commit_offset;
static char filename[34];

static void init_crc(void) {
    for (unsigned i=0;i<256;i++) {
        uint32_t v=i;
        for (int j=0;j<8;j++) v=(v>>1)^(0xedb88320u & (0u-(v&1u)));
        crc_table[i]=v;
    }
}

static uint32_t crc(uint32_t c, const void *buf, size_t n) {
    const uint8_t *p=buf;
    c=~c;
    while (n--) c=(c>>8)^crc_table[(c^*p++)&255];
    return ~c;
}

static uint32_t word(const void *p) {
    uint32_t n;
    memcpy(&n,p,sizeof n);
    return n;
}

static bool all(const void *buf, unsigned n, uint8_t value) {
    const uint8_t *p=buf;
    while (n--) if (*p++!=value) return false;
    return true;
}

static bool same_card(void) {
    uint8_t cid[16];
    return os_online() && os_card(cid) && !memcmp(cid,device.card,sizeof cid);
}

static bool read_bytes(void *buf, UINT n) {
    UINT got=0;
    return os_online() && f_read(&file,buf,n,&got)==FR_OK && got==n;
}

static bool write_bytes(const void *buf, UINT n) {
    UINT put=0;
    return os_online() && f_write(&file,buf,n,&put)==FR_OK && put==n;
}

static bool finish(bool ok) {
    /* Never try to flush pending FAT metadata to a reinserted card. */
    if (!os_online()) return false;
    return f_close(&file)==FR_OK && ok && os_online();
}

static bool read_record(const char *path, void *record, UINT size) {
    if (!os_online() || f_open(&file,path,FA_READ)!=FR_OK) return false;
    return finish(f_size(&file)==size && read_bytes(record,size));
}

static bool absent(const char *path) {
    FRESULT r=f_stat(path,NULL);
    return r==FR_NO_FILE || r==FR_NO_PATH;
}

bool os_bootable(void) {
#if PICO_RP2040
    return word(os_flash+ACCEPT)==SEAL && word(os_flash+ACCEPT+4)==XIP+APP_END;
#else
    /* ROM looks for IMAGE_DEF in the first 4 KiB. An external build
     * need not put it at the SDK offset used by the four packaged OSes. */
    if (word(os_flash+ACCEPT)==SEAL) return true;
    for (unsigned i=0;i+20<=SECTOR_BYTES;i+=4)
        if (word(os_flash+i)==SEAL && (word(os_flash+i+4)&0xffff)==0x0142) return true;
    return false;
#endif
}

/* The resident writes its own boot2 and 28-byte vector gap on the RP2040.
 * For a pending install, substitute the final RP2350 marker when verifying. */
static uint32_t code_crc_at(uint32_t size, unsigned marker) {
    (void)marker;
    memcpy(sector,os_flash,sizeof sector);
#if PICO_RP2040
    memset(sector,0,PAGE_BYTES);
    memset(sector+ACCEPT,0,28);
#else
    uint32_t magic=SEAL;
    memcpy(sector+marker,&magic,4);
#endif
    if (size<=sizeof sector) return crc(0,sector,size);
    return crc(crc(0,sector,sizeof sector),os_flash+sizeof sector,size-sizeof sector);
}

static bool erase_sector(uint32_t offset) {
    if (offset>APP_END-SECTOR_BYTES || offset%SECTOR_BYTES || !os_online()) return false;
    if (!os_erase(offset)) return false;
#if PICO_RP2040
    if (!offset) return all(os_flash,PAGE_BYTES,255);
#endif
    return all(os_flash+offset,SECTOR_BYTES,255);
}

static bool program_page(uint32_t offset,const uint8_t *data) {
    if (offset>APP_END-PAGE_BYTES || offset%PAGE_BYTES || !os_online()) return false;
    if (!all(data,PAGE_BYTES,255) && !os_program(offset,data)) return false;
    return !memcmp(os_flash+offset,data,PAGE_BYTES);
}

static bool replace_sector(uint32_t offset) {
    if (offset>APP_END-SECTOR_BYTES || offset%SECTOR_BYTES || !os_online()) return false;
    if (!memcmp(os_flash+offset,sector,sizeof sector)) return true;
    if (!erase_sector(offset)) return false;
    /* On RP2040 reprogram boot2 immediately, before checking the card again. */
    unsigned pos=0;
#if PICO_RP2040
    if (!offset) {
        if (!os_program(0,sector) || memcmp(os_flash,sector,PAGE_BYTES)) return false;
        pos=PAGE_BYTES;
        if (!all(os_flash+pos,SECTOR_BYTES-pos,255)) return false;
    }
#endif
    for (;pos<SECTOR_BYTES;pos+=PAGE_BYTES)
        if (!program_page(offset+pos,sector+pos)) return false;
    return !memcmp(os_flash+offset,sector,SECTOR_BYTES);
}

/* Accept complete flash applications in address order. Never pass a raw
 * address from the UF2 to flash operations. Derive every offset locally. */
static bool uf2_header(void) {
    return read_bytes(block,sizeof block) && word(block)==0x0a324655 &&
           word(block+4)==0x9e5d5157 && word(block+16)==PAGE_BYTES &&
           word(block+508)==0x0ab16f30;
}

#if !PICO_RP2040
/* The first sector must contain one executable RP2350 IMAGE_DEF. Its
 * start word is withheld until the last flash operation. Refuse ambiguous
 * boot blocks, non-executable images and mismatched CPU/security families. */
static bool image_def(unsigned bytes,uint32_t family) {
    unsigned at=SECTOR_BYTES, limit=bytes<SECTOR_BYTES ? bytes : SECTOR_BYTES;
    for (unsigned i=0;i<limit;i+=4) {
        if (word(sector+i)!=SEAL) continue;
        if (at!=SECTOR_BYTES) return false;
        at=i;
    }
    if (at+20>limit) return false;
    uint32_t type=word(sector+at+4);
    if ((type&0xffff)!=0x0142) return false;
    unsigned bits=type>>16;
    if ((bits&0x700f)!=0x1001) return false;
    if (family==0xe48bff59u && (bits&0x730)!=0x020) return false;
    if (family==0xe48bff5bu && (bits&0x730)!=0x010) return false;
    if (family==0xe48bff5au && (bits&0x700)!=0x100) return false;
    for (unsigned i=at+8;i+12<=limit && i+12<=at+0x180;) {
        uint32_t item=word(sector+i);
        unsigned len=(item>>8)&((item&0x80)?65535:255);
        if ((item&255)==0xff) {
            if (len!=(i-at-4)/4 || word(sector+i+8)!=0xab123579u) return false;
            commit_offset=at;
            return true;
        }
        if (!len || (item&255)==0x0a) return false;
        i+=len*4;
    }
    return false;
}
#endif

static bool valid_text(const char *s,unsigned size) {
    for (unsigned i=0;i<size;i++) {
        if (!s[i]) return i && s[i-1]!=' ' && all(s+i,size-i,0);
        if ((unsigned char)s[i]<32 || (unsigned char)s[i]>126 || (!i && s[i]==' ')) return false;
    }
    return false;
}
static bool valid_volume(const volume_t *v) {
    return !all(v->id,16,0) && !all(v->id,16,255) && v->abi &&
        !(v->start%SECTOR_BYTES) && !(v->end%SECTOR_BYTES) &&
        v->start>=SECTOR_BYTES && v->start<v->end && v->end<=APP_END;
}
static bool descriptor_marker(const uint8_t *p) {
    return !memcmp(p,"PCVOL1\r\n",8) || !memcmp(p+116,"ENDVOL1!",8) ||
           (!memcmp(p,"PCVOL",5) && !memcmp(p+116,"ENDVOL",6));
}
static bool valid_declaration(const declaration_t *d,unsigned size) {
    const volume_t *v=&d->volume;
    return !memcmp(d->magic,"PCVOL1\r\n",8) && !memcmp(d->tail,"ENDVOL1!",8) &&
        d->model==MODEL && d->size==size && size>=SECTOR_BYTES &&
        size<=APP_END-PAGE_BYTES && !(size%PAGE_BYTES) &&
        d->check==CRC(*d) && all(d->reserved,sizeof d->reserved,0) &&
        valid_text(d->name,sizeof d->name) &&
        valid_text(d->details.release,sizeof d->details.release) &&
        (all(d->details.description,sizeof d->details.description,0) ||
         valid_text(d->details.description,sizeof d->details.description)) &&
        !all(v->id,16,0) && !all(v->id,16,255) &&
        ((!v->abi && !v->start && !v->end) ||
         (valid_volume(v) && size+PAGE_BYTES<=v->start));
}

static bool first_sector(unsigned size,uint32_t family,bool recovering) {
    unsigned v=MODEL==1 ? PAGE_BYTES:0;
    uint32_t sp=word(sector+v), pc=word(sector+v+4);
    if (family!=0xe48bff5au && (sp<=0x20000000u || sp>SRAM_TOP || (sp&3) ||
        !(pc&1) || pc<=XIP+v || pc>=XIP+size)) return false;
    commit_offset=ACCEPT;
#if PICO_RP2040
    memcpy(sector,os_flash,PAGE_BYTES);
    memset(sector+ACCEPT,0,28);
    uint32_t marker[2]={SEAL,XIP+APP_END};
    memcpy(sector+ACCEPT,marker,sizeof marker);
    snprintf((char *)sector+ACCEPT+8,20,"%.19s",filename);
#else
    if (!image_def(size,family)) return false;
#endif
    memcpy(commit,sector+(commit_offset/PAGE_BYTES)*PAGE_BYTES,PAGE_BYTES);
    memset(sector+commit_offset,255,4);
    if (recovering) {
        for (unsigned i=0;i<SECTOR_BYTES;i++)
            if (os_flash[i]!=255 && os_flash[i]!=sector[i]) return false;
    }
    return true;
}

/* Probe, repeat after consent, then compare every sector BEFORE erasing it.
 * The UF2 CRC includes the unmodified metadata and any RP2350 dummy page.
 * The code CRC covers the normalized executable only. */
enum pass { PROBE, RECHECK, INSTALL };
static bool malformed;
static bool code_pass(const char *path,enum pass pass,bool recovering) {
    if (!same_card() || f_open(&file,path,FA_READ)!=FR_OK) return false;
    char installing[29];
    if (pass==INSTALL)
        snprintf(installing,sizeof installing,"Installing %.17s",external ? filename : incoming.name);
    const char *phase=pass==INSTALL ? installing :
                      pass==RECHECK ? "Rechecking selected UF2" :
                      recovering ? "Matching original UF2" : "Checking UF2";
    FSIZE_t size=f_size(&file);
    if (size%BLOCK || !size || size/BLOCK>APP_END/PAGE_BYTES+1 || !uf2_header())
        return finish(false);
    uint32_t file_crc=0, code=0;
    bool dummy=MODEL==2 && word(block+28)==0xe48bff57u;
    unsigned total=size/BLOCK-dummy, bias=0;
    if (!total || total>APP_END/PAGE_BYTES ||
        (pass!=PROBE && total*PAGE_BYTES!=image.length)) return finish(false);
    if (dummy) {
        if (word(block+24)!=2 && word(block+24)==total+1) bias=1;
        if (word(block+8)!=0xa000 || word(block+12)!=0x10ffff00 || word(block+20)!=0 ||
            (!bias && word(block+24)!=2) || !all(block+32,PAGE_BYTES,0xef)) return finish(false);
        file_crc=crc(0,block,sizeof block);
        if (!uf2_header()) return finish(false);
    }
    uint32_t family=word(block+28);
    if (MODEL==1 ? (family!=0xe48bff56u || total<2) :
        (family!=0xe48bff59u && family!=0xe48bff5au && family!=0xe48bff5bu))
        return finish(false);
    unsigned bytes=total*PAGE_BYTES;
    bool found=false;
    uint32_t pc=0;
    for (unsigned off=0;off<bytes;off+=SECTOR_BYTES) {
        unsigned used=bytes-off;
        if (used>SECTOR_BYTES) used=SECTOR_BYTES;
        memset(sector,255,sizeof sector);
        for (unsigned j=0;j<used;j+=PAGE_BYTES) {
            unsigned index=(off+j)/PAGE_BYTES;
            if ((index && !uf2_header()) || word(block+8)!=0x2000 ||
                word(block+12)!=XIP+off+j || word(block+20)!=index+bias ||
                word(block+24)!=total+bias || word(block+28)!=family) return finish(false);
            file_crc=crc(file_crc,block,sizeof block);
            const uint8_t *page=block+32;
            if (descriptor_marker(page)) {
                malformed=true;
                if (index+1!=total || !all(page+128,128,255)) return finish(false);
                if (pass==PROBE) memcpy(&incoming,page,128);
                else if (memcmp(&incoming,page,128)) return finish(false);
                found=true;
            }
            memcpy(sector+j,page,PAGE_BYTES);
        }
#if PICO_RP2040
        if (!off) { memset(sector,0,PAGE_BYTES); memset(sector+ACCEPT,0,28); }
#endif
        code=crc(code,sector,used-(found?PAGE_BYTES:0));
        if (!off) {
            pc=word(sector+(MODEL==1 ? PAGE_BYTES : 0)+4);
            if (!first_sector(bytes,family,recovering && pass!=INSTALL)) return finish(false);
        }
        if (found) {
            if (!valid_declaration(&incoming,bytes-PAGE_BYTES) || incoming.code!=code ||
                pc>=XIP+incoming.size || commit_offset!=ACCEPT ||
                (MODEL==2 && family!=0xe48bff59u)) return finish(false);
            malformed=false;
        }
        uint32_t fingerprint=crc(0,sector,sizeof sector);
        if (pass==PROBE) sectors[off/SECTOR_BYTES]=fingerprint;
        else if (sectors[off/SECTOR_BYTES]!=fingerprint) return finish(false);
        if (pass==INSTALL) {
            if (found) memcpy(sector+used-128,&binding,sizeof binding);
            if (!replace_sector(off)) return finish(false);
        }
        if (!(off%(16*SECTOR_BYTES)))
            os_progress(phase,off*100/bytes);
    }
    if (pass==PROBE) {
        image=(image_t){bytes,code,file_crc};
        external=!found;
    }
    if (!finish(external!=found && image.code==code && image.file==file_crc)) return false;
    os_progress(phase,100);
    return true;
}
static bool equal_volume(const volume_t *a,const volume_t *b) {
    return !memcmp(a,b,sizeof *a);
}
static uint32_t digest(const volume_t *v) {
    return crc(0,os_flash+v->start,v->end-v->start);
}
static void folder(char path[80],const volume_t *v) {
    const char hex[]="0123456789abcdef";
    strcpy(path,ROOT);
    char *p=path+sizeof(ROOT)-1;
    for (int i=0;i<16;i++) {
        *p++=hex[v->id[i]>>4]; *p++=hex[v->id[i]&15];
    }
    *p=0;
}
static void copy_path(char path[80],const volume_t *v,unsigned gen) {
    folder(path,v);
    strcat(path,!gen?"/HEAD.BIN":gen&1?"/DATA-A.BIN":"/DATA-B.BIN");
}
static bool directory(const char *path) {
    FRESULT r=f_mkdir(path);
    return r==FR_OK || r==FR_EXIST;
}
static bool valid_copy(const copy_t *c,const volume_t *v) {
    return c->magic==COPY_V2 && c->model==MODEL && c->check==CRC(*c) &&
           !memcmp(&device,&c->device,sizeof device) && c->generation &&
           equal_volume(v,&c->volume);
}
static bool store(const char *path,const void *data,UINT n) {
    if (n>sizeof block || !same_card()) return false;
    bool fresh=absent(path);
    if (f_open(&file,path,FA_WRITE|(fresh?FA_CREATE_NEW:FA_OPEN_EXISTING))!=FR_OK) return false;
    if (!fresh && f_size(&file)!=n) return finish(false);
    return finish(write_bytes(data,n) && f_sync(&file)==FR_OK) &&
        read_record(path,block,n) && !memcmp(data,block,n);
}

enum operation { CHECK_PRIOR, CHECK_TARGET, CHECK_SAVED, COMPARE, CHECK_JOURNAL, RECHECK_TARGET, WRITE };
static bool read_copy(const volume_t *v,unsigned gen,uint32_t *hash,enum operation mode) {
    char path[80];
    copy_t c={.volume=*v,.generation=gen};
    if (!valid_volume(v) || !gen || !same_card()) return false;
    if (mode==COMPARE) {
        folder(path,v);
        strcat(path,"/WRITING.TMP");
    } else copy_path(path,v,gen);
    if (f_open(&file,path,FA_READ)!=FR_OK) return false;
    if (f_size(&file)!=BLOCK+v->end-v->start || !read_bytes(block,BLOCK)) return finish(false);
    memcpy(&c,block,sizeof c);
    if (!valid_copy(&c,v) || c.generation!=gen) return finish(false);
    if ((mode==COMPARE || mode==WRITE) && *hash!=c.data_crc) return finish(false);
    /* Each pass has a different purpose. Keep 6 columns free for percent. */
    char label[29];
    const char *phase, *who;
    switch (mode) {
    case COMPARE:       phase="Verifying backup"; who=NULL; break;
    case CHECK_PRIOR:   phase="Check prior"; who=job.owner; break;
    case CHECK_SAVED:   phase="Check saved"; who=job.owner; break;
    case CHECK_JOURNAL: phase="Verifying recovery"; who=NULL; break;
    case CHECK_TARGET:  phase="Check target"; who=job.target.name; break;
    case RECHECK_TARGET:phase="Recheck data"; who=job.target.name; break;
    case WRITE:         phase="Restoring user data"; who=NULL; break;
    default: return finish(false);
    }
    if (who) snprintf(label,sizeof label,"%s: %.*s",phase,(int)(sizeof label-3-strlen(phase)),who);
    else snprintf(label,sizeof label,"%s",phase);
    uint32_t got=0;
    for (unsigned off=v->start;off<v->end;off+=SECTOR_BYTES) {
        if (!read_bytes(sector,sizeof sector)) return finish(false);
        got=crc(got,sector,sizeof sector);
        if ((mode==COMPARE && memcmp(os_flash+off,sector,sizeof sector)) ||
            (mode==WRITE && !replace_sector(off))) return finish(false);
        if (!((off-v->start)%(32*SECTOR_BYTES)))
            os_progress(label,(off-v->start)*100/(v->end-v->start));
    }
    if (!finish(got==c.data_crc)) return false;
    os_progress(label,100);
    *hash=got;
    return true;
}

/* HEAD is a receipt, never an OS directory or a list of programs. If the
 * last committed copy is absent, do not silently initialize or roll back. */
static bool last_copy(const volume_t *v,uint32_t *gen,uint32_t *data_crc,
                      enum operation mode) {
    char path[80];
    copy_t c;
    *gen=0;
    copy_path(path,v,0);
    if (absent(path)) {
        for (int slot=1;slot<=2;slot++) {
            copy_path(path,v,slot);
            if (!absent(path)) return false;
        }
        return true;
    }
    if (!read_record(path,&c,sizeof c) || !valid_copy(&c,v)) return false;
    *gen=c.generation;
    return read_copy(v,*gen,data_crc,mode) && *data_crc==c.data_crc;
}
static bool save_copy(void) {
    const volume_t *v=&job.source;
    copy_t c={COPY_V2,MODEL,device,*v,job.saved,job.source_crc,0};
    char path[80];
    if (!same_card() || !valid_volume(v) || !c.generation) return false;
    folder(path,v);
    if (!directory(path)) return false;
    copy_path(path,v,c.generation);
    bool replace=!absent(path);
    if (replace) {
        copy_t prev;
        if (f_open(&file,path,FA_READ)!=FR_OK) return false;
        if (!finish(read_bytes(&prev,sizeof prev)) || !valid_copy(&prev,v) ||
            (prev.generation!=c.generation &&
             (c.generation<=2 || prev.generation!=c.generation-2))) return false;
    }
    c.check=CRC(c);
    memset(block,0,BLOCK);
    memcpy(block,&c,sizeof c);
    /* Never publish an incomplete slot, including on the first attempt.
     * Reserve a scratch file so a failed write can be retried. */
    char tmp[80];
    folder(tmp,v);
    strcat(tmp,"/WRITING.TMP");
    if (replace && (!same_card() || f_unlink(path)!=FR_OK)) return false;
    if (f_open(&file,tmp,FA_CREATE_ALWAYS|FA_WRITE)!=FR_OK) return false;
    if (!write_bytes(block,BLOCK)) return finish(false);
    char label[29];
    snprintf(label,sizeof label,"Saving %.16s data",job.owner);
    for (unsigned off=v->start;off<v->end;off+=SECTOR_BYTES) {
        if (!write_bytes(os_flash+off,SECTOR_BYTES)) return finish(false);
        if (!((off-v->start)%(32*SECTOR_BYTES)))
            os_progress(label,(off-v->start)*100/(v->end-v->start));
    }
    if (!finish(f_sync(&file)==FR_OK)) return false;
    os_progress(label,100);
    if (!read_copy(v,c.generation,&c.data_crc,COMPARE)) return false;
    if (!same_card() || f_rename(tmp,path)!=FR_OK) return false;
    copy_path(path,v,0);
    return store(path,&c,sizeof c);
}

static bool read_job(void) {
    memset(&previous,0,sizeof previous);
    if (absent(V2_PATH)) return true;
    const job_t *p=&previous;
    return read_record(V2_PATH,&previous,sizeof previous) && p->magic==JOB_V2 &&
        p->model==MODEL && !memcmp(&p->device,&device,sizeof device) &&
        p->serial && p->source_serial<p->serial && p->check==CRC(*p) && p->action<=NONE &&
        p->marker<=SECTOR_BYTES-4 && !(p->marker&3) &&
        p->leaf[0] && !p->leaf[sizeof p->leaf-1] && !p->owner[sizeof p->owner-1] &&
        !p->from[sizeof p->from-1] && p->external<=1 && p->unmanaged<=1 &&
        !p->reserved && p->image.length<=APP_END && !(p->image.length%PAGE_BYTES) &&
        p->image.length>PAGE_BYTES &&
        (!p->source.abi ? !p->saved : valid_volume(&p->source) && p->saved) &&
        (p->external ? p->action==NONE :
            (valid_declaration(&p->target,p->image.length-PAGE_BYTES) &&
             p->target.code==p->image.code && (p->action==NONE)==!p->target.volume.abi &&
             (p->action!=KEEP || equal_volume(&p->target.volume,&p->source)) &&
             (p->action!=RESTORE || p->generation)));
}
static bool bound(const declaration_t *d,unsigned serial) {
    binding_t b;
    memcpy(&b,os_flash+d->size+128,sizeof b);
    return b.magic==BINDING && b.serial==serial && b.check==CRC(b) &&
           b.declaration_crc==d->check && !memcmp(&b.device,&device,sizeof device);
}
/* 1 managed, 0 unknown, -1 inconsistent. Trust a binding only in the
 * installed image. A shorter UF2 can leave an older trailer further up. */
static int identify(void) {
    live_serial=0;
    if (previous.magic && previous.external &&
        code_crc_at(previous.image.length,previous.marker)==previous.image.code) return 0;
    for (unsigned off=SECTOR_BYTES;off<=APP_END-PAGE_BYTES;off+=PAGE_BYTES) {
        const uint8_t *p=os_flash+off;
        if (word(p)!=0x4f564350u && word(p+116)!=0x56444e45u) continue;
        if (!descriptor_marker(p)) continue;
        memcpy(&active,p,sizeof active);
        if (!valid_declaration(&active,off)) return -1;
        if (code_crc_at(off,ACCEPT)!=active.code) continue;
        live_serial=previous.serial;
        if (all(p+128,128,255)) {
            /* Unbound, first adoption of a self-declared application. */
            if (previous.magic && (previous.source_serial ||
                    !equal_volume(&active.volume,&previous.source))) return -1;
            live_serial=0;
        } else if (!previous.magic || !bound(&active,previous.serial)) {
            /* The previous job may be durable but its first erase never
             * happened. Only the exact source may still own this volume. */
            live_serial=previous.source_serial;
            if (!live_serial || !bound(&active,live_serial) ||
                !equal_volume(&previous.source,&active.volume)) return -1;
        } else if (previous.external || memcmp(&active,&previous.target,sizeof active)) return -1;
        if (active.volume.abi) strcpy(job.owner,active.name);
        return 1;
    }
    memset(&active,0,sizeof active);
    /* An image without a declaration has no known volume. Do not lose
     * track of a managed installation if its declaration was damaged. */
    if (previous.magic && !previous.unmanaged) return -1;
    return 0;
}
static void label(char *out,const declaration_t *d) {
    strcpy(out,d->name);
    if (d->details.release[0] && strlen(d->name)+strlen(d->details.release)<33) {
        strcat(out," ");
        strcat(out,d->details.release);
    }
}
/* PCB/SD identity and the complete installed image must agree before the
 * menu names an active OS. Keep the same read-only checks as os_switch. */
const char *os_menu_info(menu_info_t *info) {
    memset(info,0,sizeof *info);
    memset(&active,0,sizeof active);
    init_crc();
    if (!os_identify(&device) || !same_card() || !read_job()) return "Check SD and recovery record";
    if (!os_bootable()) {
        if (previous.magic) {
            strcpy(info->wanted,previous.leaf);
            info->wanted_bytes=previous.image.length/PAGE_BYTES*BLOCK;
        }
        return NULL;
    }
    int status=identify();
    if (status<0) return "Check active OS and original SD";
    if (status) {
        strcpy(info->current,active.name);
        info->installed=active.details;
    }
    else if (previous.magic && previous.external &&
             code_crc_at(previous.image.length,previous.marker)==previous.image.code) {
        strcpy(info->current,previous.leaf);
    }
    return NULL;
}

/* Read just the last block for the list. An identical declaration normally
 * takes the no-change path. Enter still verifies the complete image, even
 * if this hint is stale, and cannot install a different OS without consent. */
enum uf2_hint os_file_hint(const char *path,os_details_t *details) {
    *details=(os_details_t){0};
    if (!os_online() || f_open(&file,path,FA_READ)!=FR_OK) return UF2_CHECK;
    FSIZE_t n=f_size(&file);
    if (!finish(n>=BLOCK && !(n%BLOCK) && f_lseek(&file,n-BLOCK)==FR_OK &&
                uf2_header() && word(block+8)==0x2000)) return UF2_CHECK;
    if (!descriptor_marker(block+32)) return UF2_REVIEW; /* External UF2. */
    declaration_t d;
    memcpy(&d,block+32,sizeof d);
    if (!valid_declaration(&d,word(block+12)-XIP)) return UF2_CHECK;
    *details=d.details;
    return !memcmp(&active,&d,sizeof d) ? UF2_RUN : UF2_REVIEW;
}

static bool matching_image(void) {
    return external==previous.external && !memcmp(&image,&previous.image,sizeof image) &&
           (external || !memcmp(&incoming,&previous.target,sizeof incoming));
}
bool os_matches_pending(const char *path) {
    if (os_bootable() || !previous.magic) return false;
    strcpy(filename,previous.leaf);
    memset(&incoming,0,sizeof incoming);
    return code_pass(path,PROBE,true) && matching_image() && same_card();
}

static const char *plan(int status) {
    if (previous.serial==UINT32_MAX) return "SD switch counter full";
    job.magic=JOB_V2;
    job.model=MODEL;
    job.serial=previous.serial+1;
    job.source_serial=live_serial;
    job.marker=commit_offset;
    job.device=device;
    job.external=external;
    job.unmanaged=status==0;
    job.image=image;
    job.target=incoming;
    if (status) label(job.from,&active);
    else if (previous.magic && previous.external &&
             code_crc_at(previous.image.length,previous.marker)==previous.image.code)
        strcpy(job.from,previous.leaf);
    else strcpy(job.from,"Unidentified OS");
    strcpy(job.leaf,filename);
    const volume_t *v=&incoming.volume;
    uint32_t gen,hash;
    if (status) job.source=active.volume;
    if (job.source.abi) {
        if (!last_copy(&job.source,&gen,&hash,CHECK_PRIOR)) return "Check source backup or format";
        if (gen==UINT32_MAX) return "SD backup counter full";
        job.saved=gen+1;
        job.source_crc=digest(&job.source);
    }
    if (!external && status && !memcmp(active.volume.id,v->id,16) &&
        !equal_volume(&active.volume,v)) return "Data format or range changed";
    if (!v->abi) {
        job.action=NONE;
    } else if (status && equal_volume(&active.volume,v)) {
        job.action=KEEP;
        job.data_crc=job.source_crc;
    } else {
        if (!last_copy(v,&job.generation,&job.data_crc,CHECK_TARGET)) return "Check target backup or format";
        job.action=job.generation ? RESTORE : BLANK;
    }
    return NULL;
}
static bool source_ok(enum operation mode) {
    if (!job.source.abi) return true;
    uint32_t hash;
    return read_copy(&job.source,job.saved,&hash,mode) && hash==job.source_crc;
}
static bool target_ok(enum operation mode) {
    if (job.action==NONE) return true;
    const volume_t *v=&job.target.volume;
    if (job.action==KEEP) return digest(v)==job.data_crc;
    uint32_t gen;
    uint32_t hash;
    return last_copy(v,&gen,&hash,mode) && gen==job.generation &&
        (job.action==BLANK ? !gen : gen && hash==job.data_crc);
}
static bool install_volume(void) {
    const volume_t *v=&job.target.volume;
    if (job.action==NONE) return true;
    if (job.action==RESTORE) {
        if (!read_copy(v,job.generation,&job.data_crc,WRITE)) return false;
    } else if (job.action==BLANK) {
        memset(sector,255,sizeof sector);
        for (unsigned off=v->start;off<v->end;off+=SECTOR_BYTES) {
            if (!replace_sector(off)) return false;
            if (!((off-v->start)%(32*SECTOR_BYTES)))
                os_progress("Preparing empty volume",(off-v->start)*100/(v->end-v->start));
        }
        if (!all(os_flash+v->start,v->end-v->start,255)) return false;
        os_progress("Preparing empty volume",100);
        return true;
    }
    return digest(v)==job.data_crc;
}
static bool check_image(void) {
    if (external) return code_crc_at(image.length,commit_offset)==image.code;
    const uint8_t *p=os_flash+incoming.size;
    return code_crc_at(incoming.size,commit_offset)==image.code &&
        !memcmp(p,&incoming,sizeof incoming) && bound(&incoming,job.serial);
}
const char *os_switch(const char *path) {
    init_crc();
    const char *leaf=strrchr(path,'/');
    leaf=leaf ? leaf+1 : path;
    size_t n=strlen(leaf);
    REJECT_UNLESS(n>4 && !strcasecmp(leaf+n-4,".uf2"),"Choose a UF2 file");
    snprintf(filename,sizeof filename,"%.33s",leaf);
    for (char *p=filename;*p;p++) if ((unsigned char)*p<32 || (unsigned char)*p>126) *p='?';
    if (n>=sizeof filename) memcpy(filename+sizeof filename-4,"...",4);
    memset(&job,0,sizeof job);
    memset(&incoming,0,sizeof incoming);
    memset(&active,0,sizeof active);
    malformed=false;
    REJECT_UNLESS(os_identify(&device) && same_card(),"Check device or SD identity");
#if PICO_RP2040
    REJECT_UNLESS(crc(0,os_flash,PAGE_BYTES)==0xd69582b2u,"Check resident boot2");
#endif
    REJECT_UNLESS(read_job(),"Check SD switch record");
    bool live=os_bootable(), recovery=!live && previous.magic;
    /* The RP2040 vector gap retains the original name even if the user
     * moved the exact interrupted UF2 to a different path on this card. */
    if (recovery) strcpy(filename,previous.leaf);
    REJECT_UNLESS(code_pass(path,PROBE,false),
                  recovery ? "Restore original UF2 to SD" :
                  malformed?"Invalid OS data declaration":"Invalid UF2 or wrong board");
    if (recovery) {
        if (!matching_image()) {
            snprintf(hint,sizeof hint,"Need exact %.23s",previous.leaf);
            return hint;
        }
        job=previous;
        REJECT_UNLESS(source_ok(CHECK_SAVED) && target_ok(CHECK_TARGET),"Check SD and recovery copies");
    } else {
        int status=live?identify():0;
        REJECT_UNLESS(status>=0,"Check active OS and original SD");
        const char *error=plan(status);
        if (error) return error;
        if (status==1 && !external && !memcmp(&active,&incoming,sizeof active)) return NULL;
    }
    char to[34];
    if (!external) label(to,&incoming);
    prompt_t p={
        .from=job.from,.to=external?filename:to,
        .target_name=external?NULL:incoming.name,
        .owner=job.source.abi?job.owner:NULL,
        .action=job.action,.generation=job.generation,.recovery=recovery,
        .outside=external,.returning=job.unmanaged
    };
    REJECT_UNLESS(os_confirm(&p),recovery ? RESUME_REQUIRED : SWITCH_CANCELLED);
    REJECT_UNLESS(same_card(),"SD changed. Select again");
    REJECT_UNLESS(code_pass(path,RECHECK,recovery),"UF2 changed. Check SD file");
    if (!recovery) {
        REJECT_UNLESS(directory("/UF2Loader"),"Cannot create SD backup folder");
        REJECT_UNLESS(!job.source.abi || save_copy(),"Backup failed. OS unchanged");
        job.check=CRC(job);
        REJECT_UNLESS(store(V2_PATH,&job,sizeof job),"SD journal failed. OS unchanged");
    }
    REJECT_UNLESS(read_job() && !memcmp(&previous,&job,sizeof job) && source_ok(CHECK_JOURNAL),
                  "Cannot verify backup on SD");
    REJECT_UNLESS(target_ok(RECHECK_TARGET),"Target backup changed");
    REJECT_UNLESS(same_card(),"Wrong SD card");
    binding=(binding_t){BINDING,device,job.serial,incoming.check,0};
    binding.check=CRC(binding);
    REJECT_UNLESS(code_pass(path,INSTALL,recovery) && !os_bootable() && check_image(),
                  "Flash verify failed. Retry UF2");
    REJECT_UNLESS(install_volume() && check_image(),"Data failed. Retry same UF2");
    REJECT_UNLESS(same_card() && !os_bootable(),"Check SD. Retry same UF2");
    REJECT_UNLESS(program_page(commit_offset/PAGE_BYTES*PAGE_BYTES,commit) && os_bootable(),
                  "Check boot page. Retry with SD");
    os_progress(external?"External UF2 verified":"OS and volume verified",100);
    return NULL;
}
