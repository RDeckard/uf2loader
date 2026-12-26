/* Pico side of the F4 page.
   All data are copied before confirmation. No reads from SD while programming. */
#include "wire.h"
enum screen { SELECT, LOADING, OFFERING, CONFIRM, UPDATING, COMPLETE, STOPPED };
static struct {
    uint8_t cache[HEADER+SLOT], packet[FRAME];
    unsigned used, generation, retries, polls, seq, view;
    bool waiting;
} ui;
unsigned view(void) { return ui.view; }
static unsigned stop(void) { ui.waiting=false; return ui.view=STOPPED; }
unsigned menu_start(unsigned key, unsigned probe, unsigned generation, bool usb_busy) {
    clear((uint8_t*)&ui,sizeof ui);
    if (key!=F4) return SELECT;
    if (usb_busy || !generation || (probe & 0x7fff) != (PROTOCOL<<8 | 0xc1)) return stop();
    ui.generation=generation;
    return ui.view=LOADING;
}
unsigned sd_chunk(const uint8_t *p, unsigned n, unsigned generation) {
    if (ui.view!=LOADING || !n || n>sizeof ui.cache-ui.used || generation!=ui.generation) return stop();
    copy(ui.cache+ui.used,p,n); ui.used+=n;
    return ui.view;
}
unsigned sd_close(bool ok) {
    if (ui.view!=LOADING || !ok || !package_ok(ui.cache,ui.used)) return stop();
    return ui.view=OFFERING;
}
unsigned menu_key(unsigned key, unsigned generation, bool usb_busy) {
    if (ui.view!=CONFIRM) return ui.view;
    if (key==ESC || generation!=ui.generation || usb_busy) return stop();
    if (key==ENTER) {
        if (!package_ok(ui.cache,ui.used)) return stop();
        ui.view=UPDATING;
    }
    return ui.view;
}
/* Transmit only the same frame on retry. Do not retry indefinitely. */
unsigned next_frame(uint8_t *p) {
    if (ui.view!=OFFERING && ui.view!=UPDATING) return 0;
    if (ui.retries++>=LIMIT) { stop(); return 0; }
    if (!ui.waiting) {
        uint8_t *f=ui.packet;
        clear(f,FRAME);
        put16(f+2,ui.seq);
        if (!ui.seq) {
            f[0]=OFFER; f[1]=HEADER;
            copy(f+4,ui.cache,HEADER);
        } else {
            unsigned off=HEADER+(ui.seq-1)*DATA;
            if (off>=ui.used+DATA) { stop(); return 0; }
            unsigned left=off<ui.used ? ui.used-off : 0;
            f[0]=left ? BLOCK : FINISH;
            f[1]=left<DATA ? left : DATA;
            copy(f+4,ui.cache+20,4);
            if (left) copy(f+8,ui.cache+off,f[1]);
        }
        put32(f+28,crc32(f,28)); ui.waiting=true;
    }
    copy(p,ui.packet,FRAME);
    return FRAME;
}
/* Result 0 retry, 1 poll again, 2 advanced, 3 stop. */
unsigned on_reply(const uint8_t *p, unsigned n) {
    if (!ui.waiting) return 3;
    if (n!=STATUS || p[0]!=0xc1 || get32(p+12)!=crc32(p,12)) return 0;
    if (p[1]==BUSY) {
        if (++ui.polls<=20) return 1;
        stop(); return 3;
    }
    if (p[1]==FAULT) { stop(); return 3; }
    if (get16(p+2)!=ui.seq+1 || get32(p+4)!=get32(ui.cache+20)
        || get32(p+8)!=get32(ui.packet+28)) return 0;
    unsigned op=ui.packet[0], wanted=op==OFFER?ASK:op==FINISH?DONE:READY;
    if (p[1]!=wanted) { stop(); return 3; }
    ui.seq++; ui.waiting=false; ui.retries=ui.polls=0;
    if (op==OFFER) ui.view=CONFIRM;
    if (op==FINISH) ui.view=COMPLETE;
    return 2;
}
