#include "plugin_dialog.h"
#include "core/i18n.h"
#include "core/util.h"
#include "theme.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QRegularExpression>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QScrollBar>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

namespace ada {
namespace {
QString trimCopy(const QString &s)
{
    return s.trimmed();
}
}

PluginDialog::PluginDialog(const AppConfig &config, QWidget *parent)
    : QDialog(parent)
    , m_config(config)
{
    setWindowTitle(T("插件 / 扩展管理", "Plugin / Extension Manager"));
    resize(680, 560);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto *header = new QHBoxLayout();
    m_titleLabel = new QLabel(T("已安装的插件 / 扩展包", "Installed plugins / extension packages"), this);
    header->addWidget(m_titleLabel, 1);
    m_refreshBtn = new QPushButton(T("刷新", "Refresh"), this);
    m_updateBtn = new QPushButton(T("更新全部", "Update all"), this);
    header->addWidget(m_refreshBtn);
    header->addWidget(m_updateBtn);
    root->addLayout(header);

    m_list = new QListWidget(this);
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setMinimumHeight(170);
    root->addWidget(m_list, 1);

    auto *installRow = new QHBoxLayout();
    m_install = new QLineEdit(this);
    m_install->setPlaceholderText(T("npm:@scope/pkg / git:github.com/user/repo / 本地路径", "npm:@scope/pkg / git:github.com/user/repo / local path"));
    installRow->addWidget(m_install, 1);
    m_local = new QCheckBox(T("项目 (-l)", "Project (-l)"), this);
    installRow->addWidget(m_local);
    m_installBtn = new QPushButton(T("安装", "Install"), this);
    installRow->addWidget(m_installBtn);
    root->addLayout(installRow);

    m_warnLabel = new QLabel(
        T("注意：第三方插件可执行代码，安装前请确认来源可信；修改后会自动重启空闲的 PI 会话。", "Warning: third-party plugins can execute code. Only install from trusted sources; idle PI sessions will restart automatically after changes."), this);
    m_warnLabel->setWordWrap(true);
    root->addWidget(m_warnLabel);

    m_outputLabel = new QLabel(T("命令输出：", "Command output:"), this);
    root->addWidget(m_outputLabel);
    m_output = new QPlainTextEdit(this);
    m_output->setReadOnly(true);
    m_output->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    root->addWidget(m_output, 1);

    connect(m_refreshBtn, &QPushButton::clicked, this, &PluginDialog::refreshList);
    connect(m_updateBtn, &QPushButton::clicked, this, &PluginDialog::updateAll);
    connect(m_installBtn, &QPushButton::clicked, this, &PluginDialog::installClicked);
    connect(m_install, &QLineEdit::returnPressed, this, &PluginDialog::installClicked);

    updateIcons();
    connect(&themeManager(), &ThemeManager::themeChanged, this, [this]() { updateIcons(); });
    refreshList();
}

void PluginDialog::updateIcons()
{
    if (m_refreshBtn) {
        m_refreshBtn->setIcon(themeIcon(QStringLiteral("refresh")));
        m_refreshBtn->setIconSize(QSize(16, 16));
    }
    if (m_updateBtn) {
        m_updateBtn->setIcon(themeIcon(QStringLiteral("refresh")));
        m_updateBtn->setIconSize(QSize(16, 16));
    }
    if (m_installBtn) {
        m_installBtn->setIcon(themeIcon(QStringLiteral("add")));
        m_installBtn->setIconSize(QSize(16, 16));
    }
    if (m_list) {
        for (int i = 0; i < m_list->count(); ++i) {
            QListWidgetItem *item = m_list->item(i);
            QWidget *row = m_list->itemWidget(item);
            if (!row)
                continue;
            for (QPushButton *btn : row->findChildren<QPushButton *>()) {
                btn->setIcon(themeIcon(QStringLiteral("delete")));
                btn->setIconSize(QSize(16, 16));
            }
        }
    }
}

void PluginDialog::retranslateUi()
{
    setWindowTitle(T("插件 / 扩展管理", "Plugin / Extension Manager"));
    if (m_titleLabel)
        m_titleLabel->setText(T("已安装的插件 / 扩展包", "Installed plugins / extension packages"));
    if (m_refreshBtn)
        m_refreshBtn->setText(T("刷新", "Refresh"));
    if (m_updateBtn)
        m_updateBtn->setText(T("更新全部", "Update all"));
    if (m_install)
        m_install->setPlaceholderText(T("npm:@scope/pkg / git:github.com/user/repo / 本地路径",
                                        "npm:@scope/pkg / git:github.com/user/repo / local path"));
    if (m_local)
        m_local->setText(T("项目 (-l)", "Project (-l)"));
    if (m_installBtn)
        m_installBtn->setText(T("安装", "Install"));
    if (m_warnLabel)
        m_warnLabel->setText(T("注意：第三方插件可执行代码，安装前请确认来源可信；修改后会自动重启空闲的 PI 会话。",
                               "Warning: third-party plugins can execute code. Only install from trusted sources; idle PI sessions will restart automatically after changes."));
    if (m_outputLabel)
        m_outputLabel->setText(T("命令输出：", "Command output:"));
    if (m_list) {
        for (int i = 0; i < m_list->count(); ++i) {
            QListWidgetItem *item = m_list->item(i);
            QWidget *row = m_list->itemWidget(item);
            if (!row)
                continue;
            for (QLabel *l : row->findChildren<QLabel *>()) {
                const QString scope = l->property("scopeKey").toString();
                if (scope == QLatin1String("project"))
                    l->setText(T("项目", "Project"));
                else if (scope == QLatin1String("user"))
                    l->setText(T("用户", "User"));
            }
            for (QPushButton *btn : row->findChildren<QPushButton *>()) {
                if (btn->property("removeAction").toBool())
                    btn->setText(T("卸载", "Uninstall"));
            }
        }
    }
}

PluginDialog::~PluginDialog()
{
    if (m_proc) {
        m_proc->disconnect(this);
        if (m_proc->state() != QProcess::NotRunning) {
            m_proc->terminate();
            if (!m_proc->waitForFinished(400))
                m_proc->kill();
        }
        delete m_proc;
        m_proc = nullptr;
    }
}

void PluginDialog::appendOutput(const QString &text)
{
    if (!m_output || text.isEmpty())
        return;
    m_output->moveCursor(QTextCursor::End);
    m_output->insertPlainText(text);
    m_output->verticalScrollBar()->setValue(m_output->verticalScrollBar()->maximum());
}

QString PluginDialog::outputText() const
{
    return m_output ? m_output->toPlainText() : QString();
}

QString PluginDialog::cleanOutput(const QString &text) const
{
    return sanitizeTerminalText(text);
}

QString PluginDialog::decodeStream(std::unique_ptr<QStringDecoder> &decoder,
                                   const QByteArray &bytes) const
{
    if (!decoder)
        decoder = std::make_unique<QStringDecoder>(QStringConverter::Utf8);
    // QStringDecoder keeps incomplete UTF-8 sequences between calls, so a
    // multi-byte character split across QProcess readyRead chunks is decoded
    // correctly instead of becoming a replacement character.
    const QString decoded = QString((*decoder)(bytes));
    return cleanOutput(decoded);
}

void PluginDialog::handleStdout(const QByteArray &bytes)
{
    const QString out = decodeStream(m_stdoutDecoder, bytes);
    if (out.isEmpty())
        return;
    m_stdout += out;
    appendOutput(out);
}

void PluginDialog::handleStderr(const QByteArray &bytes)
{
    const QString out = decodeStream(m_stderrDecoder, bytes);
    if (!out.isEmpty())
        appendOutput(out);
}

void PluginDialog::refreshList()
{
    runPi(QStringLiteral("list"), {QStringLiteral("list")}, false);
}

void PluginDialog::updateAll()
{
    const auto ans = QMessageBox::question(this, T("更新扩展", "Update extensions"),
                                           T("更新全部已安装扩展？", "Update all installed extensions?"),
                                           QMessageBox::Yes | QMessageBox::No,
                                           QMessageBox::No);
    if (ans != QMessageBox::Yes)
        return;
    runPi(QStringLiteral("update"), {QStringLiteral("update"), QStringLiteral("--extensions")}, true);
}

void PluginDialog::installClicked()
{
    const QString source = m_install ? m_install->text().trimmed() : QString();
    if (source.isEmpty()) {
        appendOutput(T("请输入 npm: / git: / 本地路径形式的包来源。\n", "Enter a package source in npm: / git: / local path form.\n"));
        return;
    }
    const bool local = m_local && m_local->isChecked();
    const auto ans = QMessageBox::warning(this, T("安装插件", "Install plugin"),
                                          T("确定安装以下插件/包？\n", "Install the following plugin/package?\n") + source,
                                          QMessageBox::Yes | QMessageBox::No,
                                          QMessageBox::No);
    if (ans != QMessageBox::Yes)
        return;
    QStringList args{QStringLiteral("install"), source};
    if (local)
        args << QStringLiteral("-l");
    runPi(QStringLiteral("install"), args, true);
}

void PluginDialog::removePackage(const QString &source, const QString &scope)
{
    const auto ans = QMessageBox::warning(this, T("卸载插件", "Uninstall plugin"),
                                          T("确定卸载以下插件/包？\n", "Uninstall the following plugin/package?\n") + source,
                                          QMessageBox::Yes | QMessageBox::No,
                                          QMessageBox::No);
    if (ans != QMessageBox::Yes)
        return;
    QStringList args{QStringLiteral("remove"), source};
    if (scope == QLatin1String("project"))
        args << QStringLiteral("-l");
    runPi(QStringLiteral("remove"), args, true);
}

void PluginDialog::runPi(const QString &action, const QStringList &args, bool mutate)
{
    if (m_busy) {
        appendOutput(T("已有插件命令正在执行，请稍候...\n", "A plugin command is already running, please wait...\n"));
        return;
    }
    QStringList parts = QProcess::splitCommand(m_config.piCommand.trimmed());
    if (parts.isEmpty())
        parts << QStringLiteral("pi");
    const QString program = parts.takeFirst();
    QStringList fullArgs = parts + args;

    if (m_proc) {
        m_proc->disconnect(this);
        m_proc->deleteLater();
        m_proc = nullptr;
    }
    m_stdout.clear();
    m_stdoutDecoder = std::make_unique<QStringDecoder>(QStringConverter::Utf8);
    m_stderrDecoder = std::make_unique<QStringDecoder>(QStringConverter::Utf8);
    m_action = action;
    m_mutate = mutate;
    m_busy = true;
    if (m_refreshBtn) m_refreshBtn->setEnabled(false);
    if (m_updateBtn) m_updateBtn->setEnabled(false);
    if (m_installBtn) m_installBtn->setEnabled(false);

    appendOutput(QStringLiteral("$ ") + program + QLatin1Char(' ') + fullArgs.join(QLatin1Char(' ')) + QLatin1Char('\n'));

    m_proc = new QProcess(this);
    QString cwd = m_config.cwd.trimmed();
    if (cwd.isEmpty() || !QDir(cwd).exists())
        cwd = QDir::currentPath();
    m_proc->setWorkingDirectory(cwd);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (program.contains(QLatin1Char('/'))) {
        const QString dir = QFileInfo(program).absolutePath();
        const QString old = env.value(QStringLiteral("PATH"));
        env.insert(QStringLiteral("PATH"), old.isEmpty() ? dir : dir + QLatin1Char(':') + old);
    }
    m_proc->setProcessEnvironment(env);
    connect(m_proc, &QProcess::readyReadStandardOutput, this, [this]() {
        if (m_proc)
            handleStdout(m_proc->readAllStandardOutput());
    });
    connect(m_proc, &QProcess::readyReadStandardError, this, [this]() {
        if (m_proc)
            handleStderr(m_proc->readAllStandardError());
    });
    connect(m_proc, &QProcess::finished, this, &PluginDialog::onProcessFinished);
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart) {
            appendOutput(T("启动 pi 失败\n", "Failed to start pi\n"));
            onProcessFinished(-1, QProcess::CrashExit);
        }
    });
    m_proc->start(program, fullArgs);
}

