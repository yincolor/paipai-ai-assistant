#include "theme.h"

#include "core/i18n.h"

#include <QApplication>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QStyle>
#include <QStyleFactory>
#include <QSvgRenderer>

namespace ada {
namespace {

bool g_systemCaptured = false;
QPalette g_systemPalette;
ThemeMode g_mode = ThemeMode::System;
bool g_dark = false;
QHash<QString, QIcon> g_iconCache;

// Renders bundled SVG icons with QSvgRenderer directly. Relying on QIcon(path)
// requires the optional qsvgicon icon-engine plugin, which is packaged
// separately on newer distributions (e.g. Debian's qt6-svg-plugins, notably
// missing in minimal installs/Qt 6.10 environments), causing buttons to lose
// all icons. QtSvg itself is already a required link dependency.
class SvgIconEngine final : public QIconEngine {
public:
    explicit SvgIconEngine(const QString &path)
        : m_path(path)
    {
    }

    QIconEngine *clone() const override
    {
        return new SvgIconEngine(m_path);
    }

    QString key() const override
    {
        return QStringLiteral("ada-svg:") + m_path;
    }

    bool isNull() override
    {
        return !QFile::exists(m_path);
    }

    QSize actualSize(const QSize &size, QIcon::Mode, QIcon::State) override
    {
        return size;
    }

    QList<QSize> availableSizes(QIcon::Mode, QIcon::State) override
    {
        return {QSize(16, 16), QSize(20, 20), QSize(24, 24),
                QSize(32, 32), QSize(48, 48), QSize(64, 64)};
    }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode,
               QIcon::State) override
    {
        if (!painter || rect.isEmpty())
            return;
        render(painter, QRectF(rect), mode);
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        if (size.isEmpty())
            return {};
        const qreal factor = scale > 0.0 ? scale : 1.0;
        const QSize pixelSize(qMax(1, qRound(size.width() * factor)),
                              qMax(1, qRound(size.height() * factor)));
        QPixmap pm(pixelSize);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        render(&p, QRectF(QPointF(0, 0), QSizeF(pixelSize)), mode);
        p.end();
        pm.setDevicePixelRatio(factor);
        return pm;
    }

private:
    void render(QPainter *painter, const QRectF &target, QIcon::Mode mode) const
    {
        QSvgRenderer renderer(m_path);
        if (!renderer.isValid())
            return;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        if (mode == QIcon::Disabled)
            painter->setOpacity(painter->opacity() * 0.4);
        renderer.render(painter, target);
        painter->restore();
    }

