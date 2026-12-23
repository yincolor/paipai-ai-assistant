#pragma once

#include "core/config.h"

#include <QDialog>
#include <QProcess>
#include <QStringConverter>

#include <memory>

class QCheckBox;
class QLineEdit;
class QListWidget;
class QLabel;
class QPlainTextEdit;
class QProcess;
class QPushButton;

namespace ada {

class PluginDialog : public QDialog {
    Q_OBJECT
public:
    explicit PluginDialog(const AppConfig &config, QWidget *parent = nullptr);
    ~PluginDialog() override;
    QString outputText() const;
    bool isBusy() const { return m_busy; }
    void retranslateUi();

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
    QString cleanOutput(const QString &text) const;
    QString decodeStream(std::unique_ptr<QStringDecoder> &decoder,
                         const QByteArray &bytes) const;
    void handleStdout(const QByteArray &bytes);
    void handleStderr(const QByteArray &bytes);
    void parseList(const QString &out);
    void removePackage(const QString &source, const QString &scope);
    void updateIcons();

    AppConfig m_config;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_warnLabel = nullptr;
    QLabel *m_outputLabel = nullptr;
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
    std::unique_ptr<QStringDecoder> m_stdoutDecoder;
    std::unique_ptr<QStringDecoder> m_stderrDecoder;
};

} // namespace ada