void PluginDialog::onProcessFinished(int exitCode, QProcess::ExitStatus status)
{
    if (!m_busy)
        return;
    if (m_proc) {
        const QByteArray restOut = m_proc->readAllStandardOutput();
        if (!restOut.isEmpty())
            handleStdout(restOut);
        const QByteArray restErr = m_proc->readAllStandardError();
        if (!restErr.isEmpty())
            handleStderr(restErr);
        // Flush any incomplete decoder state (normally empty).
        if (m_stdoutDecoder) {
            const QString tail = cleanOutput(QString((*m_stdoutDecoder)(QByteArray())));
            if (!tail.isEmpty()) {
                m_stdout += tail;
                appendOutput(tail);
            }
        }
        if (m_stderrDecoder) {
            const QString tail = cleanOutput(QString((*m_stderrDecoder)(QByteArray())));
            if (!tail.isEmpty())
                appendOutput(tail);
        }
    }
    const bool ok = (status == QProcess::NormalExit && exitCode == 0);
    appendOutput(T("[退出码 %1]\n", "[Exit code %1]\n").arg(exitCode));
    if (m_proc) {
        m_proc->disconnect(this);
        m_proc->deleteLater();
        m_proc = nullptr;
    }
    const QString action = m_action;
    const bool mutate = m_mutate;
    m_busy = false;
    if (m_refreshBtn) m_refreshBtn->setEnabled(true);
    if (m_updateBtn) m_updateBtn->setEnabled(true);
    if (m_installBtn) m_installBtn->setEnabled(true);

    if (ok && action == QLatin1String("list"))
        parseList(m_stdout);
    if (mutate && ok) {
        if (m_install)
            m_install->clear();
        emit extensionsChanged();
    }
    if (mutate && ok)
        refreshList();
}

