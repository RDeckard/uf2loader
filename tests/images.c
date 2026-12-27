/* Exercise the actual UF2 scanner, simulated NOR writes and power-cut
 * recovery without a disk image, the Pico SDK or third-party packages. */
#include <assert.h>
#include "swap.c"

static uint8_t flash[APP_END], uf2[4][BLOCK];
static unsigned index_read, erases;
static bool close_error;
const uint8_t *const os_flash=flash;

static void put(uint8_t *p,uint32_t v) { memcpy(p,&v,4); }
bool os_card(uint8_t id[16]) { memset(id,0,16); return true; }
bool os_online(void) { return true; }
bool os_erase(uint32_t off) {
    assert(off==0 || off==2*SECTOR_BYTES);
    erases++;
    memset(flash+off,255,SECTOR_BYTES);
    return true;
}
bool os_program(uint32_t off,const uint8_t *page) {
    assert(off<=APP_END-PAGE_BYTES);
    for (unsigned j=0;j<PAGE_BYTES;j++) flash[off+j]&=page[j];
    return true;
}
void os_progress(const char *text,unsigned percent) { assert(percent<=100); }
const char *tr_fit(const char *text,unsigned width) { return text; }
FRESULT f_open(FIL *f,const TCHAR *path,BYTE mode) {
    assert(mode==FA_READ);
    index_read=0;
    f->obj.objsize=sizeof uf2;
    return FR_OK;
}
FRESULT f_close(FIL *f) { return close_error ? FR_DISK_ERR : FR_OK; }
FRESULT f_read(FIL *f,void *dst,UINT len,UINT *got) {
    assert(len==BLOCK && index_read<4);
    memcpy(dst,uf2[index_read++],BLOCK);
    *got=len;
    return FR_OK;
}
FRESULT f_stat(const TCHAR *path,FILINFO *info) {
    *info=(FILINFO){.fsize=sizeof uf2};
    if (!strcmp(path,"Tools on SD")) {
        strcpy(info->altname,"TOOLS~1");
        info->fattrib=AM_DIR;
    } else {
        assert(!strcmp(path,"Tools on SD/demo.uf2"));
        strcpy(info->fname,"demo.uf2");
    }
    return FR_OK;
}
static void make(bool ram) {
    const unsigned pages[4]={0,1,32,34};
    for (unsigned i=0;i<4;i++) {
        uint8_t *p=uf2[i];
        memset(p,0,BLOCK);
        put(p,0x0a324655); put(p+4,0x9e5d5157);
        put(p+8,0x2000);
        put(p+12,ram ? RAM_BASE+i*256 : XIP+pages[i]*256);
        put(p+16,256); put(p+20,i); put(p+24,4);
        put(p+28,MODEL==1 ? 0xe48bff56 : 0xe48bff59);
        put(p+508,0x0ab16f30);
    }
    uint8_t *v=uf2[MODEL==1]+32;
    put(v,SRAM_TOP);
    put(v+4,ram ? RAM_BASE+0x101 : XIP+0x2111);
#if !PICO_RP2040
    uint8_t *def=uf2[1]+32+ACCEPT-256;
    put(def,SEAL); put(def+4,0x10210142); put(def+8,0x1ff); put(def+16,0xab123579);
#endif
}

int main(void) {
    init_crc();
    memset(flash,0x5a,sizeof flash);
    const char *path="/Tools on SD/demo.uf2";
    make(true);
    assert(code_pass(path,PROBE,false));
    assert(!strcmp(os_ram_path(),"/TOOLS~1/DEMO.UF2"));
    *ram_path=0;
    assert(!code_pass(path,PROBE,true));
    close_error=true;
    assert(!code_pass(path,PROBE,false));
    close_error=false;
    put(uf2[2]+12,XIP+512);
    assert(!code_pass(path,PROBE,false) && !os_ram_path());
    const uint32_t bad[]={XIP+256,XIP+513,XIP+APP_END,RAM_BASE};
    for (unsigned i=0;i<sizeof bad/sizeof *bad;i++) {
        make(false);
        put(uf2[2]+12,bad[i]);
        assert(!code_pass(path,PROBE,false));
    }
    make(false);
    assert(!code_pass(path,PROBE,false)); /* PC points into missing page 33 */
    put(uf2[MODEL==1]+36,XIP+0x2211);
    assert(code_pass(path,PROBE,false) && discontinuous && external);
    job.external=1;
    job.reserved=SPARSE;
    job.marker=commit_offset;
    job.image=image;
    memcpy(job.map,touched,sizeof touched);
    assert(map_valid(&job));
    assert(!erases && code_pass(path,RECHECK,false));
    uf2[2][48]^=1;
    assert(!code_pass(path,RECHECK,false) && !erases);
    uf2[2][48]^=1;
    assert(code_pass(path,INSTALL,false) && check_image());
    assert(erases==2 && !os_bootable() && all(flash+4096,4096,0x5a));
    assert(all(flash+33*256,256,255));
    flash[33*256]=0;
    assert(!check_image());
    assert(code_pass(path,RECHECK,true) && code_pass(path,INSTALL,true));
    assert(check_image() && program_page(commit_offset/256*256,commit));
    assert(os_bootable() && external_matches(&job));
    puts("RAM aliases, malformed images, sparse install, gaps, verification and resume OK");
}
