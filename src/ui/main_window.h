#pragma once

#include "core/config.h"
#include "core/session_store.h"

#include <QMainWindow>
#include <QPointer>
#include <QVector>

class QLabel;
class QLineEdit;
class QListWidget;
class QPoint;
class QTabWidget;

namespace ada {

class ChatTab;
class PluginDialog;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const AppConfig &config, QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
    void onNewSession();
    void onRefreshSessions();
    void onSearchChanged(const QString &text);
    void onSessionItemClicked();
    void onSessionContextMenu(const QPoint &pos);
    void onCloseTab(int index);
    void onCurrentTabChanged(int index);

private:
    void buildUi();
    void reloadSessions();
    void applyFilter();
    void saveConfig();
    ChatTab *openSession(const QString &path);
    ChatTab *currentTab() const;
    ChatTab *findTabByPath(const QString &path) const;
    void addTab(ChatTab *tab);
    void renameSession(const QString &path);
    void deleteSession(const QString &path);
    void openSessionDir(const QString &path);
    QString selectedSessionPath() const;

    AppConfig m_config;
    QVector<SessionInfo> m_sessions;
    QLineEdit *m_search = nullptr;
    QListWidget *m_list = nullptr;
    QTabWidget *m_tabs = nullptr;
    QLabel *m_placeholder = nullptr;
    QPointer<PluginDialog> m_pluginDialog;
};

} // namespace ada
