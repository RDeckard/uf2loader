/**
 * PicoCalc UF2 Loader
 *
 * Originally by : Hsuan Han Lai
 * Email: hsuan.han.lai@gmail.com
 * Website: https://hsuanhanlai.com
 * Year: 2025
 *
 * text_directory_ui.c
 *
 * Implementation for the Text Directory UI Navigator.
 *
 * This module provides a text-based UI for navigating directories and files on an SD card.
 * It uses lcdspi APIs for rendering, key_event APIs for input handling, and pico-vfs/standard POSIX
 * APIs for filesystem operations.
 *
 * Features:
 *  - UI Initialization: Sets up the display, input handling, and mounts the SD card filesystem.
 *  - Directory Navigation: Allows navigation through directories and files using arrow keys.
 *  - File Selection: Invokes a callback when a file is selected.
 *  - Status Messages: Displays switch results and shortcuts at the bottom of the UI.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <hardware/watchdog.h>
#include "binary_info_reader.h"
#include "lcdspi.h"
#include "key_event.h"
#include "text_directory_ui.h"
#include "debug.h"

#include "ff.h"

#include "ui.h"
#include "swap.h"
#include "language.h"
#include "lighting.h"
#if ENABLE_STM32_UPDATE
#include "controller/update.h"
static bool recovery;
#endif

#if ENABLE_USB
#include "usb_msc.h"
#include "tusb.h"
#endif

// UI Layout Constants
#define UI_WIDTH 280
#define UI_HEIGHT 280
#define UI_X 20  // Offset from top-left
#define UI_Y 20
#define HEADER_TITLE_HEIGHT 20  // Height for the title header
#define PATH_HEADER_HEIGHT 16   // Height for the current path display
#define STATUS_BAR_HEIGHT 16    // Height for the status bar

// UI Colors
#define COLOR_BG BLACK
#define COLOR_FG WHITE
#define COLOR_HIGHLIGHT LITEGRAY

// Maximum number of directory entries
#define MAX_ENTRIES 128

enum entry_type_e
{
  ENTRY_IS_FILE,
  ENTRY_IS_DIR,
  ENTRY_IS_LAST_APP,
};

// Data structure for directory entries
typedef struct
{
  char name[256];
  os_details_t details;
  uint8_t type;
  uint8_t hint;
  off_t file_size;  // Size of the file in bytes
} dir_entry_t;

// UI Layout Constants for file display
#define FILE_NAME_X (UI_X + 4)
#define FILE_NAME_AREA_WIDTH 200
#define FILE_SIZE_X (UI_X + UI_WIDTH - 70)
#define FILE_SIZE_AREA_WIDTH 60
#define CHAR_WIDTH 8
#define FILE_NAME_VISIBLE_CHARS (FILE_NAME_AREA_WIDTH / CHAR_WIDTH)
#define DESCRIPTION_X (FILE_NAME_X + 14 * CHAR_WIDTH)
#define SHORT_NAME_CHARS ((DESCRIPTION_X - FILE_NAME_X) / CHAR_WIDTH - 1)
#define LIST_Y (UI_Y + HEADER_TITLE_HEIGHT + PATH_HEADER_HEIGHT)
#define HINT_Y 218
#define STARTUP_HINT_Y 268
#define ROW_HEIGHT (FONT_HEIGHT + ENTRY_PADDING)
#define SCROLL_DELAY_MS 300
_Static_assert(DESCRIPTION_X + (sizeof(((os_details_t *)0)->description) - 1) * CHAR_WIDTH <= FILE_SIZE_X,
               "OS description must fit before the file size");
_Static_assert(LIST_Y + ITEMS_PER_PAGE * ROW_HEIGHT + 4 + FONT_HEIGHT <= HINT_Y,
               "Leave space for the version and startup hint");

#if PICO_RP2040
#define FW_PATH "/pico1-apps"
#elif PICO_RP2350
#define FW_PATH "/pico2-apps"
#endif

// Global variables for UI state
static char current_path[512] = FW_PATH;  // Current directory path
static dir_entry_t entries[MAX_ENTRIES];  // Directory entries
static int entry_count = 0;               // Number of entries in the current directory
static int last_selected_index = 0, selected_index = 0;
static uint8_t page_index = 0;
static uint8_t last_page_index = 0;
static uint8_t update_required = 0;
static char status_message[256] = "";                     // Status message
static char resume_hint[UI_WIDTH / 8];
static menu_info_t menu_info;
static bool menu_ready, help_open;
static int pending_index;
static bool same_name;
static enum { STATUS_NORMAL, CANCELLED, STATUS_ERROR } status_kind;
static uint32_t cancelled_at;
static final_selection_callback_t final_callback = NULL;  // Callback for file selection
static uint32_t last_scrolling = 0;                       // for text scrolling in selected entry
// Forward declarations
static void load_directory(const char *path);
static void ui_draw_title(void);
static void ui_draw_directory_list(void);
static void ui_draw_directory_entry(int entry_idx);
static void ui_draw_status_bar(void);
static void ui_draw_empty_tip(void);
static void format_file_size(off_t size, int type, char *buf, size_t buf_size);
static void get_scrolling_text(const char *text, char *out, size_t out_size, int visible_chars);

// Helper: Draw a filled rectangle
static void draw_filled_rect(int x, int y, int width, int height, int color)
{
  draw_rect_spi(x, y, x + width - 1, y + height - 1, color);
}

// Helper: Draw text at a specific position
static void draw_text(int x, int y, const char *text, int foreground, int background)
{
  lcd_set_cursor(x, y);
  lcd_print_string_color((char *)text, foreground, background);
}

/**
 * Format file size into human-readable string
 * Converts raw byte count to KB or MB with appropriate suffix
 */
