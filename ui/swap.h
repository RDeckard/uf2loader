#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

enum { KEEP, RESTORE, BLANK, NONE };
#define SWITCH_CANCELLED "Switch cancelled"
#define RESUME_REQUIRED "Resume still required"
enum { PAGE_BYTES=256, SECTOR_BYTES=4096 };
#if PICO_RP2040
enum { MODEL=1, APP_END=0x1fc000,
       SRAM_TOP=0x20042000, ACCEPT=0x110, SEAL=0xe98cc638 };
#else
enum { MODEL=2, APP_END=0x3fe000,
       SRAM_TOP=0x20082000, ACCEPT=0x138, SEAL=0xffffded3 };
#endif

typedef struct {
    uint8_t board[8], card[16];
} device_t;

typedef struct {
    const char *from, *to, *owner, *target_name;
    unsigned action, generation;
    bool recovery, rollback;
    /* A separate physical key is required for every unmanaged transition. */
    bool outside, returning, no_backup, sparse;
} prompt_t;

/* All callbacks are synchronous. Until the last programming call succeeds
 * a power cycle must take the resident's SD/USB path. */
extern const uint8_t *const os_flash;
bool os_identify(device_t *id);
bool os_card(uint8_t cid[16]);
bool os_online(void);
bool os_erase(uint32_t offset);
bool os_program(uint32_t offset, const uint8_t *page);
bool os_confirm(const prompt_t *prompt);
void os_progress(const char *text, unsigned percent);
bool os_language_handoff(void);
const char *os_ram_path(void);
const char *os_switch(const char *path);
bool os_bootable(void);
/* Read-only hints for a newly mounted card. Never authorize installation. */
typedef struct {
    char release[20], description[12];
} os_details_t;
typedef struct {
    char current[34], wanted[34];
    os_details_t installed;
    uint32_t wanted_bytes;
} menu_info_t;
const char *os_menu_info(menu_info_t *info);
bool os_matches_pending(const char *path);
enum uf2_hint { UF2_CHECK, UF2_REVIEW, UF2_RUN, UF2_RAM };
enum uf2_hint os_file_hint(const char *path, os_details_t *details);
