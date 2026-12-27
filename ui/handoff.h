#pragma once
#include <stdbool.h>
#include <hardware/structs/watchdog.h>

/* PCLANG1 shares only two otherwise idle registers with the one-shot menu
 * command. Do not set scratch[0], the resident's command marker. */
#define LANGUAGE_MAGIC 0x50434c31u
static inline void language_discard(void)
{
    if (watchdog_hw->scratch[1]==LANGUAGE_MAGIC) {
        watchdog_hw->scratch[1]=0;
        watchdog_hw->scratch[2]=0;
    }
}

static inline void language_send(bool french)
{
    watchdog_hw->scratch[2]=french ? 0x4c316672u : 0x4c31656eu;
    watchdog_hw->scratch[1]=LANGUAGE_MAGIC;
}
