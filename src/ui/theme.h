#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QObject>
#include <QPalette>
#include <QString>
#include <QStringList>

namespace ada {

enum class ThemeMode { System, Light, Dark };

struct ThemeColors {
    QColor window;
    QColor base;
    QColor alternateBase;
    QColor text;
    QColor windowText;
    QColor button;
    QColor buttonText;
    QColor placeholder;
    QColor border;
    QColor highlight;
    QColor highlightedText;
    QColor link;
    QColor mid;
    QColor tooltipBase;
    QColor tooltipText;

    QColor userBar;
    QColor userBg;
    QColor userText;
    QColor aiBar;
    QColor toolBar;
    QColor errorColor;
    QColor systemBar;
};

ThemeMode parseThemeMode(const QString &code);
QString themeModeCode(ThemeMode mode);
bool isDarkTheme();
ThemeMode currentThemeMode();
const ThemeColors &themeColors();

// Applies Fusion style + palette for the requested mode. Returns true for dark.
bool applyTheme(const QString &code);

QIcon themeIcon(const QString &name);
void clearThemeIconCache();

// Application font: system UI family first, then installed CJK-capable
// fallbacks in a stable preference order. Point size is clamped to 8..32.
QStringList appFontFamilies();
QFont makeAppFont(int pointSize);
void applyAppFont(int pointSize);

class ThemeManager : public QObject {
    Q_OBJECT
public:
    explicit ThemeManager(QObject *parent = nullptr) : QObject(parent) {}

signals:
    void themeChanged();
};

ThemeManager &themeManager();

} // namespace ada
