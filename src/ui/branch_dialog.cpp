#include "branch_dialog.h"
#include "core/i18n.h"
#include "core/markdown.h"
#include "theme.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QListWidget>
#include <QPushButton>
#include <QSplitter>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace ada {

BranchDialog::BranchDialog(const QString &sessionPath, QWidget *parent)
    : QDialog(parent)
    , m_path(sessionPath)
{
    setWindowTitle(T("查看会话分支", "Session branches"));
    resize(920, 600);

    auto *root = new QVBoxLayout(this);
    auto *splitter = new QSplitter(this);

    m_list = new QListWidget(splitter);
    m_preview = new QTextBrowser(splitter);
    splitter->addWidget(m_list);
    splitter->addWidget(m_preview);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({280, 620});
    root->addWidget(splitter, 1);

    auto *buttons = new QHBoxLayout();
    m_copyButton = new QPushButton(T("复制分支 Markdown", "Copy branch Markdown"), this);
    m_closeButton = new QPushButton(T("关闭", "Close"), this);
    buttons->addWidget(m_copyButton);
    buttons->addStretch(1);
    buttons->addWidget(m_closeButton);
    root->addLayout(buttons);

    connect(m_list, &QListWidget::currentRowChanged, this, &BranchDialog::onBranchSelected);
    connect(m_copyButton, &QPushButton::clicked, this, &BranchDialog::copyCurrentBranch);
    connect(m_closeButton, &QPushButton::clicked, this, &QDialog::accept);
    updateIcons();
    connect(&themeManager(), &ThemeManager::themeChanged, this, [this]() { updateIcons(); });

    m_branches = SessionHistory::branches(m_path);
    if (m_branches.isEmpty()) {
        m_preview->setPlainText(T("该会话没有可显示的分支。", "This session has no displayable branches."));
        return;
    }
    int activeRow = 0;
    for (int i = 0; i < m_branches.size(); ++i) {
        const BranchInfo &b = m_branches.at(i);
        QString label = b.active ? T("★ 当前: ", "★ Active: ") : QString();
        label += b.preview.isEmpty() ? b.leafId.left(12) : b.preview;
        label += QStringLiteral(" (%1)").arg(b.messageCount);
        auto *item = new QListWidgetItem(label, m_list);
        item->setData(Qt::UserRole, b.leafId);
        item->setToolTip(b.leafId);
        if (b.active)
            activeRow = i;
    }
    m_list->setCurrentRow(activeRow);
}

void BranchDialog::updateIcons()
{
    if (m_copyButton) {
        m_copyButton->setIcon(themeIcon(QStringLiteral("copy")));
        m_copyButton->setIconSize(QSize(16, 16));
    }
    if (m_closeButton) {
        m_closeButton->setIcon(themeIcon(QStringLiteral("close")));
        m_closeButton->setIconSize(QSize(16, 16));
    }
}

QString BranchDialog::branchMarkdown(const QString &leafId) const
{
    const auto items = SessionHistory::branchItems(m_path, leafId);
    QString out = T("# 会话分支\n\n", "# Session branch\n\n");
    for (const auto &item : items) {
        if (!item)
            continue;
        switch (item->kind) {
        case HistoryKind::User:
            out += T("## 你\n\n", "## You\n\n") + item->text + QStringLiteral("\n\n");
            break;
        case HistoryKind::Assistant:
            out += T("## PI\n\n", "## PI\n\n");
            if (!item->thinking.trimmed().isEmpty()) {
                out += T("### 思考过程\n\n", "### Thinking\n\n");
                const QStringList lines = item->thinking.split(QLatin1Char('\n'));
                for (const QString &line : lines)
                    out += QStringLiteral("> ") + line + QStringLiteral("\n");
                out += QStringLiteral("\n");
            }
            out += item->text + QStringLiteral("\n\n");
            break;
        case HistoryKind::Tool:
            out += (item->toolPhase == ToolPhase::Run ? T("## 工具调用: ", "## Tool call: ")
                                                       : T("## 工具结果: ", "## Tool result: ")) +
                   item->toolTitle + QStringLiteral("\n\n");
            if (!item->toolBody.isEmpty()) {
                out += QStringLiteral("```text\n") + item->toolBody;
                if (!item->toolBody.endsWith(QLatin1Char('\n')))
                    out += QStringLiteral("\n");
                out += QStringLiteral("```\n\n");
            }
            break;
        }
    }
    return out;
}

void BranchDialog::onBranchSelected(int row)
{
    if (row < 0 || row >= m_branches.size()) {
        m_currentLeafId.clear();
        m_preview->clear();
        return;
    }
    m_currentLeafId = m_branches.at(row).leafId;
    QString html = QStringLiteral("<html><body>");
    const auto items = SessionHistory::branchItems(m_path, m_currentLeafId);
    for (const auto &item : items) {
        if (!item)
            continue;
        if (item->kind == HistoryKind::Assistant) {
            html += QStringLiteral("<h3>PI</h3>");
            if (!item->thinking.trimmed().isEmpty()) {
                html += QStringLiteral("<blockquote>")
                        + item->thinking.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"))
                        + QStringLiteral("</blockquote>");
            }
            html += markdownToHtml(item->text);
        } else if (item->kind == HistoryKind::User) {
            html += QStringLiteral("<h3>")
                    + (T("你", "You")).toHtmlEscaped()
                    + QStringLiteral("</h3><p>")
                    + item->text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"))
                    + QStringLiteral("</p>");
        } else {
            html += QStringLiteral("<h3>")
                    + (T("工具", "Tool")).toHtmlEscaped()
                    + QStringLiteral(": ")
                    + item->toolTitle.toHtmlEscaped()
                    + QStringLiteral("</h3>");
            if (!item->toolBody.isEmpty()) {
                html += QStringLiteral("<pre>") + item->toolBody.toHtmlEscaped()
                        + QStringLiteral("</pre>");
            }
        }
    }
    html += QStringLiteral("</body></html>");
    m_preview->setHtml(html);
}

void BranchDialog::copyCurrentBranch()
{
    if (m_currentLeafId.isEmpty())
        return;
    QApplication::clipboard()->setText(branchMarkdown(m_currentLeafId));
}

} // namespace ada
