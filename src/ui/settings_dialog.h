#pragma once

#include "core/config.h"

#include <QDialog>

class QComboBox;
class QLineEdit;
class QSpinBox;
class QPushButton;

namespace ada {

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(const AppConfig &config, QWidget *parent = nullptr);
    AppConfig config() const { return m_config; }

private slots:
    void accept() override;
    void chooseCwd();
    void chooseSessionDir();
    void updateIcons();

private:
    AppConfig m_config;
    QLineEdit *m_piCommand = nullptr;
    QLineEdit *m_cwd = nullptr;
    QLineEdit *m_sessionDir = nullptr;
    QSpinBox *m_fontSize = nullptr;
    QComboBox *m_language = nullptr;
    QComboBox *m_theme = nullptr;
    QPushButton *m_cwdBrowse = nullptr;
    QPushButton *m_sessionBrowse = nullptr;
};

} // namespace ada
