/*
 * text_directory_ui.h
 *
 */

#ifndef TEXT_DIRECTORY_UI_H
#define TEXT_DIRECTORY_UI_H

#include <stdbool.h>
#include <stdint.h>

#define ITEMS_PER_PAGE 14
#define FONT_HEIGHT 12
#define ENTRY_PADDING 2
#define BAT_UPDATE_MS 60000
#define SCROLL_UPDATE_MS 500
// Callback type: invoked when the user makes a final selection. The selected path is passed as an argument.
typedef void (*final_selection_callback_t)(const char *selected_path);

// Restore a selection by path only when remounting the same card.
void text_directory_ui_init(const char *selection);

uint32_t ui_millis(void);
const char *ui_confirmation_error(void);

// Run the main event loop for the directory navigation UI. This function polls for key events,
// updates the selection cursor, and processes directory changes.
void text_directory_ui_run(void);
#if ENABLE_STM32_UPDATE
void text_directory_ui_check_controller(void);
#endif

// Register a callback that will be called when the final selection is made.
void text_directory_ui_set_final_callback(final_selection_callback_t callback);

// A newer status always supersedes any pending cancellation notice.
void text_directory_ui_set_status(const char *msg);
void text_directory_ui_switch_result(const char *error);

void text_directory_ui_update_path();

void text_directory_ui_update_title();

#endif // TEXT_DIRECTORY_UI_H
