#include "main_window.h"
#include "core/app_log.h"
#include "core/i18n.h"
#include "app_icon.h"

#include "branch_dialog.h"
#include "chat_tab.h"
#include "clipboard_history.h"
#include "plugin_dialog.h"
#include "settings_dialog.h"
#include "virtual_chat_view.h"
#include "core/session_store.h"
#include "theme.h"
#include "toast.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QActionGroup>
#include <QDesktopServices>
#include <QDialog>
#include <QFileDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QAction>
#include <QMessageBox>
#include <QMetaObject>
#include <QRunnable>
#include <QMouseEvent>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTabBar>
#include <QTimer>
#include <QUrl>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>

namespace ada {

MainWindow::MainWindow(const AppConfig &config, QWidget *parent)
    : QMainWindow(parent)
    , m_config(config)
{
    setWindowTitle(T("派派AI助手", "Paipai AI Assistant"));
    setWindowIcon(appIcon());
    resize(m_config.windowWidth, m_config.windowHeight);
    m_toastCenter = new ToastCenter(this, this);
    m_clipHistory = new ClipboardHistory(this);
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(300);
    connect(m_saveTimer, &QTimer::timeout, this, &MainWindow::saveConfig);
    m_reloadTimer = new QTimer(this);
    m_reloadTimer->setSingleShot(true);
    m_reloadTimer->setInterval(300);
    connect(m_reloadTimer, &QTimer::timeout, this, &MainWindow::reloadSessions);
    m_scanPool.setMaxThreadCount(1);
    buildUi();
    updateIcons();
    updateSortUi();
    connect(&themeManager(), &ThemeManager::themeChanged, this, [this]() { updateIcons(); });
    reloadSessions();
}

MainWindow::~MainWindow()
{
    m_scanPool.clear();
    m_scanPool.waitForDone();
}

void MainWindow::buildUi()
{
    m_splitter = new QSplitter(this);
    auto *sidebar = new QWidget(m_splitter);
    auto *sideLayout = new QVBoxLayout(sidebar);
    sideLayout->setContentsMargins(4, 4, 4, 4);
    sideLayout->setSpacing(4);

    auto *sidebarRow = new QHBoxLayout();
    sidebarRow->setContentsMargins(0, 0, 0, 0);
    sidebarRow->setSpacing(4);
    auto makeSidebarToolButton = [sidebar](const QString &name, const QString &tip) {
        auto *btn = new QToolButton(sidebar);
        btn->setObjectName(name);
        btn->setAutoRaise(true);
        btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(30, 30);
        btn->setToolTip(tip);
        btn->setAccessibleName(tip);
        btn->setAccessibleDescription(tip);
        return btn;
    };
    m_newBtn = makeSidebarToolButton(QStringLiteral("newSessionButton"),
                                     T("新建会话", "New session"));
    m_refreshBtn = makeSidebarToolButton(QStringLiteral("refreshSessionsButton"),
                                         T("刷新会话列表", "Refresh session list"));
    m_fontBtn = makeSidebarToolButton(QStringLiteral("fontButton"),
                                      T("字体大小", "Font size"));
    m_fontBtn->setPopupMode(QToolButton::InstantPopup);
    m_settingsBtn = makeSidebarToolButton(QStringLiteral("settingsButton"),
                                          T("设置", "Settings"));
    m_pluginBtn = makeSidebarToolButton(QStringLiteral("pluginButton"),
                                        T("插件 / 扩展", "Plugins / Extensions"));
    sidebarRow->addWidget(m_newBtn);
    sidebarRow->addWidget(m_refreshBtn);
    sidebarRow->addSpacing(6);
    sidebarRow->addWidget(m_fontBtn);
    sidebarRow->addWidget(m_settingsBtn);
    sidebarRow->addWidget(m_pluginBtn);
    sidebarRow->addStretch(1);
    sideLayout->addLayout(sidebarRow);

    m_fontMenu = new QMenu(this);
    m_fontMenu->setObjectName(QStringLiteral("fontMenu"));
    m_zoomInAct = new QAction(T("增大字体", "Increase font size"), this);
    m_zoomOutAct = new QAction(T("减小字体", "Decrease font size"), this);
    m_zoomResetAct = new QAction(T("重置字体大小", "Reset font size"), this);
    m_zoomInAct->setObjectName(QStringLiteral("zoomInAction"));
    m_zoomOutAct->setObjectName(QStringLiteral("zoomOutAction"));
    m_zoomResetAct->setObjectName(QStringLiteral("zoomResetAction"));
    m_zoomInAct->setShortcuts({QKeySequence::ZoomIn, QKeySequence(QStringLiteral("Ctrl+="))});
    m_zoomOutAct->setShortcuts({QKeySequence::ZoomOut, QKeySequence(QStringLiteral("Ctrl+-"))});
    m_zoomResetAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+0")));
    m_fontMenu->addAction(m_zoomInAct);
    m_fontMenu->addAction(m_zoomOutAct);
    m_fontMenu->addAction(m_zoomResetAct);
    addAction(m_zoomInAct);
    addAction(m_zoomOutAct);
    addAction(m_zoomResetAct);
    connect(m_zoomInAct, &QAction::triggered, this, [this]() { adjustFontSize(1); });
    connect(m_zoomOutAct, &QAction::triggered, this, [this]() { adjustFontSize(-1); });
    connect(m_zoomResetAct, &QAction::triggered, this, [this]() { applyFontSize(12); saveConfig(); });
    m_fontBtn->setMenu(m_fontMenu);
    connect(m_settingsBtn, &QToolButton::clicked, this, &MainWindow::openSettings);
    connect(m_pluginBtn, &QToolButton::clicked, this, &MainWindow::openPluginDialog);

    auto *searchRow = new QHBoxLayout();
    searchRow->setContentsMargins(0, 0, 0, 0);
    searchRow->setSpacing(4);
    m_search = new QLineEdit(sidebar);
    m_search->setObjectName(QStringLiteral("sessionSearchEdit"));
    m_search->setPlaceholderText(T("搜索会话…", "Search sessions…"));
    m_search->setClearButtonEnabled(true);
    m_searchAction = m_search->addAction(themeIcon(QStringLiteral("search")), QLineEdit::LeadingPosition);
    searchRow->addWidget(m_search, 1);

    m_sortBtn = makeSidebarToolButton(QStringLiteral("sessionSortButton"),
                                      T("排序方式", "Sort order"));
    m_sortBtn->setPopupMode(QToolButton::InstantPopup);
    m_sortMenu = new QMenu(this);
    m_sortMenu->setObjectName(QStringLiteral("sessionSortMenu"));
    auto *sortGroup = new QActionGroup(this);
    sortGroup->setExclusive(true);
    auto makeSortAction = [this, sortGroup](const QString &objectName,
                                            const QString &mode,
                                            const QString &text) {
        auto *act = m_sortMenu->addAction(text);
        act->setObjectName(objectName);
        act->setCheckable(true);
        act->setData(mode);
        sortGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, mode]() { setSessionSort(mode); });
        return act;
    };
    m_sortRecentAct = makeSortAction(QStringLiteral("sortRecentAction"),
                                     QStringLiteral("recent"),
                                     T("最近活动", "Recent activity"));
    m_sortOpenedAct = makeSortAction(QStringLiteral("sortOpenedAction"),
                                     QStringLiteral("opened"),
                                     T("最近打开", "Recently opened"));
    m_sortNameAct = makeSortAction(QStringLiteral("sortNameAction"),
                                   QStringLiteral("name"),
                                   T("按名称", "Name"));
    m_sortBtn->setMenu(m_sortMenu);
    searchRow->addWidget(m_sortBtn);
    sideLayout->addLayout(searchRow);

    m_list = new QListWidget(sidebar);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    sideLayout->addWidget(m_list, 1);

    m_tabs = new QTabWidget(m_splitter);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(false);
    m_tabs->setDocumentMode(false);

    m_placeholder = new QLabel(T("选择或新建一个会话", "Select or create a session"), m_tabs);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_tabs->addTab(m_placeholder, T("会话", "Session"));
    m_tabs->setTabsClosable(false);
    m_tabs->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);

    m_splitter->addWidget(sidebar);
    m_splitter->addWidget(m_tabs);
    m_splitter->setStretchFactor(1, 1);
    {
        QList<int> sizes;
        const QStringList parts = m_config.splitterSizes.split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QString &part : parts) {
            bool ok = false;
            const int v = part.toInt(&ok);
            if (ok && v > 0)
                sizes.append(v);
        }
        if (sizes.size() == 2 && sizes.at(0) >= 80 && sizes.at(1) >= 200)
            m_splitter->setSizes(sizes);
        else
            m_splitter->setSizes({240, 900});
    }
    setCentralWidget(m_splitter);
    m_toastCenter->post(ToastLevel::Info, T("就绪", "Ready"), 2000);

    connect(m_search, &QLineEdit::textChanged, this, &MainWindow::onSearchChanged);
    connect(m_newBtn, &QToolButton::clicked, this, &MainWindow::onNewSession);
    connect(m_refreshBtn, &QToolButton::clicked, this, &MainWindow::onRefreshSessions);
    connect(m_list, &QListWidget::customContextMenuRequested,
            this, &MainWindow::onSessionContextMenu);
    m_list->viewport()->installEventFilter(this);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::onCloseTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
}