    QString m_path;
};

QIcon makeSvgIcon(const QString &path)
{
    if (!QFile::exists(path))
        return QIcon();
    return QIcon(new SvgIconEngine(path));
}

ThemeColors makeColors(bool dark)
{
    ThemeColors c;
    if (!dark) {
        c.window = QColor(0xf6, 0xf7, 0xf9);
        c.base = QColor(0xff, 0xff, 0xff);
        c.alternateBase = QColor(0xf0, 0xf2, 0xf5);
        c.text = QColor(0x1f, 0x23, 0x28);
        c.windowText = QColor(0x1f, 0x23, 0x28);
        c.button = QColor(0xf3, 0xf4, 0xf6);
        c.buttonText = QColor(0x1f, 0x23, 0x28);
        c.placeholder = QColor(0x6b, 0x72, 0x80);
        c.border = QColor(0xd0, 0xd7, 0xde);
        c.highlight = QColor(0x25, 0x63, 0xeb);
        c.highlightedText = QColor(0xff, 0xff, 0xff);
        c.link = QColor(0x25, 0x63, 0xeb);
        c.mid = QColor(0x7c, 0x8a, 0x9e);
        c.tooltipBase = QColor(0xff, 0xff, 0xff);
        c.tooltipText = QColor(0x1f, 0x23, 0x28);
        c.userBar = QColor(0x16, 0xa3, 0x4a);
        c.userBg = QColor(0xe8, 0xf7, 0xec);
        c.userText = QColor(0x14, 0x26, 0x1a);
        c.aiBar = QColor(0x7c, 0x8a, 0x9e);
        c.toolBar = QColor(0x25, 0x63, 0xeb);
        c.errorColor = QColor(0xdc, 0x26, 0x26);
        c.systemBar = QColor(0x94, 0xa3, 0xb8);
    } else {
        c.window = QColor(0x17, 0x19, 0x1c);
        c.base = QColor(0x1f, 0x22, 0x26);
        c.alternateBase = QColor(0x26, 0x2a, 0x30);
        c.text = QColor(0xe6, 0xe8, 0xeb);
        c.windowText = QColor(0xe6, 0xe8, 0xeb);
        c.button = QColor(0x2a, 0x2e, 0x34);
        c.buttonText = QColor(0xe6, 0xe8, 0xeb);
        c.placeholder = QColor(0x8a, 0x91, 0x9c);
        c.border = QColor(0x3a, 0x3f, 0x46);
        c.highlight = QColor(0x3b, 0x82, 0xf6);
        c.highlightedText = QColor(0xff, 0xff, 0xff);
        c.link = QColor(0x60, 0xa5, 0xfa);
        c.mid = QColor(0x8a, 0x99, 0xad);
        c.tooltipBase = QColor(0x2a, 0x2e, 0x34);
        c.tooltipText = QColor(0xe6, 0xe8, 0xeb);
        c.userBar = QColor(0x34, 0xd3, 0x99);
        c.userBg = QColor(0x14, 0x3a, 0x27);
        c.userText = QColor(0xe6, 0xf5, 0xea);
        c.aiBar = QColor(0x8a, 0x99, 0xad);
        c.toolBar = QColor(0x60, 0xa5, 0xfa);
        c.errorColor = QColor(0xf8, 0x71, 0x71);
        c.systemBar = QColor(0x64, 0x74, 0x8b);
    }
    return c;
}

QPalette makePalette(const ThemeColors &c, bool dark)
{
    QPalette p;
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.windowText);
    p.setColor(QPalette::Base, c.base);
    p.setColor(QPalette::AlternateBase, c.alternateBase);
    p.setColor(QPalette::ToolTipBase, c.tooltipBase);
    p.setColor(QPalette::ToolTipText, c.tooltipText);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::Button, c.button);
    p.setColor(QPalette::ButtonText, c.buttonText);
    p.setColor(QPalette::BrightText, c.highlightedText);
    p.setColor(QPalette::Highlight, c.highlight);
    p.setColor(QPalette::HighlightedText, c.highlightedText);
    p.setColor(QPalette::Link, c.link);
    p.setColor(QPalette::LinkVisited, c.link);
    p.setColor(QPalette::PlaceholderText, c.placeholder);
    p.setColor(QPalette::Mid, c.mid);
    p.setColor(QPalette::Dark, dark ? QColor(0x10, 0x12, 0x15) : QColor(0xc4, 0xcb, 0xd4));
    p.setColor(QPalette::Light, dark ? QColor(0x3a, 0x40, 0x48) : QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::Midlight, dark ? QColor(0x30, 0x35, 0x3c) : QColor(0xe6, 0xea, 0xef));
    p.setColor(QPalette::Shadow, dark ? QColor(0x08, 0x09, 0x0b) : QColor(0x9a, 0xa3, 0xae));

    const QColor disabled = dark ? QColor(0x6e, 0x74, 0x7d) : QColor(0x9a, 0xa1, 0xaa);
    p.setColor(QPalette::Disabled, QPalette::Text, disabled);
    p.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
    p.setColor(QPalette::Disabled, QPalette::Base, dark ? QColor(0x1a, 0x1d, 0x21) : QColor(0xf2, 0xf3, 0xf5));
    p.setColor(QPalette::Disabled, QPalette::Button, dark ? QColor(0x23, 0x27, 0x2c) : QColor(0xee, 0xf0, 0xf3));
    p.setColor(QPalette::Disabled, QPalette::Highlight, disabled);
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, c.highlightedText);
    return p;
}

} // namespace

ThemeMode parseThemeMode(const QString &code)
{
    const QString v = code.trimmed().toLower();
    if (v == QLatin1String("light") || v == QLatin1String("明亮"))
        return ThemeMode::Light;
    if (v == QLatin1String("dark") || v == QLatin1String("暗黑") || v == QLatin1String("暗色"))
        return ThemeMode::Dark;
    return ThemeMode::System;
}

QString themeModeCode(ThemeMode mode)
{
    switch (mode) {
    case ThemeMode::Light:
        return QStringLiteral("light");
    case ThemeMode::Dark:
        return QStringLiteral("dark");
    case ThemeMode::System:
    default:
        return QStringLiteral("system");
    }
}

