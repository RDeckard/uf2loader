#pragma once
#include <stdbool.h>
#define BIOS_DIR "/UF2Loader/STM32/"
#define IMAGE_PATH BIOS_DIR "UPDATE.PCR"
#define RESCUE_PATH BIOS_DIR "RESCUE.PCR"
int controller_light(unsigned reg,int value);
bool controller_in_recovery(void);
void controller_cancel_registration(void);
const char *controller_update(void);
