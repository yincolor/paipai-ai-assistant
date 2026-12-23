#pragma once

#include <QWidget>

class QCheckBox;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

namespace ada {

class BashPanel : public QWidget {
    Q_OBJECT
public:
    explicit BashPanel(QWidget *parent = nullptr);

    void setRunning(bool running);
    void appendOutput(const QString &delta, bool receivedOutput);
    void appendStatusLine(const QString &line);
    void finishResponse(bool success, bool cancelled, int exitCode, bool truncated,
                        const QString &fullPath, const QString &error,
                        qint64 elapsedMs, const QString &fallbackOutput);

signals:
    void runRequested(const QString &command, bool excludeFromContext);
    void abortRequested();

private:
    QToolButton *m_toggle = nullptr;
    QWidget *m_body = nullptr;
    QLineEdit *m_command = nullptr;
    QCheckBox *m_exclude = nullptr;
    QPushButton *m_runButton = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPlainTextEdit *m_output = nullptr;
    bool m_running = false;
    bool m_receivedOutput = false;
};

} // namespace ada