void MainWindow::setLanguage(const QString &code)
{
    if (!ada::i18nSetLanguage(code))
        return;
    m_config.language = ada::i18nLanguageCode();
    saveConfig();
    retranslateUi();
}

void MainWindow::setTheme(const QString &code)
{
    const QString mode = themeModeCode(parseThemeMode(code));
    m_config.theme = mode;
    applyTheme(mode);
    saveConfig();
    updateIcons();
}

void MainWindow::setSessionSort(const QString &mode)
{
    if (mode.isEmpty() || m_config.sessionSort == mode)
        return;
    m_config.sessionSort = mode;
    saveConfig();
    reloadSessions();
}

void MainWindow::updateSortUi()
{
    if (!m_sortBtn || !m_sortRecentAct || !m_sortOpenedAct || !m_sortNameAct)
        return;
    const QString mode = m_config.sessionSort == QLatin1String("name")
                             ? QStringLiteral("name")
                             : (m_config.sessionSort == QLatin1String("opened")
                                    ? QStringLiteral("opened")
                                    : QStringLiteral("recent"));
    m_sortRecentAct->setText(T("最近活动", "Recent activity"));
    m_sortOpenedAct->setText(T("最近打开", "Recently opened"));
    m_sortNameAct->setText(T("按名称", "Name"));
    m_sortRecentAct->setChecked(mode == QLatin1String("recent"));
    m_sortOpenedAct->setChecked(mode == QLatin1String("opened"));
    m_sortNameAct->setChecked(mode == QLatin1String("name"));
    const QString label = mode == QLatin1String("name")
                              ? T("按名称", "Name")
                              : (mode == QLatin1String("opened")
                                     ? T("最近打开", "Recently opened")
                                     : T("最近活动", "Recent activity"));
    const QString tip = T("排序：%1", "Sort: %1").arg(label);
    m_sortBtn->setToolTip(tip);
    m_sortBtn->setAccessibleName(T("排序会话", "Sort sessions"));
    m_sortBtn->setAccessibleDescription(tip);
}

