#include "toast.h"

#include "core/i18n.h"
#include "theme.h"

#include <QEnterEvent>
#include <QFontMetrics>
#include <QMainWindow>
#include <QPainter>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QToolButton>

#include <algorithm>

namespace ada {
namespace {

constexpr int kMaxToastWidth = 360;
constexpr int kMaxToastHeight = 220;
constexpr int kMargin = 16;
constexpr int kGap = 8;
constexpr int kPadding = 12;
constexpr int kRadius = 8;
constexpr int kAccentWidth = 4;
constexpr int kCloseButtonSize = 20;
constexpr int kTextGap = 8;

QString levelCode(ToastLevel level)
{
    switch (level) {
    case ToastLevel::Warning:
        return QStringLiteral("warning");
    case ToastLevel::Error:
        return QStringLiteral("error");
    case ToastLevel::Info:
    default:
        return QStringLiteral("info");
    }
}

QColor accentFor(ToastLevel level)
{
    const ThemeColors &c = themeColors();
    switch (level) {
    case ToastLevel::Warning:
        return isDarkTheme() ? QColor(0xf5, 0xc2, 0x4c) : QColor(0xb4, 0x53, 0x09);
    case ToastLevel::Error:
        return c.errorColor;
    case ToastLevel::Info:
    default:
        return c.highlight;
    }
}

} // namespace

ToastWidget::ToastWidget(ToastLevel level, const QString &text, int timeoutMs, QWidget *parent)
    : QWidget(parent)
    , m_level(level)
    , m_text(text)
    , m_remainingMs(qMax(0, timeoutMs))
{
    setObjectName(QStringLiteral("toastItem"));
    setProperty("toastLevel", levelCode(level));
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);
    setAccessibleName(text);
    setToolTip(text);

    m_closeButton = new QToolButton(this);
    m_closeButton->setObjectName(QStringLiteral("toastCloseButton"));
    m_closeButton->setAutoRaise(true);
    m_closeButton->setFocusPolicy(Qt::NoFocus);
    m_closeButton->setIcon(themeIcon(QStringLiteral("close")));
    m_closeButton->setIconSize(QSize(12, 12));
    m_closeButton->setFixedSize(kCloseButtonSize, kCloseButtonSize);
    m_closeButton->setToolTip(T("关闭", "Dismiss"));
    m_closeButton->setAccessibleName(T("关闭通知", "Dismiss notification"));
    connect(m_closeButton, &QToolButton::clicked, this, &ToastWidget::dismiss);

    if (m_remainingMs > 0) {
        m_timer.setSingleShot(true);
        connect(&m_timer, &QTimer::timeout, this, &ToastWidget::dismiss);
        m_timer.start(m_remainingMs);
    }
}

void ToastWidget::refreshTheme()
{
    if (m_closeButton)
        m_closeButton->setIcon(themeIcon(QStringLiteral("close")));
    update();
}

int ToastWidget::preferredHeight(int width) const
{
    const int left = kPadding + kAccentWidth + 4;
    const int right = kPadding + kCloseButtonSize + kTextGap;
    const int textWidth = qMax(40, width - left - right);
    const QFontMetrics fm(font());
    const QRect bounds = fm.boundingRect(QRect(0, 0, textWidth, 10000),
                                         Qt::TextWordWrap | Qt::AlignLeft,
                                         m_text);
    const int maxTextHeight = qMax(fm.lineSpacing(), kMaxToastHeight - 2 * kPadding);
    const int textHeight = qBound(fm.lineSpacing(), bounds.height(), maxTextHeight);
    return qMax(2 * kPadding + textHeight, 2 * kPadding + kCloseButtonSize);
}

void ToastWidget::dismiss()
{
    if (m_dismissed)
        return;
    m_dismissed = true;
    m_timer.stop();
    hide();
    emit dismissed(this);
}

void ToastWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const ThemeColors &c = themeColors();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);

    p.setPen(QPen(c.border, 1));
    p.setBrush(c.tooltipBase);
    p.drawRoundedRect(r, kRadius, kRadius);

    QRectF bar(r.left() + 1, r.top() + 1, kAccentWidth, r.height() - 2);
    p.setPen(Qt::NoPen);
    p.setBrush(accentFor(m_level));
    p.drawRoundedRect(bar, kAccentWidth / 2.0, kAccentWidth / 2.0);

    const QRect textRect = rect().adjusted(kPadding + kAccentWidth + 4,
                                           kPadding,
                                           -(kPadding + kCloseButtonSize + kTextGap),
                                           -kPadding);
    p.setPen(c.tooltipText);
    p.setFont(font());
    p.drawText(textRect, Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, m_text);
}

void ToastWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_closeButton)
        m_closeButton->move(width() - kPadding - kCloseButtonSize, kPadding);
}

