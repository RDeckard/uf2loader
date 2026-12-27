#pragma once
#include <stdbool.h>
void lighting_start(bool reset_keyboard);
void lighting_poll(bool leaving);
bool lighting_visible(void);
bool lighting_confirm(void);
