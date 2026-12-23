#include "main_window.h"

#include "chat_tab.h"
#include "plugin_dialog.h"
#include "core/session_store.h"

#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTabBar>
#include <QTimer>
#include <QUrl>
#include <QToolButton>
#include <QVBoxLayout>

namespace ada {

MainWindow::MainWindow(const AppConfig &config, QWidget *parent)
    : QMainWindow(parent)
    , m_config(config)
{
    setWindowTitle(QStringLiteral("派派AI助手"));
    resize(m_config.windowWidth, m_config.windowHeight);
    buildUi();
    reloadSessions();
}

MainWindow::~MainWindow()
{
}

void MainWindow::buildUi()
{
    auto *splitter = new QSplitter(this);
    auto *sidebar = new QWidget(splitter);
    auto *sideLayout = new QVBoxLayout(sidebar);
    sideLayout->setContentsMargins(4, 4, 4, 4);
    sideLayout->setSpacing(4);

    m_search = new QLineEdit(sidebar);
    m_search->setPlaceholderText(QStringLiteral("搜索会话…"));
    sideLayout->addWidget(m_search);

    auto *btnRow = new QHBoxLayout();
    auto *newBtn = new QPushButton(QStringLiteral("新建"), sidebar);
    auto *refreshBtn = new QPushButton(QStringLiteral("刷新"), sidebar);
    btnRow->addWidget(newBtn);
    btnRow->addWidget(refreshBtn);
    sideLayout->addLayout(btnRow);

    m_list = new QListWidget(sidebar);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    sideLayout->addWidget(m_list, 1);

    auto *pluginBtn = new QPushButton(QStringLiteral("插件 / 扩展"), sidebar);
    sideLayout->addWidget(pluginBtn);

    m_tabs = new QTabWidget(splitter);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(false);
    m_tabs->setDocumentMode(false);

    m_placeholder = new QLabel(QStringLiteral("选择或新建一个会话"), m_tabs);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_tabs->addTab(m_placeholder, QStringLiteral("会话"));
    m_tabs->setTabsClosable(false);
    m_tabs->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);

    splitter->addWidget(sidebar);
    splitter->addWidget(m_tabs);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({240, 900});
    setCentralWidget(splitter);
    statusBar()->showMessage(QStringLiteral("就绪"), 2000);

    connect(m_search, &QLineEdit::textChanged, this, &MainWindow::onSearchChanged);
    connect(newBtn, &QPushButton::clicked, this, &MainWindow::onNewSession);
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::onRefreshSessions);
    connect(pluginBtn, &QPushButton::clicked, this, [this]() {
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
                statusBar()->showMessage(restarted
                    ? QStringLiteral("插件配置已更新，已重启空闲会话以加载扩展")
                    : QStringLiteral("插件配置已更新，请在空闲时重启会话以加载扩展"), 5000);
            });
        }
        m_pluginDialog->show();
        m_pluginDialog->raise();
        m_pluginDialog->activateWindow();
    });
    connect(m_list, &QListWidget::customContextMenuRequested,
            this, &MainWindow::onSessionContextMenu);
    m_list->viewport()->installEventFilter(this);
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        onSessionItemClicked();
    });
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::onCloseTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
}

void MainWindow::reloadSessions()
{
    const QString selected = selectedSessionPath();
    m_sessions = SessionStore::scan(m_config.effectiveSessionDir());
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
}

