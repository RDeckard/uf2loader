#pragma once
#include <stdbool.h>

#define LANGUAGE_PACK "/UF2Loader/i18n.fr.txt"

void language_load(void);
bool language_available(void);
bool language_french(void);
bool language_toggle(void);
const char *tr_fit(const char *english, unsigned columns);

static inline const char *tr(const char *english)
{
    return tr_fit(english,33);
}