static void format_file_size(off_t size, int type, char *buf, size_t buf_size)
{
  if (type == ENTRY_IS_LAST_APP)
  {
    if (buf_size) buf[0] = 0;
  }
  else if (type == ENTRY_IS_DIR)
  {
    snprintf(buf, buf_size, "%s", tr_fit("DIR", 7));
  }
  else if (size >= 1024 * 1024)
  {
    double mb = size / (1024.0 * 1024.0);
    snprintf(buf, buf_size, "%.1f%s", mb, tr_fit("MB",2));
  }
  else
  {
    int kb = size / 1024;
    if (kb < 1) kb = 1;
    snprintf(buf, buf_size, "%d%s", kb, tr_fit("KB",2));
  }
}

static void format_current_os(void)
{
  if (menu_info.current[0])
    snprintf(entries[0].name, sizeof entries[0].name, "[%s %s]", tr_fit("Run",8), menu_info.current);
  else snprintf(entries[0].name, sizeof entries[0].name, "[%s]", tr("Current OS"));
}

static void set_default_entry()
{
  entry_count = 0;
  if (!os_bootable()) return;
  format_current_os();
  entries[0].type = ENTRY_IS_LAST_APP;
  entries[0].file_size = 0;
  entries[0].details = menu_info.installed;
  entries[0].details.description[0] = 0;
  entry_count = 1;
}

/**
 * Create scrolling text for long filenames
 * Creates a continuous scroll effect for text that exceeds visible area
 */
static void get_scrolling_text(const char *text, char *out, size_t out_size, int visible_chars)
{
  int len = strlen(text);
  int scroll_len = len + 3;
  uint32_t time_ms = ui_millis() - last_scrolling;
  int offset = (time_ms / SCROLL_DELAY_MS) % scroll_len;

  int i;
  for (i = 0; i < visible_chars && (size_t)i + 1 < out_size; i++)
  {
    int idx = (offset + i) % scroll_len;
    out[i] = idx < len ? text[idx] : ' ';
  }
  out[i] = '\0';
}

bool has_suffix(const char *filename, const char *suffix)
{
  size_t len_filename = strlen(filename);
  size_t len_suffix = strlen(suffix);
  if (len_filename < len_suffix) return false;
  return strcasecmp(filename + len_filename - len_suffix, suffix) == 0;
}

/* Query the journal only on mount. Keep the guidance separate from the
 * status line so an error or cancellation cannot hide the expected file. */
static void read_resume_hint(void)
{
  resume_hint[0]=0;
  menu_ready=false;
  memset(&menu_info,0,sizeof menu_info);
#if ENABLE_USB
  if (usb_msc_is_mounted() || tud_mounted()) return;
#endif
  language_load();
  const char *hint=os_menu_info(&menu_info);
  if (hint) strlcpy(resume_hint,hint,sizeof resume_hint);
  else menu_ready=true;
}

/* Look for the recorded filename first, then an exact renamed copy. Size
 * only filters candidates; a full read must validate the interrupted image.
 * The installer repeats all checks on Enter. Nothing boots on selection. */
