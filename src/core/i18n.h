#pragma once

#include <QString>

namespace ada {

enum class UiLanguage { Zh, En };

// Removes --lang zh|en / --lang=zh|en from argv and sets the initial UI
// language (CLI override, otherwise system locale, default English).
void i18nInit(int &argc, char **argv);
bool i18nForcedByCli();
bool i18nSetLanguage(const QString &code);
UiLanguage i18nLanguage();
QString i18nLanguageCode();
QString i18nText(const char *zh, const char *en);

inline QString T(const char *zh, const char *en)
{
    return i18nText(zh, en);
}

} // namespace ada