void MainWindow::updateIcons()
{
    if (m_searchAction)
        m_searchAction->setIcon(themeIcon(QStringLiteral("search")));
    if (m_sortBtn)
        m_sortBtn->setIcon(themeIcon(QStringLiteral("sort")));
    if (m_newBtn) {
        m_newBtn->setIcon(themeIcon(QStringLiteral("new-session")));
        m_newBtn->setIconSize(QSize(18, 18));
    }
    if (m_refreshBtn) {
        m_refreshBtn->setIcon(themeIcon(QStringLiteral("refresh")));
        m_refreshBtn->setIconSize(QSize(18, 18));
    }
    if (m_fontBtn) {
        m_fontBtn->setIcon(themeIcon(QStringLiteral("font")));
        m_fontBtn->setIconSize(QSize(18, 18));
    }
    if (m_settingsBtn) {
        m_settingsBtn->setIcon(themeIcon(QStringLiteral("settings")));
        m_settingsBtn->setIconSize(QSize(18, 18));
    }
    if (m_pluginBtn) {
        m_pluginBtn->setIcon(themeIcon(QStringLiteral("plugin")));
        m_pluginBtn->setIconSize(QSize(18, 18));
    }
    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i)))
                updateTabStatus(tab);
        }
    }
}

void MainWindow::retranslateUi()
{
    setWindowTitle(T("派派AI助手", "Paipai AI Assistant"));
    if (m_search)
        m_search->setPlaceholderText(T("搜索会话…", "Search sessions…"));
    if (m_newBtn) {
        const QString tip = T("新建会话", "New session");
        m_newBtn->setToolTip(tip);
        m_newBtn->setAccessibleName(tip);
        m_newBtn->setAccessibleDescription(tip);
    }
    if (m_refreshBtn) {
        const QString tip = T("刷新会话列表", "Refresh session list");
        m_refreshBtn->setToolTip(tip);
        m_refreshBtn->setAccessibleName(tip);
        m_refreshBtn->setAccessibleDescription(tip);
    }
    if (m_fontBtn) {
        const QString tip = T("字体大小", "Font size");
        m_fontBtn->setToolTip(tip);
        m_fontBtn->setAccessibleName(tip);
        m_fontBtn->setAccessibleDescription(tip);
    }
    if (m_settingsBtn) {
        const QString tip = T("设置", "Settings");
        m_settingsBtn->setToolTip(tip);
        m_settingsBtn->setAccessibleName(tip);
        m_settingsBtn->setAccessibleDescription(tip);
    }
    if (m_pluginBtn) {
        const QString tip = T("插件 / 扩展", "Plugins / Extensions");
        m_pluginBtn->setToolTip(tip);
        m_pluginBtn->setAccessibleName(tip);
        m_pluginBtn->setAccessibleDescription(tip);
    }
    if (m_zoomInAct)
        m_zoomInAct->setText(T("增大字体", "Increase font size"));
    if (m_zoomOutAct)
        m_zoomOutAct->setText(T("减小字体", "Decrease font size"));
    if (m_zoomResetAct)
        m_zoomResetAct->setText(T("重置字体大小", "Reset font size"));
    if (m_placeholder)
        m_placeholder->setText(T("选择或新建一个会话", "Select or create a session"));
    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (m_tabs->widget(i) == m_placeholder)
                m_tabs->setTabText(i, T("会话", "Session"));
        }
    }
    updateSortUi();
    updateIcons();
    if (m_pluginDialog)
        m_pluginDialog->retranslateUi();
    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i))) {
                tab->retranslateUi();
                const int idx = m_tabs->indexOf(tab);
                if (idx >= 0)
                    m_tabs->setTabText(idx, tab->title());
                updateTabStatus(tab);
            }
        }
    }
    reloadSessions();
    if (m_tabs && m_tabs->count() > 0) {
        if (ChatTab *tab = currentTab())
            setWindowTitle(T("派派AI助手 - ", "Paipai AI Assistant - ") + tab->title());
        else
            setWindowTitle(T("派派AI助手", "Paipai AI Assistant"));
    }
}

void MainWindow::reloadSessions()
{
    if (m_scanRunning) {
        m_scanQueued = true;
        return;
    }
    m_scanRunning = true;
    const quint64 generation = ++m_scanGeneration;
    const QString rootDir = m_config.effectiveSessionDir();
    QPointer<MainWindow> self(this);
    class ScanRunnable : public QRunnable {
    public:
        explicit ScanRunnable(std::function<void()> fn)
            : m_fn(std::move(fn)) {}
        void run() override { m_fn(); }
    private:
        std::function<void()> m_fn;
    };
    m_scanPool.start(new ScanRunnable([self, rootDir, generation]() {
        QVector<SessionInfo> sessions = SessionStore::scan(rootDir);
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self.data(),
            [self, generation, sessions = std::move(sessions)]() mutable {
                if (!self)
                    return;
                self->onScanFinished(generation, std::move(sessions));
            },
            Qt::QueuedConnection);
    }));
}

