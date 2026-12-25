#pragma once

#include "core/config.h"

#include <QDialog>

class QComboBox;
class QLineEdit;
class QSpinBox;
class QPushButton;
class QTabWidget;

namespace ada {

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    enum class Page {
        General = 0,
        Sessions = 1,
        Pi = 2,
        Shortcuts = 3,
        About = 4
    };

    explicit SettingsDialog(const AppConfig &config, Page initialPage = Page::General,
                            QWidget *parent = nullptr);
    AppConfig config() const { return m_config; }
    void setCurrentPage(Page page);

private slots:
    void accept() override;
    void chooseCwd();
    void chooseSessionDir();
    void updateIcons();

private:
    AppConfig m_config;
    QTabWidget *m_tabs = nullptr;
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
