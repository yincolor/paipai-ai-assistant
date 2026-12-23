#pragma once

#include "core/session_history.h"

#include <QDialog>
#include <QVector>

class QListWidget;
class QPushButton;
class QTextBrowser;

namespace ada {

class BranchDialog : public QDialog {
    Q_OBJECT
public:
    explicit BranchDialog(const QString &sessionPath, QWidget *parent = nullptr);

private slots:
    void onBranchSelected(int row);
    void copyCurrentBranch();

private:
    QString branchMarkdown(const QString &leafId) const;
    void updateIcons();

    QString m_path;
    QVector<BranchInfo> m_branches;
    QString m_currentLeafId;
    QListWidget *m_list = nullptr;
    QTextBrowser *m_preview = nullptr;
    QPushButton *m_copyButton = nullptr;
    QPushButton *m_closeButton = nullptr;
};

} // namespace ada