void MainWindow::scheduleReloadSessions()
{
    if (m_reloadTimer)
        m_reloadTimer->start();
}

void MainWindow::onScanFinished(quint64 generation, QVector<SessionInfo> sessions)
{
    if (generation != m_scanGeneration)
        return;
    m_scanRunning = false;
    const QString selected = selectedSessionPath();
    m_sessions = std::move(sessions);
    sortSessions();
    applyFilter();
    if (!selected.isEmpty()) {
        for (int i = 0; i < m_list->count(); ++i) {
            QListWidgetItem *item = m_list->item(i);
            if (item->data(Qt::UserRole).toString() == selected) {
                m_list->setCurrentItem(item);
                break;
            }
        }
    }
    if (m_scanQueued) {
        m_scanQueued = false;
        reloadSessions();
    }
}

void MainWindow::applyFilter()
{
    const QString q = m_search ? m_search->text() : QString();
    m_list->clear();
    for (const SessionInfo &info : m_sessions) {
        if (!info.matches(q))
            continue;
        const bool pinned = isPinned(info.path);
        auto *item = new QListWidgetItem((pinned ? QStringLiteral("★ ") : QString()) + info.displayName(), m_list);
        item->setData(Qt::UserRole, info.path);
        item->setToolTip(info.path);
    }
}

void MainWindow::onRefreshSessions()
{
    reloadSessions();
}

void MainWindow::onSearchChanged(const QString &text)
{
    Q_UNUSED(text);
    applyFilter();
}

QString MainWindow::selectedSessionPath() const
{
    if (!m_list)
        return QString();
    QListWidgetItem *item = m_list->currentItem();
    if (!item)
        return QString();
    return item->data(Qt::UserRole).toString();
}

void MainWindow::onSessionItemClicked()
{
    const QString path = selectedSessionPath();
    if (!path.isEmpty())
        openSession(path);
}

ChatTab *MainWindow::findTabByPath(const QString &path) const
{
    if (!m_tabs || path.isEmpty())
        return nullptr;
    for (int i = 0; i < m_tabs->count(); ++i) {
        ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i));
        if (!tab)
            continue;
        if (tab->sessionPath() == path)
            return tab;
    }
    return nullptr;
}

ChatTab *MainWindow::currentTab() const
{
    if (!m_tabs)
        return nullptr;
    return qobject_cast<ChatTab *>(m_tabs->currentWidget());
}

void MainWindow::updateTabStatus(ChatTab *tab)
{
    if (!m_tabs || !tab)
        return;
    const int idx = m_tabs->indexOf(tab);
    if (idx < 0)
        return;
    const bool waiting = tab->isWaitingForExtension();
    const bool running = tab->isAgentRunning();
    if (waiting) {
        m_tabs->setTabIcon(idx, themeIcon(QStringLiteral("warning")));
        m_tabs->setTabToolTip(idx, tab->title() + T("（等待交互）", " (waiting for input)"));
    } else if (running) {
        m_tabs->setTabIcon(idx, themeIcon(QStringLiteral("restart")));
        m_tabs->setTabToolTip(idx, tab->title() + T("（运行中）", " (running)"));
    } else {
        m_tabs->setTabIcon(idx, QIcon());
        m_tabs->setTabToolTip(idx, tab->title());
    }
}

ChatTab *MainWindow::openSession(const QString &path)
{
    if (path.isEmpty())
        return nullptr;
    if (ChatTab *existing = findTabByPath(path)) {
        m_tabs->setCurrentWidget(existing);
        existing->focusComposer();
        updateRecentSession(path);
        return existing;
    }
    SessionInfo info;
    const bool parsed = SessionStore::parseFileCached(path, &info);
    if (parsed && !info.cwd.isEmpty() && !QDir(info.cwd).exists()) {
        showMissingCwdDialog(path, info);
        return nullptr;
    }
    AppConfig cfg = m_config;
    if (parsed && !info.cwd.isEmpty() && QDir(info.cwd).exists())
        cfg.cwd = info.cwd;
    auto *tab = new ChatTab(cfg, path, m_tabs, true,
                            parsed ? info.displayName() : QString());
    addTab(tab);
    updateRecentSession(path);
    return tab;
}

ChatTab *MainWindow::openForkSession(const QString &sourcePath, const QString &targetCwd,
                                     bool deleteOld)
{
    if (sourcePath.isEmpty() || targetCwd.isEmpty() || !QDir(targetCwd).exists()) {
        QMessageBox::warning(this, T("在其它目录继续", "Continue in another directory"),
                             T("所选工作目录不存在", "Selected working directory does not exist"));
        return nullptr;
    }
    ChatTab *running = findTabByPath(sourcePath);
    if (running && running->isAgentRunning()) {
        QMessageBox::information(this, T("在其它目录继续", "Continue in another directory"),
                                 T("当前会话正在运行，请先停止", "The current session is running; stop it first"));
        return nullptr;
    }
    AppConfig cfg = m_config;
    cfg.cwd = targetCwd;
    auto *tab = new ChatTab(cfg, sourcePath, m_tabs, true);
    tab->setForkSource(sourcePath, deleteOld);
    addTab(tab);
    m_toastCenter->post(ToastLevel::Info, T("正在目标目录创建派生会话…", "Creating derived session in target directory…"), 4000);
    return tab;
}