static void identify_entries(const char *path)
{
  if (!menu_ready) return;
  bool pending=menu_info.wanted[0];
  if (pending) strlcpy(resume_hint,menu_info.wanted,sizeof resume_hint);
  for (int pass=0; pass<=(int)pending; pass++) {
    for (int i=0; i<entry_count; i++) {
      dir_entry_t *entry=&entries[i];
      if (entry->type!=ENTRY_IS_FILE) continue;
      if (pending) {
        bool renamed=strcasecmp(entry->name,menu_info.wanted)!=0;
        if (renamed!=pass) continue;
        if (!renamed) same_name=true;
        if (entry->file_size!=menu_info.wanted_bytes &&
            !(MODEL==2 && entry->file_size==menu_info.wanted_bytes+512)) continue;
      }
      char file[512];
      int n=snprintf(file,sizeof file,"%s/%s",path,entry->name);
      if (n<0 || (size_t)n>=sizeof file) continue;
      if (!pending) entry->hint=os_file_hint(file,&entry->details);
      else if (os_matches_pending(file)) {
        entry->hint=os_file_hint(file,&entry->details);
        selected_index=last_selected_index=pending_index=i;
        return;
      }
    }
  }
}

// Load directory entries into the global entries array
static void load_directory(const char *path)
{
  DIR dir;
  FILINFO fno;

  last_selected_index = selected_index = 0;
  pending_index=-1;
  same_name=false;
  update_required=1;
  set_default_entry();
  FRESULT res = f_opendir(&dir, path);
  if (res != FR_OK)
  {
    identify_entries(path);
    return;
  }
  while ((f_readdir(&dir, &fno)) == FR_OK && entry_count < MAX_ENTRIES)
  {
    if (fno.fname[0] == 0) break;                                // end of dir
    if (fno.fname[0] == '.') continue;                           // hide dotfiles
    if (fno.fattrib & AM_HID || fno.fattrib & AM_SYS) continue;  // hide hidden files
    if (has_suffix(fno.fname, ".uf2") == false) continue;        // hide non uf2 files

    strlcpy(entries[entry_count].name, fno.fname, sizeof(entries[entry_count].name));
    entries[entry_count].details=(os_details_t){0};
    entries[entry_count].hint=UF2_CHECK;

    // Determine if the entry is a directory and get file size
    entries[entry_count].type = (fno.fattrib & AM_DIR) ? ENTRY_IS_DIR : ENTRY_IS_FILE;
    entries[entry_count].file_size = (fno.fattrib & AM_DIR) ? 0 : fno.fsize;
    entry_count++;
  }
  f_closedir(&dir);
  identify_entries(path);
}

// Draw the title header
static void ui_draw_title(void)
{
  draw_rect_spi(UI_X, UI_Y, UI_X + UI_WIDTH - 1, UI_Y + HEADER_TITLE_HEIGHT, BLACK);
  const char *title="PicoCalc  Boot menu";
  if (sd_insert_state && menu_info.wanted[0])
    title=pending_index>=0 ? "OS switch interrupted" :
          same_name ? "Different UF2. Need original" : "Original UF2 missing";
  draw_text(UI_X + 2, UI_Y + 2, tr_fit(title,28), WHITE, BLACK);
  if (sd_insert_state && !menu_info.wanted[0] && language_available())
    draw_text(206,UI_Y+2,language_french() ? "L EN" : "L FR",CYAN,BLACK);
}

static void ui_draw_empty_tip()
{
  int y = UI_Y + UI_HEIGHT / 2;  // center
  int y_start = UI_Y + HEADER_TITLE_HEIGHT + PATH_HEADER_HEIGHT;
  draw_rect_spi(UI_X, y_start, UI_X + UI_WIDTH - 1, UI_Y + UI_HEIGHT - STATUS_BAR_HEIGHT - 1,
                COLOR_BG);

  draw_text(UI_X + 2, y + 2, tr("No .uf2 files in folder"), COLOR_FG, COLOR_BG);
  draw_text(UI_X + 2, y + 12 + 2, tr(menu_info.wanted[0] ?
            "Copy the original UF2 to the" : "Please copy .uf2 files to the"), COLOR_FG, COLOR_BG);
  draw_text(UI_X + 2, y + 24 + 2, language_french() ? FW_PATH : FW_PATH " folder", COLOR_FG, COLOR_BG);
}