bool isDarkTheme()
{
    return g_dark;
}

ThemeMode currentThemeMode()
{
    return g_mode;
}

const ThemeColors &themeColors()
{
    static ThemeColors light = makeColors(false);
    static ThemeColors dark = makeColors(true);
    return g_dark ? dark : light;
}

bool applyTheme(const QString &code)
{
    if (!g_systemCaptured) {
        if (qobject_cast<QApplication *>(QCoreApplication::instance()))
            g_systemPalette = QApplication::palette();
        g_systemCaptured = true;
    }
    g_mode = parseThemeMode(code);
    bool dark = false;
    if (g_mode == ThemeMode::Dark) {
        dark = true;
    } else if (g_mode == ThemeMode::Light) {
        dark = false;
    } else {
        dark = g_systemPalette.color(QPalette::Window).lightness() < 128;
    }
    g_dark = dark;

    if (QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance())) {
        if (!app->style() ||
            app->style()->objectName().compare(QStringLiteral("fusion"), Qt::CaseInsensitive) != 0) {
            if (QStyle *fusion = QStyleFactory::create(QStringLiteral("Fusion")))
                app->setStyle(fusion);
        }
        const ThemeColors &c = themeColors();
        app->setPalette(makePalette(c, dark));
    }

    g_iconCache.clear();
    emit themeManager().themeChanged();
    return dark;
}

QStringList appFontFamilies()
{
    QFont base = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    if (base.family().isEmpty())
        base = QApplication::font();

    QStringList families;
    const QString systemFamily = QFontInfo(base).family();
    if (!systemFamily.isEmpty())
        families.append(systemFamily);

    static const QStringList preferred = {
        QStringLiteral("Source Han Sans CN"),
        QStringLiteral("Source Han Sans SC"),
        QStringLiteral("Noto Sans CJK SC"),
        QStringLiteral("Noto Sans SC"),
        QStringLiteral("Microsoft YaHei"),
        QStringLiteral("PingFang SC"),
        QStringLiteral("WenQuanYi Micro Hei"),
    };
    const QStringList installed = QFontDatabase::families();
    for (const QString &name : preferred) {
        if (installed.contains(name) && !families.contains(name))
            families.append(name);
    }
    return families;
}

QFont makeAppFont(int pointSize)
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    if (font.family().isEmpty())
        font = QApplication::font();
    const QStringList families = appFontFamilies();
    if (!families.isEmpty())
        font.setFamilies(families);
    font.setPointSize(qBound(8, pointSize, 32));
    return font;
}

void applyAppFont(int pointSize)
{
    QApplication::setFont(makeAppFont(pointSize));
}

QIcon themeIcon(const QString &name)
{
    if (name.isEmpty())
        return QIcon();
    const QString theme = g_dark ? QStringLiteral("dark") : QStringLiteral("light");
    const QString key = theme + QLatin1Char('/') + name;
    const auto it = g_iconCache.constFind(key);
    if (it != g_iconCache.constEnd())
        return it.value();

    QString path = QStringLiteral(":/icons/%1/%2.svg").arg(theme, name);
    if (!QFile::exists(path)) {
        const QString suffixed = QStringLiteral(":/icons/%1/%2.%1.svg").arg(theme, name);
        if (QFile::exists(suffixed))
            path = suffixed;
    }
    QIcon icon;
    if (QFile::exists(path))
        icon = makeSvgIcon(path);
    else {
        // Fallback to the opposite theme so a missing icon never becomes an empty button.
        const QString other = g_dark ? QStringLiteral("light") : QStringLiteral("dark");
        QString alt = QStringLiteral(":/icons/%1/%2.svg").arg(other, name);
        if (!QFile::exists(alt)) {
            const QString altSuffix = QStringLiteral(":/icons/%1/%2.%1.svg").arg(other, name);
            if (QFile::exists(altSuffix))
                alt = altSuffix;
        }
        if (QFile::exists(alt))
            icon = makeSvgIcon(alt);
    }
    g_iconCache.insert(key, icon);
    return icon;
}

void clearThemeIconCache()
{
    g_iconCache.clear();
}

ThemeManager &themeManager()
{
    static ThemeManager manager;
    return manager;
}

} // namespace ada