void MainWindow::forkChooseDir(const QString &path, bool deleteOld)
{
    ChatTab *running = findTabByPath(path);
    if (running && running->isAgentRunning()) {
        QMessageBox::information(this, T("在其它目录继续", "Continue in another directory"),
                                 T("当前会话正在运行，请先停止", "The current session is running; stop it first"));
        return;
    }
    const QString target = QFileDialog::getExistingDirectory(
        this, T("选择继续会话的工作目录", "Choose a working directory to continue the session"), m_config.cwd);
    if (!target.isEmpty())
        openForkSession(path, target, deleteOld);
}

void MainWindow::showMissingCwdDialog(const QString &path, const SessionInfo &info)
{
    QDialog dlg(this);
    dlg.setWindowTitle(T("原本工作目录缺失", "Original working directory missing"));
    dlg.setMinimumWidth(520);
    auto *lay = new QVBoxLayout(&dlg);
    const QString cwd = info.cwd.isEmpty() ? T("（未知）", "(unknown)") : info.cwd;
    auto *lbl = new QLabel(
        T("该会话保存的工作目录不存在，无法直接打开。\n\n工作目录：%1\n会话文件：%2", "The session's saved working directory does not exist and cannot be opened directly.\n\nWorking directory: %1\nSession file: %2")
            .arg(cwd, path), &dlg);
    lbl->setWordWrap(true);
    lbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(lbl);

    auto *check = new QCheckBox(T("是否删除旧的会话？", "Delete the old session?"), &dlg);
    check->setChecked(true);
    lay->addWidget(check);
    auto *hint = new QLabel(
        T("选择“在其它目录继续”后，将在所选目录创建派生会话；勾选删除时，仅在派生成功后删除原会话。", "After choosing \"Continue in another directory\", a derived session will be created in the selected directory; if deletion is checked, the original session is deleted only after the derived session succeeds."),
        &dlg);
    hint->setWordWrap(true);
    lay->addWidget(hint);

    auto *buttons = new QHBoxLayout();
    auto *openDirBtn = new QPushButton(T("打开会话文件所在目录", "Open session file directory"), &dlg);
    auto *deleteBtn = new QPushButton(T("删除会话…", "Delete session…"), &dlg);
    auto *cancelBtn = new QPushButton(T("取消", "Cancel"), &dlg);
    auto *continueBtn = new QPushButton(T("在其它目录继续…", "Continue in another directory…"), &dlg);
    continueBtn->setDefault(true);
    buttons->addWidget(openDirBtn);
    buttons->addWidget(deleteBtn);
    buttons->addStretch(1);
    buttons->addWidget(cancelBtn);
    buttons->addWidget(continueBtn);
    lay->addLayout(buttons);

    int action = 0; // 0 cancel, 1 continue, 2 delete, 3 openDir
    connect(openDirBtn, &QPushButton::clicked, &dlg, [&]() {
        action = 3;
        dlg.accept();
    });
    connect(deleteBtn, &QPushButton::clicked, &dlg, [&]() {
        action = 2;
        dlg.accept();
    });
    connect(continueBtn, &QPushButton::clicked, &dlg, [&]() {
        action = 1;
        dlg.accept();
    });
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;

    if (action == 3) {
        openSessionDir(path);
    } else if (action == 2) {
        deleteSession(path);
    } else if (action == 1) {
        const bool deleteOld = check->isChecked();
        const QString target = QFileDialog::getExistingDirectory(
            this, T("选择继续会话的工作目录", "Choose a working directory to continue the session"),
            m_config.cwd.isEmpty() ? QDir::homePath() : m_config.cwd);
        if (!target.isEmpty())
            openForkSession(path, target, deleteOld);
    }
}