void ToastWidget::enterEvent(QEnterEvent *event)
{
    if (m_timer.isActive()) {
        m_remainingMs = qMax(0, m_timer.remainingTime());
        m_timer.stop();
    }
    update();
    QWidget::enterEvent(event);
}

void ToastWidget::leaveEvent(QEvent *event)
{
    if (!m_dismissed && m_remainingMs > 0 && !m_timer.isActive())
        m_timer.start(m_remainingMs);
    update();
    QWidget::leaveEvent(event);
}

ToastCenter::ToastCenter(QWidget *hostWindow, QObject *parent)
    : QObject(parent)
    , m_host(hostWindow)
{
    setObjectName(QStringLiteral("toastCenter"));
    if (m_host)
        m_host->installEventFilter(this);
    connect(&themeManager(), &ThemeManager::themeChanged, this, [this]() { refreshTheme(); });
}

ToastCenter::~ToastCenter()
{
    const auto copy = m_toasts;
    m_toasts.clear();
    for (const QPointer<ToastWidget> &toast : copy) {
        if (toast)
            delete toast.data();
    }
}

void ToastCenter::post(ToastLevel level, const QString &text, int timeoutMs)
{
    if (!m_host)
        return;
    const QString message = text.trimmed();
    if (message.isEmpty())
        return;

    while (m_toasts.size() >= m_maxVisible && !m_toasts.isEmpty()) {
        ToastWidget *oldest = m_toasts.first().data();
        if (!oldest) {
            m_toasts.removeFirst();
            continue;
        }
        oldest->dismiss();
    }

    auto *toast = new ToastWidget(level, message, timeoutMs, m_host);
    connect(toast, &ToastWidget::dismissed, this, [this](ToastWidget *w) { removeToast(w); });
    m_toasts.append(toast);
    relayout();
    toast->show();
}

void ToastCenter::setMaxVisible(int count)
{
    m_maxVisible = qMax(1, count);
    while (m_toasts.size() > m_maxVisible && !m_toasts.isEmpty()) {
        ToastWidget *oldest = m_toasts.first().data();
        if (!oldest) {
            m_toasts.removeFirst();
            continue;
        }
        oldest->dismiss();
    }
}

QList<ToastWidget *> ToastCenter::toasts() const
{
    QList<ToastWidget *> result;
    result.reserve(m_toasts.size());
    for (const QPointer<ToastWidget> &toast : m_toasts) {
        if (toast)
            result.append(toast.data());
    }
    return result;
}

void ToastCenter::refreshTheme()
{
    for (const QPointer<ToastWidget> &toast : m_toasts) {
        if (toast)
            toast->refreshTheme();
    }
}

bool ToastCenter::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == m_host &&
        (event->type() == QEvent::Resize ||
         event->type() == QEvent::Move ||
         event->type() == QEvent::Show)) {
        relayout();
    }
    return QObject::eventFilter(obj, event);
}

void ToastCenter::removeToast(ToastWidget *toast)
{
    for (int i = 0; i < m_toasts.size(); ++i) {
        if (m_toasts.at(i).data() == toast) {
            m_toasts.removeAt(i);
            break;
        }
    }
    relayout();
    if (toast)
        toast->deleteLater();
}

void ToastCenter::relayout()
{
    for (int i = m_toasts.size() - 1; i >= 0; --i) {
        if (!m_toasts.at(i))
            m_toasts.removeAt(i);
    }
    if (m_toasts.isEmpty() || !m_host)
        return;

    const QRect anchor = anchorRect();
    if (anchor.width() <= 0 || anchor.height() <= 0)
        return;

    const int width = std::max(1, std::min(kMaxToastWidth, anchor.width()));
    const int right = anchor.left() + anchor.width();
    int y = anchor.top();
    for (int i = m_toasts.size() - 1; i >= 0; --i) {
        ToastWidget *toast = m_toasts.at(i).data();
        if (!toast)
            continue;
        const int height = toast->preferredHeight(width);
        const int x = right - width;
        const int maxY = anchor.top() + anchor.height() - height;
        const int yy = std::max(anchor.top(), std::min(y, maxY));
        toast->setGeometry(x, yy, width, height);
        toast->raise();
        y += height + kGap;
    }
}

QRect ToastCenter::anchorRect() const
{
    QRect r;
    if (auto *mw = qobject_cast<QMainWindow *>(m_host)) {
        QWidget *anchor = mw->centralWidget() ? mw->centralWidget() : m_host;
        const QPoint topLeft = anchor->mapTo(m_host, QPoint(0, 0));
        r = QRect(topLeft, anchor->size());
    } else {
        r = m_host->rect();
    }

    const int mx = qMin(kMargin, qMax(0, (r.width() - 1) / 2));
    const int my = qMin(kMargin, qMax(0, (r.height() - 1) / 2));
    r.adjust(mx, my, -mx, -my);
    return r;
}

} // namespace ada