// Draw the current path header
void text_directory_ui_update_path(void)
{
  char path_header[UI_WIDTH / 8];
  bool arrows=sd_insert_state && !resume_hint[0] && entry_count>1;
#if ENABLE_STM32_UPDATE
  arrows=arrows && !recovery;
#endif
  const char *keys=tr_fit("Up/Down",8);
  int color = COLOR_FG;
  if (!sd_insert_state)
  {
    strlcpy(path_header,tr("SD card not found"),sizeof path_header);
  }
  else if (resume_hint[0])
  {
    if (pending_index>=0 && menu_info.wanted[0])
      snprintf(path_header,sizeof path_header,"%s: %.24s",tr_fit("Verified",8),entries[pending_index].name);
    else strlcpy(path_header,menu_info.wanted[0] ? resume_hint : tr(resume_hint),sizeof path_header);
    color = YELLOW;
  }
  else
  {
    const char *prefix=tr_fit("Path: SD",12);
    int available=34-(int)strlen(prefix)-(arrows?(int)strlen(keys)+1:0);
    snprintf(path_header,sizeof path_header,"%s%.*s",prefix,available,current_path);
  }
  int y = UI_Y + HEADER_TITLE_HEIGHT;
  draw_rect_spi(UI_X, y, UI_X + UI_WIDTH - 1, y + PATH_HEADER_HEIGHT - 1, COLOR_BG);
  draw_text(UI_X + 2, y + 2, path_header, color, COLOR_BG);
  if (arrows) draw_text(UI_X + UI_WIDTH - 4 - CHAR_WIDTH * strlen(keys), y + 2, keys, COLOR_FG, COLOR_BG);
  draw_line_spi(UI_X, y + PATH_HEADER_HEIGHT - 2, UI_X + UI_WIDTH - 1, y + PATH_HEADER_HEIGHT - 2,
                COLOR_FG);
}

/* Shorten only the filename when the OS supplies a description. Long
 * names still scroll on selection, without moving the other columns. */
static int name_columns(const dir_entry_t *entry)
{
  return entry->details.description[0] ? SHORT_NAME_CHARS : FILE_NAME_VISIBLE_CHARS;
}

static int entry_y(int index)
{
  return LIST_Y + (index % ITEMS_PER_PAGE) * ROW_HEIGHT;
}

static void ui_draw_directory_entry(int index)
{
  const dir_entry_t *entry = &entries[index];
  int y = entry_y(index);
  bool selected = index == selected_index && (!menu_info.wanted[0] || pending_index >= 0);
  int fg = selected ? COLOR_BG : menu_info.wanted[0] ? GRAY : COLOR_FG;
  int bg = selected ? COLOR_HIGHLIGHT : COLOR_BG;
  if (selected) draw_rect_spi(UI_X, y - 1, UI_X + UI_WIDTH - 1, y + FONT_HEIGHT, bg);

  char name[sizeof entry->name + 1], visible[FILE_NAME_VISIBLE_CHARS + 1], size[20];
  snprintf(name, sizeof name, "%s%s", entry->name, entry->type == ENTRY_IS_DIR ? "/" : "");
  int width = name_columns(entry);
  if (strlen(name) <= (size_t)width) strcpy(visible, name);
  else if (selected) get_scrolling_text(name, visible, sizeof visible, width);
  else {
    memcpy(visible, name, width - 3);
    strcpy(visible + width - 3, "...");
  }
  format_file_size(entry->file_size, entry->type, size, sizeof size);
  draw_text(FILE_NAME_X, y, visible, fg, bg);
  if (entry->details.description[0])
    draw_text(DESCRIPTION_X, y, entry->details.description, fg, bg);
  draw_text(FILE_SIZE_X, y, size, fg, bg);
}

/* Metadata is cached at mount. Moving the highlight never opens an UF2.
 * Run uses the verified in-flash declaration, independent of SD filenames. */
static void ui_draw_version(void)
{
  int rows = entry_count - page_index;
  if (rows > ITEMS_PER_PAGE) rows = ITEMS_PER_PAGE;
  int y = LIST_Y + rows * ROW_HEIGHT + 4;
  draw_rect_spi(UI_X, y, UI_X + UI_WIDTH - 1, y + FONT_HEIGHT - 1, COLOR_BG);
  if (menu_info.wanted[0] && pending_index < 0) return;
  const dir_entry_t *entry = &entries[selected_index];
  if (entry->type == ENTRY_IS_DIR) return;
  bool installed = entry->type == ENTRY_IS_LAST_APP;
  const char *release = entry->details.release;
  draw_text(FILE_NAME_X, y, tr_fit(installed ? "Installed" : "SD version",13), CYAN, COLOR_BG);
  draw_text(DESCRIPTION_X, y, *release ? release : tr_fit("Unknown",19), COLOR_FG, COLOR_BG);
}

/**
 * Update only the selected entry row
 * This is an optimization to avoid redrawing the entire directory list
 * when only the selected entry needs to be updated (e.g., for scrolling text)
 */