void MainWindow::addTab(ChatTab *tab)
{
    if (!tab)
        return;
    if (m_placeholder) {
        const int idx = m_tabs->indexOf(m_placeholder);
        if (idx >= 0) {
            m_tabs->removeTab(idx);
            delete m_placeholder;
            m_placeholder = nullptr;
        }
    }
    const int idx = m_tabs->addTab(tab, tab->title());
    m_tabs->setTabsClosable(true);
    m_tabs->setCurrentIndex(idx);
    updateTabStatus(tab);
    tab->setClipboardHistory(m_clipHistory);
    connect(tab, &ChatTab::configChanged, this, [this, tab]() {
        const AppConfig cfg = tab->config();
        m_config.modelProvider = cfg.modelProvider;
        m_config.modelId = cfg.modelId;
        m_config.thinkingLevel = cfg.thinkingLevel;
        m_config.sessionFoldPrefs = cfg.sessionFoldPrefs;
        saveConfig();
    });
    connect(tab, &ChatTab::forkFinished, this,
            [this](const QString &oldPath, const QString &newPath, bool deleteOld) {
        if (!deleteOld || oldPath.isEmpty() || newPath.isEmpty() ||
            oldPath == newPath)
            return;
        if (ChatTab *oldTab = findTabByPath(oldPath)) {
            oldTab->stop();
            const int idx = m_tabs->indexOf(oldTab);
            if (idx >= 0)
                m_tabs->removeTab(idx);
            oldTab->deleteLater();
        }
        SessionInfo oldInfo;
        oldInfo.path = oldPath;
        if (SessionStore::remove(oldInfo)) {
            m_config.pinnedSessions.removeAll(oldPath);
            m_config.recentSessionFiles.removeAll(oldPath);
            m_config.removeSessionFoldMode(oldPath);
            if (m_config.lastSessionFile == oldPath)
                m_config.lastSessionFile.clear();
            saveConfig();
            m_toastCenter->post(ToastLevel::Info, T("派生会话已创建，原会话已删除", "Derived session created; original session deleted"), 4000);
        }
        scheduleReloadSessions();
    });
    connect(tab, &ChatTab::titleChanged, this, [this, tab](const QString &title) {
        const int i = m_tabs->indexOf(tab);
        if (i >= 0)
            m_tabs->setTabText(i, title);
        updateTabStatus(tab);
        if (m_tabs->count() == 1)
            setWindowTitle(T("派派AI助手 - ", "Paipai AI Assistant - ") + title);
    });
    connect(tab, &ChatTab::runningChanged, this, [this, tab](bool) {
        updateTabStatus(tab);
    });
    connect(tab, &ChatTab::extensionInteractionChanged, this, [this, tab](bool waiting) {
        updateTabStatus(tab);
        if (waiting && tab != currentTab()) {
            m_toastCenter->post(ToastLevel::Warning,
                                T("后台会话等待交互：", "Background session waiting for input: ")
                                    + tab->title(), 5000);
        }
    });
    connect(tab, &ChatTab::sessionPathChanged, this, [this](const QString &) {
        scheduleReloadSessions();
        saveConfig();
    });
    connect(tab, &ChatTab::notifyMessage, this, [this](const QString &msg, const QString &type) {
        ToastLevel level = ToastLevel::Info;
        if (type.contains(QStringLiteral("warn"), Qt::CaseInsensitive))
            level = ToastLevel::Warning;
        else if (type.contains(QStringLiteral("error"), Qt::CaseInsensitive))
            level = ToastLevel::Error;
        if (m_toastCenter)
            m_toastCenter->post(level, msg, 5000);
    });
    connect(tab, &ChatTab::continueInDirectoryRequested, this, [this, tab](const QString &dir) {
        if (!tab)
            return;
        const QString sourcePath = tab->sessionPath();
        if (sourcePath.isEmpty())
            return;
        openForkSession(sourcePath, dir, false);
    });
    connect(tab, &ChatTab::sessionRenamed, this, [this](const QString &, const QString &) {
        scheduleReloadSessions();
    });
    connect(tab, &ChatTab::exportMarkdownRequested, this, &MainWindow::exportCurrentMarkdown);
    connect(tab, &ChatTab::copyMarkdownRequested, this, &MainWindow::copyCurrentMarkdown);
    tab->start();
    tab->focusComposer();
}

void MainWindow::onNewSession()
{
    const QString startDir = !m_config.cwd.isEmpty() && QDir(m_config.cwd).exists()
                                 ? m_config.cwd
                                 : QDir::homePath();
    const QString dir = QFileDialog::getExistingDirectory(
        this, T("选择新会话的工作目录", "Choose a working directory for the new session"),
        startDir);
    if (dir.isEmpty())
        return;
    AppConfig cfg = m_config;
    cfg.cwd = dir;
    auto *tab = new ChatTab(cfg, QString(), m_tabs);
    addTab(tab);
}

void MainWindow::onCloseTab(int index)
{
    QWidget *w = m_tabs->widget(index);
    ChatTab *tab = qobject_cast<ChatTab *>(w);
    if (!tab) {
        return;
    }
    if (tab->isAgentRunning()) {
        const auto ans = QMessageBox::question(this, T("关闭标签页", "Close tab"),
                                               T("当前会话正在运行，仍要关闭吗？", "The current session is running. Close it anyway?"),
                                               QMessageBox::Yes | QMessageBox::No,
                                               QMessageBox::No);
        if (ans != QMessageBox::Yes)
            return;
    }
    tab->stop();
    m_tabs->removeTab(index);
    tab->deleteLater();
    if (m_tabs->count() == 0) {
        m_placeholder = new QLabel(T("选择或新建一个会话", "Select or create a session"), m_tabs);
        m_placeholder->setAlignment(Qt::AlignCenter);
        m_tabs->addTab(m_placeholder, T("会话", "Session"));
        m_tabs->setTabsClosable(false);
        m_tabs->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);
        setWindowTitle(T("派派AI助手", "Paipai AI Assistant"));
    }
    saveConfig();
}

void MainWindow::onCurrentTabChanged(int index)
{
    Q_UNUSED(index);
    scheduleSaveConfig();
}

void MainWindow::onSessionContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_list->itemAt(pos);
    if (!item)
        return;
    m_list->setCurrentItem(item);
    const QString path = item->data(Qt::UserRole).toString();
    if (path.isEmpty())
        return;
    QMenu menu;
    QAction *openDirAct = menu.addAction(themeIcon(QStringLiteral("folder")), T("打开所在目录", "Open containing directory"));
    QAction *forkAct = menu.addAction(themeIcon(QStringLiteral("restart")), T("在其它目录继续…", "Continue in another directory…"));
    QAction *branchAct = menu.addAction(themeIcon(QStringLiteral("chat")), T("查看分支…", "View branches…"));
    QAction *pinAct = menu.addAction(themeIcon(isPinned(path) ? QStringLiteral("close") : QStringLiteral("add")),
                                     isPinned(path) ? T("取消置顶", "Unpin") : T("置顶", "Pin"));
    menu.addSeparator();
    QAction *renameAct = menu.addAction(themeIcon(QStringLiteral("edit")), T("重命名会话", "Rename session"));
    QAction *deleteAct = menu.addAction(themeIcon(QStringLiteral("delete")), T("删除会话", "Delete session"));
    QPointer<MainWindow> self(this);
    QAction *chosen = menu.exec(m_list->viewport()->mapToGlobal(pos));
    if (!self || !chosen)
        return;
    if (chosen == openDirAct)
        openSessionDir(path);
    else if (chosen == forkAct)
        forkChooseDir(path, false);
    else if (chosen == branchAct)
        showBranchesForPath(path);
    else if (chosen == pinAct)
        togglePinned(path);
    else if (chosen == renameAct)
        renameSession(path);
    else if (chosen == deleteAct)
        deleteSession(path);
}

