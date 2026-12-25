#include "pi_setup_dialog.h"

#include "core/i18n.h"
#include "core/pi_runtime.h"

#include <QApplication>
#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace ada {

PiSetupDialog::PiSetupDialog(const QStringList &candidates,
                             const QString &initialError, QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("piSetupDialog"));
    setWindowTitle(T("选择 pi 命令", "Select pi command"));
    setMinimumWidth(560);

    auto *root = new QVBoxLayout(this);

    auto *message = new QLabel(
        candidates.isEmpty()
            ? T("没有在默认环境中找到 pi 命令，也没有发现候选路径。\n请点击“浏览自定义路径…”选择 pi 命令文件。",
                "The pi command was not found in the default environment and no candidate paths were found.\nClick \"Browse for custom path…\" to select the pi command file.")
            : T("没有在默认环境中找到 pi 命令。\n请选择一个可用的 pi 路径，或点击“浏览自定义路径…”自行选择：",
                "The pi command was not found in the default environment.\nSelect an available pi path, or click \"Browse for custom path…\" to choose one:"),
        this);
    message->setWordWrap(true);
    root->addWidget(message);

    m_candidateGroup = new QWidget(this);
    m_candidateGroup->setObjectName(QStringLiteral("piCandidateGroup"));
    m_candidateLayout = new QVBoxLayout(m_candidateGroup);
    m_candidateLayout->setContentsMargins(0, 0, 0, 0);
    m_candidateLayout->setSpacing(4);
    m_group = new QButtonGroup(this);
    m_group->setExclusive(true);
    root->addWidget(m_candidateGroup);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setObjectName(QStringLiteral("piErrorLabel"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->hide();
    root->addWidget(m_errorLabel);
    if (!initialError.trimmed().isEmpty())
        setError(initialError);

    m_browseButton = new QPushButton(T("浏览自定义路径…", "Browse for custom path…"), this);
    m_browseButton->setObjectName(QStringLiteral("piBrowseButton"));
    connect(m_browseButton, &QPushButton::clicked, this, &PiSetupDialog::chooseCustom);
    root->addWidget(m_browseButton);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    m_quitButton = new QPushButton(T("退出应用", "Quit"), this);
    m_quitButton->setObjectName(QStringLiteral("piQuitButton"));
    connect(m_quitButton, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(m_quitButton);
    m_confirmButton = new QPushButton(T("确定", "OK"), this);
    m_confirmButton->setObjectName(QStringLiteral("piConfirmButton"));
    m_confirmButton->setDefault(true);
    connect(m_confirmButton, &QPushButton::clicked, this, &PiSetupDialog::accept);
    buttons->addWidget(m_confirmButton);
    root->addLayout(buttons);

    for (const QString &path : candidates) {
        if (path.trimmed().isEmpty())
            continue;
        addCandidate(QFileInfo(path).absoluteFilePath(), m_paths.isEmpty());
    }
    m_candidateGroup->setVisible(!m_paths.isEmpty());
}

void PiSetupDialog::addCandidate(const QString &path, bool select)
{
    const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    for (int i = 0; i < m_paths.size(); ++i) {
        if (m_paths.at(i) == clean) {
            if (select) {
                if (auto *button = m_group->button(i))
                    button->setChecked(true);
            }
            return;
        }
    }
    auto *radio = new QRadioButton(clean, m_candidateGroup);
    radio->setObjectName(QStringLiteral("piCandidateRadio"));
    radio->setToolTip(clean);
    m_candidateLayout->addWidget(radio);
    const int id = m_paths.size();
    m_paths.append(clean);
    m_group->addButton(radio, id);
    if (select || m_paths.size() == 1)
        radio->setChecked(true);
    m_candidateGroup->setVisible(true);
}

QString PiSetupDialog::currentSelection() const
{
    const int id = m_group ? m_group->checkedId() : -1;
    if (id >= 0 && id < m_paths.size())
        return m_paths.at(id);
    return {};
}

void PiSetupDialog::setError(const QString &text)
{
    if (!m_errorLabel)
        return;
    m_errorLabel->setText(text);
    m_errorLabel->setVisible(!text.trimmed().isEmpty());
}

void PiSetupDialog::chooseCustom()
{
    const QString current = currentSelection();
    const QString start = current.isEmpty() ? QDir::homePath()
                                            : QFileInfo(current).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
        this, T("选择 pi 命令", "Select pi command"), start,
        T("所有文件 (*)", "All files (*)"));
    if (path.trimmed().isEmpty())
        return;
    setError(QString());
    addCandidate(path, true);
}

void PiSetupDialog::accept()
{
    const QString command = currentSelection();
    if (command.isEmpty()) {
        setError(T("请先选择一个 pi 命令路径",
                   "Select a pi command path first"));
        return;
    }

    setError(T("正在验证 pi 命令…", "Validating pi command…"));
    if (m_browseButton)
        m_browseButton->setEnabled(false);
    if (m_confirmButton)
        m_confirmButton->setEnabled(false);
    if (m_quitButton)
        m_quitButton->setEnabled(false);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

    QString error;
    const bool ok = piValidateCommand(command, &error);
    if (m_browseButton)
        m_browseButton->setEnabled(true);
    if (m_confirmButton)
        m_confirmButton->setEnabled(true);
    if (m_quitButton)
        m_quitButton->setEnabled(true);

    if (!ok) {
        setError(T("pi 命令验证失败：", "pi command validation failed: ") + error);
        return;
    }
    m_selectedCommand = command;
    QDialog::accept();
}

} // namespace ada
