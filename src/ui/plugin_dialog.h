#pragma once

#include "core/config.h"

#include <QDialog>
#include <QProcess>

class QCheckBox;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProcess;
class QPushButton;

namespace ada {

class PluginDialog : public QDialog {
    Q_OBJECT
public:
    explicit PluginDialog(const AppConfig &config, QWidget *parent = nullptr);
    ~PluginDialog() override;

signals:
    void extensionsChanged();

private slots:
    void refreshList();
    void installClicked();
    void updateAll();
    void onProcessFinished(int exitCode, QProcess::ExitStatus status);

private:
    void runPi(const QString &action, const QStringList &args, bool mutate);
    void appendOutput(const QString &text);
    void parseList(const QString &out);
    void removePackage(const QString &source, const QString &scope);

    AppConfig m_config;
    QListWidget *m_list = nullptr;
    QLineEdit *m_install = nullptr;
    QCheckBox *m_local = nullptr;
    QPushButton *m_installBtn = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    QPushButton *m_updateBtn = nullptr;
    QPlainTextEdit *m_output = nullptr;
    QProcess *m_proc = nullptr;
    bool m_busy = false;
    bool m_mutate = false;
    QString m_action;
    QString m_stdout;
};

} // namespace ada