void PluginDialog::parseList(const QString &out)
{
    if (!m_list)
        return;
    m_list->clear();
    const QStringList lines = out.split(QLatin1Char('\n'));
    QString scope = QStringLiteral("user");
    int added = 0;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        if (line.contains(QLatin1String("Project packages")))
            scope = QStringLiteral("project");
        else if (line.contains(QLatin1String("User packages")))
            scope = QStringLiteral("user");
        int lead = 0;
        while (lead < line.size() && line.at(lead) == QLatin1Char(' '))
            lead++;
        if (lead == 2 && lead < line.size() && line.at(lead) != QLatin1Char(' ') &&
            !line.endsWith(QLatin1Char(':'))) {
            const QString source = trimCopy(line);
            if (source.isEmpty())
                continue;
            QString path;
            if (i + 1 < lines.size()) {
                const QString &next = lines.at(i + 1);
                int nlead = 0;
                while (nlead < next.size() && next.at(nlead) == QLatin1Char(' '))
                    nlead++;
                if (nlead >= 4 && nlead < next.size()) {
                    path = trimCopy(next);
                    ++i;
                }
            }
            auto *row = new QWidget(m_list);
            auto *lay = new QHBoxLayout(row);
            lay->setContentsMargins(4, 2, 4, 2);
            auto *info = new QLabel(path.isEmpty() ? source : source + QStringLiteral("\n") + path, row);
            info->setTextFormat(Qt::PlainText);
            info->setTextInteractionFlags(Qt::TextSelectableByMouse);
            lay->addWidget(info, 1);
            auto *tag = new QLabel(scope == QLatin1String("project") ? T("项目", "Project")
                                                                    : T("用户", "User"), row);
            tag->setProperty("scopeKey", scope);
            lay->addWidget(tag);
            auto *rm = new QPushButton(T("卸载", "Uninstall"), row);
            rm->setProperty("removeAction", true);
            rm->setIcon(themeIcon(QStringLiteral("delete")));
            rm->setIconSize(QSize(16, 16));
            const QString srcCopy = source;
            const QString scopeCopy = scope;
            connect(rm, &QPushButton::clicked, this, [this, srcCopy, scopeCopy]() {
                removePackage(srcCopy, scopeCopy);
            });
            lay->addWidget(rm);
            auto *item = new QListWidgetItem(m_list);
            item->setSizeHint(row->sizeHint());
            m_list->setItemWidget(item, row);
            added++;
        }
    }
    if (added == 0) {
        auto *item = new QListWidgetItem(T("未发现已安装的插件/扩展包", "No installed plugins/extension packages found"), m_list);
        item->setFlags(Qt::NoItemFlags);
    }
}

} // namespace ada
