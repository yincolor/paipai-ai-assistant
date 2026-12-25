#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QList>

class QToolButton;

namespace ada {

enum class ToastLevel { Info, Warning, Error };

class ToastWidget : public QWidget {
    Q_OBJECT
public:
    ToastWidget(ToastLevel level, const QString &text, int timeoutMs, QWidget *parent = nullptr);

    ToastLevel level() const { return m_level; }
    QString text() const { return m_text; }
    int preferredHeight(int width) const;
    void refreshTheme();

signals:
    void dismissed(ToastWidget *self);

public slots:
    void dismiss();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    ToastLevel m_level;
    QString m_text;
    int m_remainingMs = 0;
    QTimer m_timer;
    QToolButton *m_closeButton = nullptr;
    bool m_dismissed = false;
};

class ToastCenter : public QObject {
    Q_OBJECT
public:
    explicit ToastCenter(QWidget *hostWindow, QObject *parent = nullptr);
    ~ToastCenter() override;

    void post(ToastLevel level, const QString &text, int timeoutMs = 4000);
    void setMaxVisible(int count);
    int maxVisible() const { return m_maxVisible; }
    QList<ToastWidget *> toasts() const;
    void refreshTheme();

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;

private:
    void removeToast(ToastWidget *toast);
    void relayout();
    QRect anchorRect() const;

    QWidget *m_host = nullptr;
    QList<QPointer<ToastWidget>> m_toasts;
    int m_maxVisible = 3;
};

} // namespace ada