void MainWindow::openSessionDir(const QString &path)
{
    SessionInfo info;
    QString dirPath;
    if (SessionStore::parseFileCached(path, &info) && !info.cwd.isEmpty())
        dirPath = info.cwd;
    if (dirPath.isEmpty() || !QDir(dirPath).exists())
        dirPath = QFileInfo(path).absolutePath();
    QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath));
}

void MainWindow::renameSession(const QString &path)
{
    ChatTab *tab = findTabByPath(path);
    if (tab && tab->isAgentRunning()) {
        QMessageBox::information(this, T("重命名会话", "Rename session"), T("当前正在运行，请先停止", "Currently running; stop it first"));
        return;
    }
    SessionInfo info;
    SessionStore::parseFileCached(path, &info);
    bool ok = false;
    const QString current = info.name.isEmpty() ? info.displayName() : info.name;
    const QString name = QInputDialog::getText(this, T("重命名会话", "Rename session"),
                                               T("会话名称（留空则清除名称）", "Session name (leave empty to clear)"),
                                               QLineEdit::Normal, current, &ok);
    if (!ok)
        return;
    const QString trimmed = name.trimmed();
    if (!tab) {
        // Open the session in a tab so its pi process can apply the rename.
        tab = openSession(path);
    }
    if (!tab)
        return;
    tab->renameSession(trimmed);
}

void MainWindow::deleteSession(const QString &path)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i));
        if (tab && tab->sessionPath() == path && tab->isAgentRunning()) {
            QMessageBox::information(this, T("删除会话", "Delete session"), T("当前会话正在运行，请先停止", "The current session is running; stop it first"));
            return;
        }
    }
    const auto ans = QMessageBox::question(this, T("删除会话", "Delete session"),
                                           T("确定删除该会话文件吗？\n", "Delete this session file?\n") + path,
                                           QMessageBox::Yes | QMessageBox::No,
                                           QMessageBox::No);
    if (ans != QMessageBox::Yes)
        return;
    for (int i = m_tabs->count() - 1; i >= 0; --i) {
        ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i));
        if (tab && tab->sessionPath() == path) {
            tab->stop();
            m_tabs->removeTab(i);
            tab->deleteLater();
        }
    }
    if (m_tabs->count() == 0) {
        m_placeholder = new QLabel(T("选择或新建一个会话", "Select or create a session"), m_tabs);
        m_placeholder->setAlignment(Qt::AlignCenter);
        m_tabs->addTab(m_placeholder, T("会话", "Session"));
        m_tabs->setTabsClosable(false);
        m_tabs->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);
        setWindowTitle(T("派派AI助手", "Paipai AI Assistant"));
    }
    SessionInfo info;
    info.path = path;
    if (!SessionStore::remove(info))
        QMessageBox::warning(this, T("删除会话", "Delete session"), T("删除失败", "Delete failed"));
    m_config.pinnedSessions.removeAll(path);
    m_config.recentSessionFiles.removeAll(path);
    m_config.removeSessionFoldMode(path);
    if (m_config.lastSessionFile == path)
        m_config.lastSessionFile.clear();
    saveConfig();
    reloadSessions();
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event)
{
    if (m_list && obj == m_list->viewport() &&
        event->type() == QEvent::MouseButtonRelease) {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton) {
            QListWidgetItem *item = m_list->itemAt(me->pos());
            if (item) {
                m_list->setCurrentItem(item);
                onSessionItemClicked();
            }
        }
    }
    return QMainWindow::eventFilter(obj, event);
}

void MainWindow::openPluginDialog()
{
    if (!m_pluginDialog) {
        m_pluginDialog = new PluginDialog(m_config, this);
        m_pluginDialog->setAttribute(Qt::WA_DeleteOnClose, true);
        connect(m_pluginDialog, &PluginDialog::extensionsChanged, this, [this]() {
            bool restarted = false;
            for (int i = 0; i < m_tabs->count(); ++i) {
                ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i));
                if (tab && !tab->isAgentRunning()) {
                    tab->restartPi();
                    restarted = true;
                }
            }
            m_toastCenter->post(ToastLevel::Info,
                restarted
                    ? T("插件配置已更新，已重启空闲会话以加载扩展", "Plugin configuration updated; restarted idle sessions to load extensions")
                    : T("插件配置已更新，请在空闲时重启会话以加载扩展", "Plugin configuration updated; restart idle sessions to load extensions"),
                5000);
        });
    }
    m_pluginDialog->show();
    m_pluginDialog->raise();
    m_pluginDialog->activateWindow();
}