static void ui_update_selected_entry()
{
  if (last_selected_index != selected_index)
  {
    int y = entry_y(last_selected_index);
    draw_rect_spi(UI_X, y - 1, UI_X + UI_WIDTH - 1, y + FONT_HEIGHT, COLOR_BG);
    ui_draw_directory_entry(last_selected_index);
    last_selected_index = selected_index;
  }
  ui_draw_directory_entry(selected_index);
}

static void ui_scroll_selected_entry()
{
  static uint32_t last_scroll_update = 0;
  uint32_t current_time = ui_millis();

  // Update scrolling text periodically
  if (current_time - last_scroll_update > SCROLL_UPDATE_MS)
  {
    last_scroll_update = current_time;
    // Only update the selected entry row if there are entries and a selected item might need
    // scrolling
    if (entry_count > 0 && selected_index >= 0 &&
        strlen(entries[selected_index].name) + (entries[selected_index].type == ENTRY_IS_DIR) >
            (size_t)name_columns(&entries[selected_index]))
    {
      ui_update_selected_entry();
    }
  }
}

static void ui_clear_directory_list(void)
{
  int y_start = UI_Y + HEADER_TITLE_HEIGHT + PATH_HEADER_HEIGHT;

  for (int i = 1; i < entry_count; i++)
  {
    entries[i].name[0] = 0;
    entries[i].type = 0;
    entries[i].file_size = 0;
  }

  draw_rect_spi(UI_X, y_start, UI_X + UI_WIDTH - 1, UI_Y + UI_HEIGHT - STATUS_BAR_HEIGHT - 1,
                COLOR_BG);

  menu_info=(menu_info_t){0};
  pending_index=-1;
  set_default_entry();
  last_selected_index = 0;
  selected_index = 0;
  if (entry_count) ui_update_selected_entry();
}

/* Reserve these rows even with a full folder. A RAM image is only a
 * hint at this point, and the launched program has full hardware access. */
static void draw_hint(int y, int color, const char *english)
{
  draw_text(FILE_NAME_X, y, tr(english), color, COLOR_BG);
}

static void ui_draw_hints(void)
{
  draw_rect_spi(UI_X, HINT_Y, UI_X + UI_WIDTH - 1, STARTUP_HINT_Y - 1, COLOR_BG);
  if (!entry_count || menu_info.wanted[0] || recovery) return;
  const dir_entry_t *item=&entries[selected_index];
  if (item->type==ENTRY_IS_FILE && item->hint==UF2_RAM)
  {
    draw_hint(HINT_Y, CYAN, "Temporary run. No installation.");
    draw_hint(HINT_Y+16, YELLOW, "Can write to flash and SD.");
    draw_hint(HINT_Y+32, WHITE, os_bootable() ? "Restart to return to the OS." :
                                               "Restart with F1 for the menu.");
    return;
  }
  if (item->type==ENTRY_IS_LAST_APP)
    draw_hint(HINT_Y, WHITE, "Start installed OS. No update.");
  else if (item->type==ENTRY_IS_FILE && item->hint==UF2_RUN)
    draw_hint(HINT_Y, WHITE, "Same OS. Check file, then run.");
  else if (item->type==ENTRY_IS_FILE && item->hint==UF2_REVIEW)
    draw_hint(HINT_Y, WHITE, "Review first. Esc cancels.");
  draw_hint(HINT_Y+16, WHITE, "Alt+, dim         Alt+. brighten");
  draw_hint(HINT_Y+32, WHITE, "Alt+Space  Keyboard light");
}

static void ui_draw_help(void)
{
  draw_filled_rect(UI_X, UI_Y, UI_WIDTH, UI_HEIGHT, COLOR_BG);
  draw_text(FILE_NAME_X, 26, "Boot menu  Help", CYAN, COLOR_BG);
  draw_hint(46, WHITE, "Hold F1 at startup with the SD.");
  draw_hint(62, WHITE, "[Run] starts the installed OS.");
  draw_hint(78, WHITE, "Choose an SD file to update.");
  draw_hint(100, CYAN, "Switching OS");
  draw_hint(116, WHITE, "Save your files before leaving.");
  draw_hint(132, WHITE, "A: internal disk    B: SD card");
  draw_hint(148, WHITE, "Restore A: with the same SD.");
  draw_hint(170, CYAN, "F4  Check BIOS before updating");
  draw_hint(186, WHITE, "Copy new versions from a PC.");
  draw_text(FILE_NAME_X, 202, "SD:" IMAGE_PATH, WHITE, COLOR_BG);
  draw_hint(224, CYAN, "Alt+, dim         Alt+. brighten");
  draw_hint(240, WHITE, "Alt+Space  Keyboard light");
  if (language_available())
    draw_hint(260, WHITE, "L  Change language in Boot menu");
  else
    draw_text(FILE_NAME_X, 260, "French: SD:" LANGUAGE_PACK, WHITE, COLOR_BG);
  draw_hint(282, CYAN, "Esc  Back");
}

