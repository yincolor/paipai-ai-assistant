#include "i18n.h"

#include <QByteArray>
#include <QStringList>

#include <array>
#include <cstdio>
#include <cstring>

namespace ada {
namespace {

UiLanguage g_language = UiLanguage::En;
bool g_forcedByCli = false;

bool parseCode(const QString &raw, UiLanguage *out)
{
    const QString s = raw.trimmed().toLower();
    if (s.startsWith(QLatin1String("zh"))) {
        *out = UiLanguage::Zh;
        return true;
    }
    if (s.startsWith(QLatin1String("en"))) {
        *out = UiLanguage::En;
        return true;
    }
    return false;
}

bool detectFromValue(const QString &value, UiLanguage *out)
{
    const QStringList parts = value.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (parseCode(part, out))
            return true;
    }
    return false;
}

void detectSystemLanguage()
{
    static constexpr std::array<const char *, 4> vars = {
        "LC_ALL", "LC_MESSAGES", "LANG", "LANGUAGE"};
    for (const char *name : vars) {
        const QByteArray val = qgetenv(name).trimmed();
        if (val.isEmpty())
            continue;
        if (val.compare("C", Qt::CaseInsensitive) == 0 ||
            val.startsWith("C.") || val.compare("POSIX", Qt::CaseInsensitive) == 0)
            continue;
        UiLanguage lang;
        if (detectFromValue(QString::fromLocal8Bit(val), &lang)) {
            g_language = lang;
            return;
        }
        break;
    }
    g_language = UiLanguage::En;
}

} // namespace

void i18nInit(int &argc, char **argv)
{
    g_language = UiLanguage::En;
    g_forcedByCli = false;
    int out = 1;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (std::strcmp(arg, "--lang") == 0) {
            if (i + 1 < argc) {
                UiLanguage lang;
                if (parseCode(QString::fromLocal8Bit(argv[i + 1]), &lang)) {
                    g_language = lang;
                    g_forcedByCli = true;
                } else {
                    std::fprintf(stderr, "Invalid --lang value: %s (expected zh or en)\n",
                                 argv[i + 1]);
                }
                ++i;
            } else {
                std::fprintf(stderr, "Missing value for --lang (expected zh or en)\n");
            }
            continue;
        }
        if (std::strncmp(arg, "--lang=", 7) == 0) {
            UiLanguage lang;
            if (parseCode(QString::fromLocal8Bit(arg + 7), &lang)) {
                g_language = lang;
                g_forcedByCli = true;
            } else {
                std::fprintf(stderr, "Invalid --lang value: %s (expected zh or en)\n",
                             arg + 7);
            }
            continue;
        }
        argv[out++] = argv[i];
    }
    argv[out] = nullptr;
    argc = out;
    if (!g_forcedByCli)
        detectSystemLanguage();
}

bool i18nForcedByCli()
{
    return g_forcedByCli;
}

bool i18nSetLanguage(const QString &code)
{
    UiLanguage lang;
    if (!parseCode(code, &lang))
        return false;
    g_language = lang;
    return true;
}

UiLanguage i18nLanguage()
{
    return g_language;
}

QString i18nLanguageCode()
{
    return g_language == UiLanguage::Zh ? QStringLiteral("zh") : QStringLiteral("en");
}

QString i18nText(const char *zh, const char *en)
{
    if (g_language == UiLanguage::Zh)
        return QString::fromUtf8(zh ? zh : "");
    return QString::fromUtf8(en ? en : (zh ? zh : ""));
}

} // namespace ada