void MainWindow::openSettings()
{
    SettingsDialog dlg(m_config, SettingsDialog::Page::General, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const AppConfig updated = dlg.config();
    const QString newLanguage = updated.language;
    const QString oldTheme = m_config.theme;
    m_config = updated;
    if (m_config.theme != oldTheme) {
        applyTheme(m_config.theme);
        updateIcons();
    }
    applyFontSize(m_config.fontSize);
    saveConfig();
    if (!newLanguage.isEmpty() && newLanguage != ada::i18nLanguageCode()) {
        ada::i18nSetLanguage(newLanguage);
        m_config.language = ada::i18nLanguageCode();
        retranslateUi();
        saveConfig();
    } else {
        reloadSessions();
    }
    m_toastCenter->post(ToastLevel::Info, T("设置已保存", "Settings saved"), 3000);
}


void MainWindow::applyFontSize(int size)
{
    size = qBound(8, size, 32);
    m_config.fontSize = size;
    ada::applyAppFont(size);
    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i))) {
                if (tab->chatView())
                    tab->chatView()->relayoutAll();
            }
        }
    }
}

void MainWindow::adjustFontSize(int delta)
{
    applyFontSize(m_config.fontSize + delta);
    saveConfig();
}

void MainWindow::exportCurrentMarkdown()
{
    ChatTab *tab = currentTab();
    if (!tab) {
        m_toastCenter->post(ToastLevel::Warning, T("没有打开的会话", "No open session"), 3000);
        return;
    }
    QString suggested = tab->title().simplified();
    if (suggested.isEmpty())
        suggested = QStringLiteral("session");
    suggested.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
    const QString path = QFileDialog::getSaveFileName(
        this, T("导出为 Markdown", "Export as Markdown"),
        QDir::home().filePath(suggested + QStringLiteral(".md")),
        T("Markdown 文件 (*.md);;所有文件 (*)", "Markdown files (*.md);;All files (*)"));
    if (path.isEmpty())
        return;
    const QByteArray data = tab->conversationMarkdown().toUtf8();
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, T("导出失败", "Export failed"),
                             T("无法写入文件: ", "Cannot write file: ") + path + QStringLiteral("\n") + f.errorString());
        return;
    }
    if (f.write(data) != data.size()) {
        const QString err = f.errorString();
        f.cancelWriting();
        QMessageBox::warning(this, T("导出失败", "Export failed"),
                             T("写入文件失败: ", "Failed to write file: ") + path + QStringLiteral("\n") + err);
        return;
    }
    if (!f.commit()) {
        QMessageBox::warning(this, T("导出失败", "Export failed"),
                             T("无法写入文件: ", "Cannot write file: ") + path + QStringLiteral("\n") + f.errorString());
        return;
    }
    m_toastCenter->post(ToastLevel::Info, T("已导出会话到 ", "Session exported to ") + path, 4000);
}

void MainWindow::copyCurrentMarkdown()
{
    ChatTab *tab = currentTab();
    if (!tab)
        return;
    QApplication::clipboard()->setText(tab->conversationMarkdown());
    m_toastCenter->post(ToastLevel::Info, T("已复制会话 Markdown", "Session Markdown copied"), 3000);
}

void MainWindow::showBranchesForPath(const QString &path)
{
    if (path.isEmpty())
        return;
    BranchDialog dlg(path, this);
    dlg.exec();
}

bool MainWindow::isPinned(const QString &path) const
{
    return m_config.pinnedSessions.contains(path);
}

void MainWindow::togglePinned(const QString &path)
{
    if (m_config.pinnedSessions.contains(path))
        m_config.pinnedSessions.removeAll(path);
    else
        m_config.pinnedSessions.append(path);
    saveConfig();
    reloadSessions();
}

void MainWindow::sortSessions()
{
    std::sort(m_sessions.begin(), m_sessions.end(), [this](const SessionInfo &a, const SessionInfo &b) {
        const bool pa = isPinned(a.path);
        const bool pb = isPinned(b.path);
        if (pa != pb)
            return pa;
        if (m_config.sessionSort == QLatin1String("name")) {
            const int cmp = a.displayName().localeAwareCompare(b.displayName());
            if (cmp != 0)
                return cmp < 0;
        } else if (m_config.sessionSort == QLatin1String("opened")) {
            const int ia = m_config.recentSessionFiles.indexOf(a.path);
            const int ib = m_config.recentSessionFiles.indexOf(b.path);
            if (ia >= 0 || ib >= 0) {
                if (ia < 0)
                    return false;
                if (ib < 0)
                    return true;
                if (ia != ib)
                    return ia < ib;
            }
        }
        if (a.mtimeMs != b.mtimeMs)
            return a.mtimeMs > b.mtimeMs;
        return a.path < b.path;
    });
}

void MainWindow::updateRecentSession(const QString &path)
{
    if (path.isEmpty())
        return;
    m_config.recentSessionFiles.removeAll(path);
    m_config.recentSessionFiles.prepend(path);
    while (m_config.recentSessionFiles.size() > 10)
        m_config.recentSessionFiles.removeLast();
    saveConfig();
}

void MainWindow::scheduleSaveConfig()
{
    if (m_saveTimer)
        m_saveTimer->start();
    else
        saveConfig();
}

void MainWindow::saveConfig()
{
    m_config.windowWidth = width();
    m_config.windowHeight = height();
    if (m_splitter) {
        const QList<int> sizes = m_splitter->sizes();
        if (sizes.size() == 2)
            m_config.splitterSizes = QStringLiteral("%1,%2").arg(sizes.at(0)).arg(sizes.at(1));
    }
    ChatTab *tab = currentTab();
    if (tab && !tab->sessionPath().isEmpty())
        m_config.lastSessionFile = tab->sessionPath();
    m_config.save();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveConfig();
    for (int i = 0; i < m_tabs->count(); ++i) {
        ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i));
        if (tab)
            tab->stop();
    }
    QMainWindow::closeEvent(event);
}

} // namespace ada