// Draw the directory list
static void ui_draw_directory_list(void)
{
  page_index = (selected_index / ITEMS_PER_PAGE) * ITEMS_PER_PAGE;
  if (page_index != last_page_index || update_required)
  {
    if (!entry_count || (entry_count == 1 && entries[0].type == ENTRY_IS_LAST_APP))
      ui_draw_empty_tip();
    else
      draw_rect_spi(UI_X, LIST_Y, UI_X + UI_WIDTH - 1, UI_Y + UI_HEIGHT - STATUS_BAR_HEIGHT - 1,
                    COLOR_BG);
    last_page_index = page_index;
    last_selected_index = selected_index;
    update_required = 1;
  }
  if (update_required && !recovery)
    draw_hint(STARTUP_HINT_Y, CYAN, "F1 Help   Hold F1 at boot with SD");
  if (!entry_count) return;
  last_scrolling = ui_millis();
  if (update_required)
  {
    for (int i = page_index; i < page_index + ITEMS_PER_PAGE; i++)
    {
      if (i >= entry_count) break;
      // Draw the entry using the helper function
      if (i != selected_index) ui_draw_directory_entry(i);
    }
  }
  ui_update_selected_entry();
  ui_draw_hints();
  ui_draw_version();
  update_required = 0;
}

// Draw the status bar
static void ui_draw_status_bar(void)
{
  int y = UI_Y + UI_HEIGHT - STATUS_BAR_HEIGHT;
  draw_rect_spi(UI_X, y, UI_X + UI_WIDTH - 1, UI_Y + UI_HEIGHT - 1, COLOR_BG);
  draw_line_spi(UI_X, y, UI_X + UI_WIDTH - 1, y, COLOR_FG);
  char truncated_message[UI_WIDTH / 8];
  strlcpy(truncated_message, tr(status_message), sizeof(truncated_message));
  draw_text(UI_X + 2, y + 2, truncated_message, COLOR_FG, COLOR_BG);
}

void text_directory_ui_update_title()
{
  // Battery icon
  char buf[8];
  int pcnt = keypad_get_battery();
  if (pcnt < 0 || pcnt > 100) return;
  int level = pcnt * 13 / 100;
  int pad = 0;
  sprintf(buf, "%d%%", pcnt);
  int y = UI_Y;
  if (pcnt < 10)
  {
    pad = 8;
  }
  else if (pcnt >= 10 && pcnt < 100)
  {
    pad = 0;
  }
  else if (pcnt == 100)
  {
    pad = -8;
  }

  draw_rect_spi(UI_X + UI_WIDTH - 16 - 20 - 5 - 8, y, UI_X + UI_WIDTH - 1, y + HEADER_TITLE_HEIGHT,
                COLOR_BG);
  draw_text(UI_X + UI_WIDTH - 16 - 20 - 5 + pad, y + 2, buf, COLOR_FG, COLOR_BG);
  // The terminal extends 16 pixels from the origin, inclusive.
  draw_battery_icon(UI_X + UI_WIDTH - 17, y + 4, level);
}

static void ui_set_default_status()
{
#if ENABLE_STM32_UPDATE
  if (recovery)
  {
    text_directory_ui_set_status("Recovery   F4  BIOS update");
    return;
  }
#define BIOS_HINT tr_fit("F4  Check BIOS",15)
#else
#define BIOS_HINT ""
#endif
  if (!sd_insert_state) return;
  if (menu_info.wanted[0] && pending_index<0) {
    text_directory_ui_set_status("Copy to " FW_PATH ". Reinsert SD.");
    return;
  }
  if (!entry_count) {
    text_directory_ui_set_status(BIOS_HINT);
    return;
  }
  const dir_entry_t *entry=&entries[selected_index];
  const char *status;
  if (entry->type==ENTRY_IS_DIR) status="Enter  Open";
  else if (entry->type==ENTRY_IS_LAST_APP || entry->hint==UF2_RUN) status="Enter  Run";
  else if (pending_index<0 && entry->hint==UF2_RAM) status="Enter  Run RAM";
  else if (pending_index>=0 || entry->hint==UF2_REVIEW) status="Enter  Review";
  else status="Enter  Check";
  char bar[35];
  snprintf(bar,sizeof bar,"%-17s%s",tr_fit(status,16),BIOS_HINT);
  text_directory_ui_set_status(bar);
#undef BIOS_HINT
}

