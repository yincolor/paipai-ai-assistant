#include "settings_dialog.h"
#include "core/i18n.h"
#include "theme.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QLabel>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace ada {

SettingsDialog::SettingsDialog(const AppConfig &config, QWidget *parent)
    : QDialog(parent)
    , m_config(config)
{
    setWindowTitle(T("设置", "Settings"));
    setMinimumWidth(560);

    auto *root = new QVBoxLayout(this);
    auto *form = new QFormLayout();

    m_piCommand = new QLineEdit(m_config.piCommand, this);
    m_piCommand->setObjectName(QStringLiteral("piCommand"));
    m_piCommand->setPlaceholderText(QStringLiteral("pi"));
    form->addRow(T("PI 命令", "PI command"), m_piCommand);

    {
        auto *row = new QWidget(this);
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
        auto *row = new QWidget(this);
        auto *lay = new QHBoxLayout(row);
        lay->setContentsMargins(0, 0, 0, 0);
        m_sessionDir = new QLineEdit(m_config.sessionDir, row);
        m_sessionDir->setPlaceholderText(T("留空使用 ~/.pi/agent/sessions",
                                           "Empty = ~/.pi/agent/sessions"));
        m_sessionBrowse = new QPushButton(T("浏览…", "Browse…"), row);
        connect(m_sessionBrowse, &QPushButton::clicked, this, &SettingsDialog::chooseSessionDir);
        lay->addWidget(m_sessionDir, 1);
        lay->addWidget(m_sessionBrowse);
        form->addRow(T("会话目录", "Session directory"), row);
    }

    m_fontSize = new QSpinBox(this);
    m_fontSize->setObjectName(QStringLiteral("fontSize"));
    m_fontSize->setRange(8, 32);
    m_fontSize->setValue(qBound(8, m_config.fontSize, 32));
    form->addRow(T("字体大小", "Font size"), m_fontSize);

    m_language = new QComboBox(this);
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

    m_theme = new QComboBox(this);
    m_theme->setObjectName(QStringLiteral("theme"));
    m_theme->addItem(T("跟随系统", "Follow system"), QStringLiteral("system"));
    m_theme->addItem(T("明亮", "Light"), QStringLiteral("light"));
    m_theme->addItem(T("暗黑", "Dark"), QStringLiteral("dark"));
    const QString currentTheme = m_config.theme.trimmed().isEmpty() ? QStringLiteral("system")
                                                                   : m_config.theme.trimmed().toLower();
    const int themeIndex = m_theme->findData(currentTheme);
    if (themeIndex >= 0)
        m_theme->setCurrentIndex(themeIndex);
    form->addRow(T("主题", "Theme"), m_theme);

    root->addLayout(form);
    auto *hint = new QLabel(T("工作目录/命令/会话目录修改后对新会话生效，已打开的会话保持原设置。",
                              "Working directory, command, and session directory changes apply to new sessions; open sessions keep their settings."),
                            this);
    hint->setWordWrap(true);
    root->addWidget(hint);

    auto *buttons = new QDialogButtonBox(this);
    auto *cancel = buttons->addButton(T("取消", "Cancel"), QDialogButtonBox::RejectRole);
    auto *save = buttons->addButton(T("保存", "Save"), QDialogButtonBox::AcceptRole);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(save, &QPushButton::clicked, this, &SettingsDialog::accept);
    root->addWidget(buttons);
    updateIcons();
    connect(&themeManager(), &ThemeManager::themeChanged, this, [this]() { updateIcons(); });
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
