#include "settings_dialog.h"
#include "core/i18n.h"
#include "theme.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace ada {

SettingsDialog::SettingsDialog(const AppConfig &config, Page initialPage, QWidget *parent)
    : QDialog(parent)
    , m_config(config)
{
    setWindowTitle(T("设置", "Settings"));
    setMinimumWidth(620);
    setMinimumHeight(460);

    auto *root = new QVBoxLayout(this);
    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("settingsTabs"));
    root->addWidget(m_tabs, 1);

    // General
    {
        auto *page = new QWidget(m_tabs);
        page->setObjectName(QStringLiteral("settingsPageGeneral"));
        auto *form = new QFormLayout(page);

        m_fontSize = new QSpinBox(page);
        m_fontSize->setObjectName(QStringLiteral("fontSize"));
        m_fontSize->setRange(8, 32);
        m_fontSize->setValue(qBound(8, m_config.fontSize, 32));
        form->addRow(T("字体大小", "Font size"), m_fontSize);

        m_language = new QComboBox(page);
        m_language->setObjectName(QStringLiteral("language"));
        m_language->addItem(QStringLiteral("中文"), QStringLiteral("zh"));
        m_language->addItem(QStringLiteral("English"), QStringLiteral("en"));
        const QString currentLang = m_config.language.trimmed().isEmpty()
                                        ? i18nLanguageCode()
                                        : m_config.language.trimmed();
        const int langIndex = m_language->findData(currentLang.startsWith(QStringLiteral("en"))
                                                       ? QStringLiteral("en")
                                                       : QStringLiteral("zh"));
        if (langIndex >= 0)
            m_language->setCurrentIndex(langIndex);
        form->addRow(T("界面语言", "Language"), m_language);

        m_theme = new QComboBox(page);
        m_theme->setObjectName(QStringLiteral("theme"));
        m_theme->addItem(T("跟随系统", "Follow system"), QStringLiteral("system"));
        m_theme->addItem(T("明亮", "Light"), QStringLiteral("light"));
        m_theme->addItem(T("暗黑", "Dark"), QStringLiteral("dark"));
        const QString currentTheme = m_config.theme.trimmed().isEmpty()
                                         ? QStringLiteral("system")
                                         : m_config.theme.trimmed().toLower();
        const int themeIndex = m_theme->findData(currentTheme);
        if (themeIndex >= 0)
            m_theme->setCurrentIndex(themeIndex);
        form->addRow(T("主题", "Theme"), m_theme);

        m_tabs->addTab(page, T("常规", "General"));
    }

    // Sessions
    {
        auto *page = new QWidget(m_tabs);
        page->setObjectName(QStringLiteral("settingsPageSessions"));
        auto *pageLayout = new QVBoxLayout(page);
        auto *form = new QFormLayout();

        {
            auto *row = new QWidget(page);
            auto *lay = new QHBoxLayout(row);
            lay->setContentsMargins(0, 0, 0, 0);
            m_cwd = new QLineEdit(m_config.cwd, row);
            m_cwd->setObjectName(QStringLiteral("cwd"));
            m_cwd->setPlaceholderText(T("留空使用当前目录", "Empty = current directory"));
            m_cwdBrowse = new QPushButton(T("浏览…", "Browse…"), row);
            connect(m_cwdBrowse, &QPushButton::clicked, this, &SettingsDialog::chooseCwd);
            lay->addWidget(m_cwd, 1);
            lay->addWidget(m_cwdBrowse);
            form->addRow(T("默认工作目录", "Default working directory"), row);
        }

        {
            auto *row = new QWidget(page);
            auto *lay = new QHBoxLayout(row);
            lay->setContentsMargins(0, 0, 0, 0);
            m_sessionDir = new QLineEdit(m_config.sessionDir, row);
            m_sessionDir->setObjectName(QStringLiteral("sessionDir"));
            m_sessionDir->setPlaceholderText(T("留空使用 ~/.pi/agent/sessions",
                                               "Empty = ~/.pi/agent/sessions"));
            m_sessionBrowse = new QPushButton(T("浏览…", "Browse…"), row);
            connect(m_sessionBrowse, &QPushButton::clicked, this, &SettingsDialog::chooseSessionDir);
            lay->addWidget(m_sessionDir, 1);
            lay->addWidget(m_sessionBrowse);
            form->addRow(T("会话目录", "Session directory"), row);
        }

        pageLayout->addLayout(form);
        auto *hint = new QLabel(
            T("默认工作目录/会话目录修改后对新会话生效，已打开的会话保持原设置。",
              "Default working directory and session directory changes apply to new sessions; open sessions keep their settings."),
            page);
        hint->setWordWrap(true);
        pageLayout->addWidget(hint);
        pageLayout->addStretch(1);
        m_tabs->addTab(page, T("会话", "Sessions"));
    }

    // Pi / backend
    {
        auto *page = new QWidget(m_tabs);
        page->setObjectName(QStringLiteral("settingsPagePi"));
        auto *pageLayout = new QVBoxLayout(page);
        auto *form = new QFormLayout();

        m_piCommand = new QLineEdit(m_config.piCommand, page);
        m_piCommand->setObjectName(QStringLiteral("piCommand"));
        m_piCommand->setPlaceholderText(QStringLiteral("pi"));
        form->addRow(T("PI 命令", "PI command"), m_piCommand);

        pageLayout->addLayout(form);
        auto *hint = new QLabel(
            T("PI 命令会在启动时校验；修改后对新启动的会话生效。",
              "The PI command is validated at startup; changes apply to newly started sessions."),
            page);
        hint->setWordWrap(true);
        pageLayout->addWidget(hint);
        pageLayout->addStretch(1);
        m_tabs->addTab(page, QStringLiteral("Pi"));
    }

    // Keyboard shortcuts
    {
        auto *page = new QWidget(m_tabs);
        page->setObjectName(QStringLiteral("settingsPageShortcuts"));
        auto *layout = new QVBoxLayout(page);

        auto *table = new QTableWidget(page);
        table->setObjectName(QStringLiteral("shortcutsTable"));
        table->setColumnCount(2);
        table->setHorizontalHeaderLabels({T("快捷键", "Shortcut"), T("功能", "Action")});
        table->verticalHeader()->setVisible(false);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);

        struct ShortcutRow {
            const char *keys;
            const char *zh;
            const char *en;
        };
        static const ShortcutRow rows[] = {
            {"Enter", "发送消息（运行中为引导）", "Send message (steer while running)"},
            {"Shift+Enter", "换行", "Newline"},
            {"Ctrl+Enter", "排队后续消息（运行中）", "Queue follow-up message (while running)"},
            {"Ctrl+Up / Ctrl+Down", "输入历史", "Input history"},
            {"Tab", "补全 / 命令", "Complete / commands"},
            {"Esc", "中止当前任务并恢复排队消息", "Abort current run and restore queued messages"},
            {"Ctrl+L", "聚焦输入框", "Focus composer"},
            {"Ctrl+F", "会话内查找", "Find in session"},
            {"Ctrl+= / Ctrl+- / Ctrl+0", "字体缩放", "Font zoom"},
        };
        table->setRowCount(static_cast<int>(sizeof(rows) / sizeof(rows[0])));
        for (int i = 0; i < table->rowCount(); ++i) {
            table->setItem(i, 0, new QTableWidgetItem(QString::fromLatin1(rows[i].keys)));
            table->setItem(i, 1, new QTableWidgetItem(T(rows[i].zh, rows[i].en)));
        }
        table->resizeColumnToContents(0);
        layout->addWidget(table);
        m_tabs->addTab(page, T("快捷键", "Shortcuts"));
    }

    // About
    {
        auto *page = new QWidget(m_tabs);
        page->setObjectName(QStringLiteral("settingsPageAbout"));
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(24, 24, 24, 24);
        layout->setSpacing(12);

        auto *title = new QLabel(T("派派AI助手", "Paipai AI Assistant"), page);
        title->setObjectName(QStringLiteral("aboutTitle"));
        QFont titleFont = title->font();
        titleFont.setBold(true);
        titleFont.setPointSizeF(titleFont.pointSizeF() * 1.5);
        title->setFont(titleFont);
        layout->addWidget(title);

        QString version = QCoreApplication::applicationVersion();
#ifdef APP_VERSION
        if (version.isEmpty())
            version = QStringLiteral(APP_VERSION);
#endif
        if (version.isEmpty())
            version = QStringLiteral("dev");
        auto *versionLabel = new QLabel(T("版本 %1", "Version %1").arg(version), page);
        versionLabel->setObjectName(QStringLiteral("aboutVersion"));
        layout->addWidget(versionLabel);

        auto *description = new QLabel(
            T("派派AI助手是 Pi coding agent 的桌面客户端，支持多标签会话、流式对话、Markdown 渲染、工具调用展示、会话搜索/分支/分叉/导出、上下文压缩提示、插件扩展以及中英文界面。",
              "Paipai AI Assistant is a desktop client for the Pi coding agent, featuring multi-tab sessions, streaming chat, Markdown rendering, tool-call cards, session search/branch/fork/export, context compaction hints, extensions, and a Chinese/English interface."),
            page);
        description->setObjectName(QStringLiteral("aboutDescription"));
        description->setWordWrap(true);
        layout->addWidget(description);

        auto *repo = new QLabel(
            T("项目主页：<a href=\"https://github.com/yincolor/paipai-ai-assistant\">github.com/yincolor/paipai-ai-assistant</a>",
              "Project: <a href=\"https://github.com/yincolor/paipai-ai-assistant\">github.com/yincolor/paipai-ai-assistant</a>"),
            page);
        repo->setObjectName(QStringLiteral("aboutGithubLink"));
        repo->setOpenExternalLinks(true);
        repo->setTextInteractionFlags(Qt::TextBrowserInteraction);
        layout->addWidget(repo);

        layout->addStretch(1);
        m_tabs->addTab(page, T("关于", "About"));
    }

    root->addWidget(m_tabs, 1);

    auto *buttons = new QDialogButtonBox(this);
    auto *cancel = buttons->addButton(T("取消", "Cancel"), QDialogButtonBox::RejectRole);
    auto *save = buttons->addButton(T("保存", "Save"), QDialogButtonBox::AcceptRole);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(save, &QPushButton::clicked, this, &SettingsDialog::accept);
    root->addWidget(buttons);

    setCurrentPage(initialPage);
    updateIcons();
    connect(&themeManager(), &ThemeManager::themeChanged, this, [this]() { updateIcons(); });
}