// Refresh the entire UI
static void ui_refresh(void)
{
  ui_draw_title();
  text_directory_ui_update_path();
  ui_draw_directory_list();
  text_directory_ui_update_title();
  ui_set_default_status();
}

void move_selection(int dir)
{
  last_selected_index = selected_index;

  if (!entry_count || menu_info.wanted[0]) return;
  selected_index = (selected_index + dir) % entry_count;
  if (selected_index < 0)
  {
    selected_index += entry_count;
  }

  ui_draw_directory_list();
  ui_set_default_status();
}

static bool selected_path(char *out, size_t size)
{
  int n = snprintf(out, size, "%s/%s", current_path, entries[selected_index].name);
  if (n >= 0 && (size_t)n < size) return true;
  text_directory_ui_set_status("Path too long");
  return false;
}

void enter_dir(void)
{
  char new_path[512];
  if (!selected_path(new_path, sizeof new_path)) return;
  strlcpy(current_path, new_path, sizeof(current_path));
  load_directory(current_path);
  text_directory_ui_update_path();
  ui_draw_directory_list();
  ui_set_default_status();
}

void leave_dir(void)
{
  if (strcmp(current_path, FW_PATH) != 0)
  {
    char *last_slash = strrchr(current_path, '/');
    if (last_slash) *last_slash = '\0';
    if (current_path[0] == '\0') strlcpy(current_path, FW_PATH, sizeof(current_path));
    load_directory(current_path);
    text_directory_ui_update_path();
    ui_draw_directory_list();
    ui_set_default_status();
  }
}

#if ENABLE_STM32_UPDATE
void text_directory_ui_check_controller(void)
{
  recovery = controller_in_recovery();
  if (recovery)
  {
    update_required=1;
    text_directory_ui_update_path();
    ui_draw_directory_list();
  }
  ui_set_default_status();
}
#endif

// Handle key events for navigation and selection
void process_key_event()
{
  int key = keypad_get_key();
  if (!recovery) lighting_poll(key==KEY_ENTER || key==KEY_F4);
  /* Keep polling hot-plug and USB in the main loop. Dismissing Help
   * never forwards a pending Enter to the selected file. */
  if (help_open)
  {
    if (key==KEY_ESC || key==0x1b || key==KEY_F1 || key==KEY_BACKSPACE)
    {
      help_open=false;
      status_message[0]=0;
      update_required=1;
      ui_refresh();
    }
    return;
  }
  if ((key > 0 && status_kind != STATUS_NORMAL) ||
      (status_kind == CANCELLED && ui_millis() - cancelled_at >= 1500u))
  {
    ui_set_default_status();
  }
  if (key <= 0)
  {
    return;
  }

#if ENABLE_STM32_UPDATE
  if (key == KEY_F4)
  {
    const char *result = controller_update();
    recovery = controller_in_recovery();
    status_message[0] = 0;
    update_required = 1;
    ui_refresh();
    text_directory_ui_switch_result(result);
    return;
  }
  if (recovery)
  {
    ui_set_default_status();
    return;
  }
#endif
  switch (key)
  {
    case KEY_F1:
    case 'h':
    case 'H':
    case '?':
      if (sd_insert_state)
      {
        help_open=true;
        ui_draw_help();
      }
      break;
    case 'l':
    case 'L':
      if (!language_available() || !sd_insert_state || !os_online()) break;
#if ENABLE_USB
      if (usb_msc_is_mounted() || tud_mounted()) break;
#endif
      if (!language_toggle())
      {
        text_directory_ui_switch_result("Language not saved");
        break;
      }
      if (entry_count && entries[0].type==ENTRY_IS_LAST_APP) format_current_os();
      update_required=1;
      status_message[0]=0;
      ui_refresh();
      break;
    case KEY_ARROW_UP:
      move_selection(-1);
      break;
    case KEY_ARROW_DOWN:
      move_selection(1);
      break;
    case KEY_ENTER:
      /* Run and Run RAM can bypass the installation prompt. In the
       * dark, consume this press so the user can read the action. */
      if (!lighting_confirm()) return;
      if (menu_info.wanted[0] && pending_index<0) {
        ui_set_default_status();
        return;
      }
      if (entry_count == 0)
      {
        if (os_bootable() && final_callback) final_callback(NULL);
      }
      if (entry_count > 0)
      {
        switch (entries[selected_index].type)
        {
          case ENTRY_IS_DIR:
            enter_dir();
            break;
          case ENTRY_IS_LAST_APP:
            if (final_callback)
            {
              final_callback(NULL);
            }
            break;
          default:
            if (final_callback)
            {
              char final_selected[512];
              if (selected_path(final_selected, sizeof final_selected)) final_callback(final_selected);
            }
        }
      }
      break;
    case KEY_BACKSPACE:
      leave_dir();
      break;
    default:
      break;
  }
}

