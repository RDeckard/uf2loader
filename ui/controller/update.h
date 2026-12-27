#pragma once
#include <stdbool.h>
int controller_light(unsigned reg,int value);
bool controller_in_recovery(void);
void controller_cancel_registration(void);
const char *controller_update(void);
