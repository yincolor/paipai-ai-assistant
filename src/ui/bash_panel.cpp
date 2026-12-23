#include "bash_panel.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

namespace ada {

BashPanel::BashPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(2);

    m_toggle = new QToolButton(this);
    m_toggle->setCheckable(true);
    m_toggle->setChecked(false);
    m_toggle->setText(QStringLiteral("Bash"));
    m_toggle->setToolButtonStyle(Qt::ToolButtonTextOnly);
    root->addWidget(m_toggle);

    m_body = new QWidget(this);
    auto *bodyLayout = new QVBoxLayout(m_body);
    bodyLayout->setContentsMargins(4, 2, 4, 4);
    bodyLayout->setSpacing(2);

    auto *row = new QHBoxLayout();
    m_command = new QLineEdit(m_body);
    m_command->setPlaceholderText(QStringLiteral("输入 bash 命令"));
    row->addWidget(m_command, 1);
    m_exclude = new QCheckBox(QStringLiteral("排除出上下文"), m_body);
    m_exclude->setChecked(true);
    row->addWidget(m_exclude);
    m_runButton = new QPushButton(QStringLiteral("运行"), m_body);
    row->addWidget(m_runButton);
    m_stopButton = new QPushButton(QStringLiteral("停止"), m_body);
    m_stopButton->setEnabled(false);
    row->addWidget(m_stopButton);
    bodyLayout->addLayout(row);

    m_output = new QPlainTextEdit(m_body);
    m_output->setReadOnly(true);
    m_output->setMaximumBlockCount(2000);
    m_output->setMinimumHeight(80);
    m_output->setMaximumHeight(220);
    bodyLayout->addWidget(m_output);

    root->addWidget(m_body);
    m_body->setVisible(false);

    connect(m_toggle, &QToolButton::toggled, this, [this](bool checked) {
        m_body->setVisible(checked);
    });
    connect(m_runButton, &QPushButton::clicked, this, [this]() {
        const QString cmd = m_command->text().trimmed();
        if (cmd.isEmpty() || m_running)
            return;
        m_output->clear();
        m_receivedOutput = false;
        appendStatusLine(QStringLiteral("$ ") + cmd + QLatin1Char('\n'));
        emit runRequested(cmd, m_exclude->isChecked());
    });
    connect(m_command, &QLineEdit::returnPressed, m_runButton, &QPushButton::click);
    connect(m_stopButton, &QPushButton::clicked, this, [this]() {
        if (m_running)
            emit abortRequested();
    });
}

void BashPanel::setRunning(bool running)
{
    m_running = running;
    m_runButton->setEnabled(!running);
    m_stopButton->setEnabled(running);
    m_command->setEnabled(!running);
}

void BashPanel::appendOutput(const QString &delta, bool receivedOutput)
{
    if (delta.isEmpty())
        return;
    if (receivedOutput)
        m_receivedOutput = true;
    m_output->moveCursor(QTextCursor::End);
    m_output->insertPlainText(delta);
    m_output->moveCursor(QTextCursor::End);
    if (m_output->document()->characterCount() > 300000) {
        QTextCursor cur(m_output->document());
        cur.movePosition(QTextCursor::Start);
        cur.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, 50000);
        cur.removeSelectedText();
    }
}

void BashPanel::appendStatusLine(const QString &line)
{
    m_output->moveCursor(QTextCursor::End);
    m_output->insertPlainText(line);
    m_output->moveCursor(QTextCursor::End);
}

void BashPanel::finishResponse(bool success, bool cancelled, int exitCode, bool truncated,
                               const QString &fullPath, const QString &error,
                               qint64 elapsedMs, const QString &fallbackOutput)
{
    if (success && !m_receivedOutput && !fallbackOutput.isEmpty())
        appendOutput(fallbackOutput, true);
    QString status;
    if (!success) {
        status = QStringLiteral("[失败");
        if (!error.isEmpty())
            status += QStringLiteral(": ") + error;
        status += QStringLiteral("]");
    } else if (cancelled) {
        status = QStringLiteral("[已中止]");
    } else {
        status = QStringLiteral("[退出码 %1 · %2ms]").arg(exitCode).arg(elapsedMs);
        if (truncated) {
            status += QStringLiteral(" [输出已截断");
            if (!fullPath.isEmpty())
                status += QStringLiteral(": ") + fullPath;
            status += QStringLiteral("]");
        }
    }
    appendStatusLine(QStringLiteral("\n") + status + QStringLiteral("\n"));
    setRunning(false);
}

} // namespace ada