// Public API: Set the final selection callback
void text_directory_ui_set_final_callback(final_selection_callback_t callback)
{
  final_callback = callback;
}

// Public API: Initialize the UI
void text_directory_ui_init(const char *selection)
{
  help_open=false;
  update_required = 1;
  draw_filled_rect(UI_X, UI_Y, UI_WIDTH, UI_HEIGHT, COLOR_BG);
  if (!selection) strlcpy(current_path, FW_PATH, sizeof(current_path));
  status_message[0]=0;
  read_resume_hint();
  load_directory(current_path);
  if (selection && !menu_info.wanted[0])
  {
    const char *leaf = strrchr(selection, '/');
    leaf = leaf ? leaf + 1 : selection;
    for (int i = 0; i < entry_count; i++)
    {
      if (entries[i].type==ENTRY_IS_FILE && strcmp(entries[i].name, leaf) == 0)
      {
        last_selected_index = selected_index = i;
        break;
      }
    }
  }
  ui_refresh();
  last_scrolling = ui_millis();
}

// Public API: Set a status message
void text_directory_ui_set_status(const char *msg)
{
  status_kind = STATUS_NORMAL;
  if (strcmp(status_message, msg) == 0)
  {
    return;
  }
  strlcpy(status_message, msg, sizeof(status_message));
  ui_draw_status_bar();
}

void text_directory_ui_switch_result(const char *error)
{
  bool cancelled = !strcmp(error,SWITCH_CANCELLED) || !strcmp(error,RESUME_REQUIRED);
  if (cancelled && ui_confirmation_error())
  {
    error = ui_confirmation_error();
    cancelled = false;
  }
  text_directory_ui_set_status(error);
  cancelled |= strcmp(error,"Update cancelled")==0 || strcmp(error,"BIOS updated")==0 ||
               strcmp(error,"Update timed out")==0;
  status_kind = cancelled ? CANCELLED : STATUS_ERROR;
  if (cancelled) cancelled_at = ui_millis();
}

void ui_bat_update(void)
{
  static uint32_t last_bat_update = 0;
  uint32_t uptime_ms = ui_millis();

  if (uptime_ms - last_bat_update < BAT_UPDATE_MS)
  {
    return;
  }

  last_bat_update = uptime_ms;
  text_directory_ui_update_title();
}

void ui_sd_remount()
{
  // Once reinserted, update the UI and reinitialize filesystem
  text_directory_ui_set_status("Remounting...");
  bool mounted = false;
  for (int retry = 5; retry > 0 && !mounted; retry--)
  {
    sleep_ms(500);
    mounted = fs_init();
  }

  if (!mounted)
  {
    text_directory_ui_set_status("Failed to remount SD card!");
    sleep_ms(2000);
    reboot();
    return;
  }

  // Refresh the directory listing
  lighting_start(false);
  read_resume_hint();
  load_directory(current_path);
  update_required = 1;

  ui_refresh();
}

void ui_sd_removed()
{
  help_open=false;
  fs_deinit();

  // The card may have been removed while the confirmation occupied the screen.
  ui_draw_title();
  text_directory_ui_set_status("SD card removed.");

  text_directory_ui_update_path();
  ui_clear_directory_list();

  // Wait until the SD card is reinserted
  while (!sd_card_inserted())
  {
    ui_bat_update();
    process_key_event();

    sleep_ms(20);
  }

  ui_sd_remount();
}

#if ENABLE_USB
void ui_usb_mount()
{
  if (help_open)
  {
    help_open=false;
    ui_draw_title();
    text_directory_ui_update_path();
  }
  fs_deinit();

  text_directory_ui_set_status("USB is connected");

  //text_directory_ui_update_path();
  ui_clear_directory_list();

  // Run mass storage until usb is disconnected
  while (usb_msc_is_mounted())
  {
    tud_task();
    __wfe();
  }

  ui_sd_remount();
}
#endif

// Public API: Main event loop for the UI
void text_directory_ui_run(void)
{
  if (sd_card_inserted()) process_key_event();

  if (!help_open)
  {
    ui_scroll_selected_entry();
    ui_bat_update();
  }

  // Check for SD card removal during runtime
  if (!sd_card_inserted())
  {
    ui_sd_removed();
  }
#if ENABLE_USB
  tud_task();

  if (usb_msc_is_mounted())
  {
    ui_usb_mount();
  }
#endif

}
