#include "plugin_dialog.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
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
    setWindowTitle(QStringLiteral("插件 / 扩展管理"));
    resize(680, 560);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto *header = new QHBoxLayout();
    auto *title = new QLabel(QStringLiteral("已安装的插件 / 扩展包"), this);
    header->addWidget(title, 1);
    m_refreshBtn = new QPushButton(QStringLiteral("刷新"), this);
    m_updateBtn = new QPushButton(QStringLiteral("更新全部"), this);
    header->addWidget(m_refreshBtn);
    header->addWidget(m_updateBtn);
    root->addLayout(header);

    m_list = new QListWidget(this);
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setMinimumHeight(170);
    root->addWidget(m_list, 1);

    auto *installRow = new QHBoxLayout();
    m_install = new QLineEdit(this);
    m_install->setPlaceholderText(QStringLiteral("npm:@scope/pkg / git:github.com/user/repo / 本地路径"));
    installRow->addWidget(m_install, 1);
    m_local = new QCheckBox(QStringLiteral("项目 (-l)"), this);
    installRow->addWidget(m_local);
    m_installBtn = new QPushButton(QStringLiteral("安装"), this);
    installRow->addWidget(m_installBtn);
    root->addLayout(installRow);

    auto *warn = new QLabel(
        QStringLiteral("注意：第三方插件可执行代码，安装前请确认来源可信；修改后会自动重启空闲的 PI 会话。"), this);
    warn->setWordWrap(true);
    root->addWidget(warn);

    root->addWidget(new QLabel(QStringLiteral("命令输出："), this));
    m_output = new QPlainTextEdit(this);
    m_output->setReadOnly(true);
    root->addWidget(m_output, 1);

    connect(m_refreshBtn, &QPushButton::clicked, this, &PluginDialog::refreshList);
    connect(m_updateBtn, &QPushButton::clicked, this, &PluginDialog::updateAll);
    connect(m_installBtn, &QPushButton::clicked, this, &PluginDialog::installClicked);
    connect(m_install, &QLineEdit::returnPressed, this, &PluginDialog::installClicked);

    refreshList();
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

void PluginDialog::refreshList()
{
    runPi(QStringLiteral("list"), {QStringLiteral("list")}, false);
}

void PluginDialog::updateAll()
{
    const auto ans = QMessageBox::question(this, QStringLiteral("更新扩展"),
                                           QStringLiteral("更新全部已安装扩展？"),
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
        appendOutput(QStringLiteral("请输入 npm: / git: / 本地路径形式的包来源。\n"));
        return;
    }
    const bool local = m_local && m_local->isChecked();
    const auto ans = QMessageBox::warning(this, QStringLiteral("安装插件"),
                                          QStringLiteral("确定安装以下插件/包？\n") + source,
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
    const auto ans = QMessageBox::warning(this, QStringLiteral("卸载插件"),
                                          QStringLiteral("确定卸载以下插件/包？\n") + source,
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
        appendOutput(QStringLiteral("已有插件命令正在执行，请稍候...\n"));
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
        if (!m_proc)
            return;
        const QString out = QString::fromUtf8(m_proc->readAllStandardOutput());
        m_stdout += out;
        appendOutput(out);
    });
    connect(m_proc, &QProcess::readyReadStandardError, this, [this]() {
        if (!m_proc)
            return;
        appendOutput(QString::fromUtf8(m_proc->readAllStandardError()));
    });
    connect(m_proc, &QProcess::finished, this, &PluginDialog::onProcessFinished);
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart) {
            appendOutput(QStringLiteral("启动 pi 失败\n"));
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
        m_stdout += QString::fromUtf8(m_proc->readAllStandardOutput());
        const QString errOut = QString::fromUtf8(m_proc->readAllStandardError());
        if (!errOut.isEmpty())
            appendOutput(errOut);
    }
    const bool ok = (status == QProcess::NormalExit && exitCode == 0);
    appendOutput(QStringLiteral("[退出码 %1]\n").arg(exitCode));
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
            info->setTextInteractionFlags(Qt::TextSelectableByMouse);
            lay->addWidget(info, 1);
            auto *tag = new QLabel(scope == QLatin1String("project") ? QStringLiteral("项目")
                                                                    : QStringLiteral("用户"), row);
            lay->addWidget(tag);
            auto *rm = new QPushButton(QStringLiteral("卸载"), row);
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
        auto *item = new QListWidgetItem(QStringLiteral("未发现已安装的插件/扩展包"), m_list);
        item->setFlags(Qt::NoItemFlags);
    }
}

} // namespace ada
