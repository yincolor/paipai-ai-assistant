#ifndef ADA_I18N_H
#define ADA_I18N_H

#include <glib.h>

typedef enum {
    ADA_LANG_EN = 0,
    ADA_LANG_ZH = 1
} AdaLang;

/* Parses --lang zh|en from argv (removing it from argv), otherwise detects
 * the language from LC_ALL / LC_MESSAGES / LANG (defaults to English). */
void ada_i18n_init(int *argc, char ***argv);

/* Sets active language from "zh"/"en" (also accepts zh_CN / en_US etc.). */
gboolean ada_i18n_set_lang(const char *code);

AdaLang ada_i18n_lang(void);
const char *ada_i18n_lang_code(void);

/* Translate a Chinese source string to English when active language is EN.
 * Unknown strings are returned unchanged. */
const char *ada_tr(const char *zh);

#define tr(zh) ada_tr(zh)
#define T(zh, en) (ada_i18n_lang() == ADA_LANG_ZH ? (zh) : (en))

#endif
