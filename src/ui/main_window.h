#pragma once

#include "core/config.h"
#include "core/session_store.h"

#include <QMainWindow>
#include <QPointer>
#include <QThreadPool>
#include <QVector>

class QAction;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QPoint;
class QPushButton;
class QSplitter;
class QTabWidget;
class QTimer;
class QToolButton;

namespace ada {

class ChatTab;
class ClipboardHistory;
class PluginDialog;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const AppConfig &config, QWidget *parent = nullptr);
    ~MainWindow() override;
    void setLanguage(const QString &code);
    void setTheme(const QString &code);
    QString theme() const { return m_config.theme; }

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
    void retranslateUi();
    void updateThemeUi();
    void updateIcons();
    void reloadSessions();
    void scheduleReloadSessions();
    void onScanFinished(quint64 generation, QVector<SessionInfo> sessions);
    void applyFilter();
    void saveConfig();
    void scheduleSaveConfig();
    ChatTab *openSession(const QString &path);
    ChatTab *openForkSession(const QString &sourcePath, const QString &targetCwd,
                             bool deleteOld);
    void forkChooseDir(const QString &path, bool deleteOld);
    void showMissingCwdDialog(const QString &path, const SessionInfo &info);
    ChatTab *currentTab() const;
    ChatTab *findTabByPath(const QString &path) const;
    void addTab(ChatTab *tab);
    void updateTabStatus(ChatTab *tab);
    void renameSession(const QString &path);
    void deleteSession(const QString &path);
    void openSessionDir(const QString &path);
    QString selectedSessionPath() const;
    void openSettings();
    void showShortcuts();
    void openPluginDialog();
    void applyFontSize(int size);
    void adjustFontSize(int delta);
    void exportCurrentMarkdown();
    void copyCurrentMarkdown();
    void showBranchesForPath(const QString &path);
    void togglePinned(const QString &path);
    bool isPinned(const QString &path) const;
    void sortSessions();
    void updateRecentSession(const QString &path);

    AppConfig m_config;
    QVector<SessionInfo> m_sessions;
    QLineEdit *m_search = nullptr;
    QToolButton *m_newBtn = nullptr;
    QToolButton *m_refreshBtn = nullptr;
    QListWidget *m_list = nullptr;
    QComboBox *m_sortCombo = nullptr;
    QSplitter *m_splitter = nullptr;
    QMenu *m_langMenu = nullptr;
    QMenu *m_viewMenu = nullptr;
    QMenu *m_settingsMenu = nullptr;
    QMenu *m_themeMenu = nullptr;
    QAction *m_langZhAct = nullptr;
    QAction *m_langEnAct = nullptr;
    QAction *m_themeSystemAct = nullptr;
    QAction *m_themeLightAct = nullptr;
    QAction *m_themeDarkAct = nullptr;
    QAction *m_searchAction = nullptr;
    QAction *m_settingsAct = nullptr;
    QAction *m_shortcutsAct = nullptr;
    QAction *m_pluginsAct = nullptr;
    QAction *m_zoomInAct = nullptr;
    QAction *m_zoomOutAct = nullptr;
    QAction *m_zoomResetAct = nullptr;
    QTabWidget *m_tabs = nullptr;
    QLabel *m_placeholder = nullptr;
    QTimer *m_saveTimer = nullptr;
    QTimer *m_reloadTimer = nullptr;
    QThreadPool m_scanPool;
    quint64 m_scanGeneration = 0;
    bool m_scanRunning = false;
    bool m_scanQueued = false;
    QPointer<PluginDialog> m_pluginDialog;
    ClipboardHistory *m_clipHistory = nullptr;
};

} // namespace ada