void MainWindow::applyFilter()
{
    const QString q = m_search ? m_search->text() : QString();
    m_list->clear();
    for (const SessionInfo &info : m_sessions) {
        if (!info.matches(q))
            continue;
        auto *item = new QListWidgetItem(info.displayName(), m_list);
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

ChatTab *MainWindow::openSession(const QString &path)
{
    if (path.isEmpty())
        return nullptr;
    if (ChatTab *existing = findTabByPath(path)) {
        m_tabs->setCurrentWidget(existing);
        existing->focusComposer();
        return existing;
    }
    AppConfig cfg = m_config;
    SessionInfo info;
    if (SessionStore::parseFile(path, &info) && !info.cwd.isEmpty() && QDir(info.cwd).exists())
        cfg.cwd = info.cwd;
    auto *tab = new ChatTab(cfg, path, m_tabs);
    addTab(tab);
    return tab;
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
    connect(tab, &ChatTab::titleChanged, this, [this, tab](const QString &title) {
        const int i = m_tabs->indexOf(tab);
        if (i >= 0)
            m_tabs->setTabText(i, title);
        if (m_tabs->count() == 1)
            setWindowTitle(QStringLiteral("派派AI助手 - ") + title);
    });
    connect(tab, &ChatTab::sessionPathChanged, this, [this](const QString &) {
        QTimer::singleShot(300, this, &MainWindow::reloadSessions);
        saveConfig();
    });
    connect(tab, &ChatTab::notifyMessage, this, [this](const QString &msg, const QString &) {
        statusBar()->showMessage(msg, 5000);
    });
    connect(tab, &ChatTab::sessionRenamed, this, [this](const QString &, const QString &) {
        QTimer::singleShot(300, this, &MainWindow::reloadSessions);
    });
    tab->start();
    tab->focusComposer();
}

void MainWindow::onNewSession()
{
    auto *tab = new ChatTab(m_config, QString(), m_tabs);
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
        const auto ans = QMessageBox::question(this, QStringLiteral("关闭标签页"),
                                               QStringLiteral("当前会话正在运行，仍要关闭吗？"),
                                               QMessageBox::Yes | QMessageBox::No,
                                               QMessageBox::No);
        if (ans != QMessageBox::Yes)
            return;
    }
    tab->stop();
    m_tabs->removeTab(index);
    tab->deleteLater();
    if (m_tabs->count() == 0) {
        m_placeholder = new QLabel(QStringLiteral("选择或新建一个会话"), m_tabs);
        m_placeholder->setAlignment(Qt::AlignCenter);
        m_tabs->addTab(m_placeholder, QStringLiteral("会话"));
        m_tabs->setTabsClosable(false);
        m_tabs->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);
        setWindowTitle(QStringLiteral("派派AI助手"));
    }
    saveConfig();
}

void MainWindow::onCurrentTabChanged(int index)
{
    Q_UNUSED(index);
    saveConfig();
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
    QMenu menu(this);
    QAction *openDirAct = menu.addAction(QStringLiteral("打开所在目录"));
    menu.addSeparator();
    QAction *renameAct = menu.addAction(QStringLiteral("重命名会话"));
    QAction *deleteAct = menu.addAction(QStringLiteral("删除会话"));
    QAction *chosen = menu.exec(m_list->viewport()->mapToGlobal(pos));
    if (chosen == openDirAct)
        openSessionDir(path);
    else if (chosen == renameAct)
        renameSession(path);
    else if (chosen == deleteAct)
        deleteSession(path);
}

void MainWindow::openSessionDir(const QString &path)
{
    SessionInfo info;
    QString dirPath;
    if (SessionStore::parseFile(path, &info) && !info.cwd.isEmpty())
        dirPath = info.cwd;
    if (dirPath.isEmpty() || !QDir(dirPath).exists())
        dirPath = QFileInfo(path).absolutePath();
    QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath));
}

void MainWindow::renameSession(const QString &path)
{
    ChatTab *tab = findTabByPath(path);
    if (tab && tab->isAgentRunning()) {
        QMessageBox::information(this, QStringLiteral("重命名会话"), QStringLiteral("当前正在运行，请先停止"));
        return;
    }
    SessionInfo info;
    SessionStore::parseFile(path, &info);
    bool ok = false;
    const QString current = info.name.isEmpty() ? info.displayName() : info.name;
    const QString name = QInputDialog::getText(this, QStringLiteral("重命名会话"),
                                               QStringLiteral("会话名称（留空则清除名称）"),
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
    QTimer::singleShot(200, tab, [tab, trimmed]() { tab->renameSession(trimmed); });
}

void MainWindow::deleteSession(const QString &path)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        ChatTab *tab = qobject_cast<ChatTab *>(m_tabs->widget(i));
        if (tab && tab->sessionPath() == path && tab->isAgentRunning()) {
            QMessageBox::information(this, QStringLiteral("删除会话"), QStringLiteral("当前会话正在运行，请先停止"));
            return;
        }
    }
    const auto ans = QMessageBox::question(this, QStringLiteral("删除会话"),
                                           QStringLiteral("确定删除该会话文件吗？\n") + path,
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
        m_placeholder = new QLabel(QStringLiteral("选择或新建一个会话"), m_tabs);
        m_placeholder->setAlignment(Qt::AlignCenter);
        m_tabs->addTab(m_placeholder, QStringLiteral("会话"));
        m_tabs->setTabsClosable(false);
        m_tabs->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);
        setWindowTitle(QStringLiteral("派派AI助手"));
    }
    SessionInfo info;
    info.path = path;
    if (!SessionStore::remove(info))
        QMessageBox::warning(this, QStringLiteral("删除会话"), QStringLiteral("删除失败"));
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

void MainWindow::saveConfig()
{
    m_config.windowWidth = width();
    m_config.windowHeight = height();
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
