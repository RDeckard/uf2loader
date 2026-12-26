/* A .BAK is a complete, unmodified PCR followed by a 12-byte record.
 * Two independent files, no FAT rename or assumption of atomic writes.
 * A torn or empty candidate cannot win on its sequence number alone. */
#define BIOS_DIR "/UF2Loader/STM32/"
static const char *const paths[2]={BIOS_DIR "BIOS-A.BAK",BIOS_DIR "BIOS-B.BAK"};
enum { TAIL=12, RECORD=0x314b4250 };
static uint8_t prior[HEADER+SLOT+TAIL];
static int selected_copy;
static unsigned selected_generation;
struct archive_info { unsigned gen, length; };
enum scan_status { ABSENT, BROKEN, IO_ERROR, CHECKED };

static bool local_sd(void)
{
  return sd_card_inserted() && !usb_msc_is_mounted();
}
static int read_copy(int which,struct archive_info *a)
{
  a->gen=0;
  a->length=0;
  if (!local_sd()) return IO_ERROR;
  FRESULT r=f_open(&file,paths[which],FA_READ);
  if (r==FR_NO_FILE || r==FR_NO_PATH) return ABSENT;
  if (r!=FR_OK) return IO_ERROR;
  unsigned used=0;
  bool bad=false,ok=true;
  while (ok) {
    UINT n=0;
    ok=local_sd() && f_read(&file,sector,sizeof sector,&n)==FR_OK && n<=sizeof sector;
    if (!ok || !n) break;
    if (n>sizeof prior-used) { bad=true; break; }
    copy(prior+used,sector,n);
    used+=n;
  }
  if (f_close(&file)!=FR_OK || !ok || !local_sd()) return IO_ERROR;
  if (bad || used<HEADER+TAIL || get32(prior+used-12)!=RECORD ||
      !get32(prior+used-8) || get32(prior+used-4)!=crc32(prior,used-4) ||
      !package_ok(prior,used-TAIL)) return BROKEN;
  a->length=used-TAIL;
  a->gen=get32(prior+used-8);
  return CHECKED;
}
static int newest(struct archive_info *a,bool saving)
{
  struct archive_info pair[2];
  bool damaged=false;
  for (int i=0;i<2;i++) {
    int status=read_copy(i,&pair[i]);
    if (status==IO_ERROR) return -2;
    if (status==BROKEN) damaged=true;
  }
  /* A failed first write has no verified predecessor. It can be
   * repaired from the running BIOS, never used as a restore source. */
  if (!pair[0].gen && !pair[1].gen) return damaged && !saving ? -3 : -1;
  if (pair[0].gen==pair[1].gen) return -3;
  int i=pair[1].gen>pair[0].gen;
  *a=pair[i];
  return i;
}
static const char *read_previous(bool compare)
{
  struct archive_info a;
  if (read_copy(selected_copy,&a)!=CHECKED || a.gen!=selected_generation)
    return "Check BIOS backup on SD";
  if (compare)
    return a.length==ui.used && equal(prior,ui.cache,ui.used) ? NULL : "Backup changed. Retry F4";
  if (sd_chunk(prior,a.length,1)!=LOADING || sd_close(true)!=OFFERING)
    return "Invalid BIOS backup";
  return NULL;
}
static bool store_copy(int target,unsigned n,unsigned gen)
{
  if (!gen || n>sizeof prior-TAIL || !package_ok(prior,n) || !local_sd()) return false;
  put32(prior+n,RECORD);
  put32(prior+n+4,gen);
  put32(prior+n+8,crc32(prior,n+8));
  n+=TAIL;
  if (f_open(&file,paths[target],FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK) return false;
  UINT put=0;
  bool ok=f_write(&file,prior,n,&put)==FR_OK && put==n && local_sd() && f_sync(&file)==FR_OK;
  if (f_close(&file)!=FR_OK || !ok || !local_sd()) return false;
  if (f_open(&file,paths[target],FA_READ)!=FR_OK) return false;
  unsigned off=0;
  while (ok) {
    UINT got=0;
    ok=local_sd() && f_read(&file,sector,sizeof sector,&got)==FR_OK &&
       got<=sizeof sector && got<=n-off && equal(sector,prior+off,got);
    if (!ok || !got) break;
    off+=got;
  }
  return f_close(&file)==FR_OK && ok && off==n && local_sd();
}

/* One request per internal page, or per export block. A retry of the
 * same step returns its stored result without another erase or program. */
static unsigned request_step(int mode,unsigned seq,unsigned proof,bool slow,uint8_t *reply)
{
  uint8_t p[FRAME]={SNAP_REQUEST,(uint8_t)mode};
  put16(p+2,seq);
  put32(p+4,get32(ui.cache+20));
  put32(p+8,proof);
  put32(p+28,crc32(p,28));
  for (unsigned attempt=0;attempt<LIMIT;attempt++) {
    if (!local_sd()) return 0;
    bool sent=send_bytes(p,FRAME);
    if (mode==1) sleep_ms(slow?1550:95);
    else sleep_us(900);
    if (sent && query(SNAP_RESULT,reply,SNAP_REPLY) && reply[0]==SNAP_REQUEST &&
        get16(reply+2)==seq && get32(reply+60)==crc32(reply,60)) return reply[1];
    sleep_ms(25);
  }
  return 0;
}
static bool save_previous(int mode)
{
  uint8_t data[SNAP_REPLY];
  if (mode==1) {
    unsigned last_step=0;
    for (unsigned seq=0;seq<=1+SLOT/PAGE;seq++) {
      unsigned rc=request_step(mode,seq,0,seq==0 || seq==last_step,data);
      if (rc==2) return true;
      if (rc!=1 || !data[4] || data[4]>1+SLOT/PAGE) return false;
      last_step=data[4];
    }
    return false;
  }
  struct archive_info a={0};
  int last=newest(&a,true);
  if (last<-1 || a.gen==0xffffffffu) return false;
  unsigned n=0;
  for (unsigned seq=0;seq<(SLOT+HEADER+SNAP_DATA-1)/SNAP_DATA;seq++) {
    unsigned rc=request_step(mode,seq,0,false,data);
    if (rc!=3 && rc!=4) return false;
    if (!seq) {
      if (!header_ok(data+4)) return false;
      n=HEADER+get32(data+16);
    }
    unsigned off=seq*SNAP_DATA;
    if (off>=n) return false;
    unsigned count=n-off>SNAP_DATA?SNAP_DATA:n-off;
    copy(prior+off,data+4,count);
    if (rc==4) {
      if (off+count!=n || !package_ok(prior,n)) return false;
      /* Preserve the previous distinct version when reinstalling. */
      bool same=n==ui.used && equal(prior,ui.cache,n);
      if (!(same && last>=0) && !store_copy(last==0?1:0,n,a.gen+1)) return false;
      return request_step(mode,seq+1,get32(prior+20),false,data)==2;
    }
  }
  return false;
}