void SettingsDialog::setCurrentPage(Page page)
{
    if (!m_tabs)
        return;
    const int index = static_cast<int>(page);
    if (index >= 0 && index < m_tabs->count())
        m_tabs->setCurrentIndex(index);
}

void SettingsDialog::updateIcons()
{
    if (m_cwdBrowse)
        m_cwdBrowse->setIcon(themeIcon(QStringLiteral("folder")));
    if (m_sessionBrowse)
        m_sessionBrowse->setIcon(themeIcon(QStringLiteral("folder")));
}

void SettingsDialog::accept()
{
    const QString pi = m_piCommand ? m_piCommand->text().trimmed() : QString();
    if (pi.isEmpty()) {
        setCurrentPage(Page::Pi);
        QMessageBox::warning(this, T("设置", "Settings"),
                             T("PI 命令不能为空", "PI command cannot be empty"));
        return;
    }
    m_config.piCommand = pi;
    m_config.cwd = m_cwd ? m_cwd->text().trimmed() : QString();
    m_config.sessionDir = m_sessionDir ? m_sessionDir->text().trimmed() : QString();
    m_config.fontSize = m_fontSize ? m_fontSize->value() : m_config.fontSize;
    if (m_language)
        m_config.language = m_language->currentData().toString();
    if (m_theme)
        m_config.theme = m_theme->currentData().toString();
    QDialog::accept();
}

void SettingsDialog::chooseCwd()
{
    const QString start = m_cwd && !m_cwd->text().trimmed().isEmpty()
                              ? m_cwd->text().trimmed()
                              : QDir::homePath();
    const QString dir = QFileDialog::getExistingDirectory(
        this, T("选择默认工作目录", "Choose default working directory"), start);
    if (!dir.isEmpty() && m_cwd)
        m_cwd->setText(dir);
}

void SettingsDialog::chooseSessionDir()
{
    const QString start = m_sessionDir && !m_sessionDir->text().trimmed().isEmpty()
                              ? m_sessionDir->text().trimmed()
                              : QDir::homePath();
    const QString dir = QFileDialog::getExistingDirectory(
        this, T("选择会话目录", "Choose session directory"), start);
    if (!dir.isEmpty() && m_sessionDir)
        m_sessionDir->setText(dir);
}

} // namespace ada
