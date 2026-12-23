#pragma once

#include "core/chat_model.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QSet>
#include <QTimer>
#include <QVector>

#include <memory>

namespace ada {

class MessageBubble;

class VirtualChatView : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit VirtualChatView(ChatList *list, QWidget *parent = nullptr);
    ~VirtualChatView() override;

    ChatList *list() const { return m_list; }
    void scrollToBottom();
    void scrollToRow(int row);
    bool isStickBottom() const { return m_stickBottom; }
    int visibleBubbleCount() const { return m_widgets.size(); }
    int rowCount() const;
    int cachedRowHeight(int row) const;
    int cachedHeightEntries() const;
    QRect rowViewportRect(int row) const;
    void retranslateAll();
    void relayoutAll();

signals:
    void loadOlderRequested();
    void exportSessionRequested();
    void copySessionMarkdownRequested();

protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private slots:
    void onMessageAppended(int row);
    void onMessagesAppended(int firstRow, int count);
    void onAboutToPrepend(int count);
    void onMessagesPrepended(int count);
    void onMessageUpdated(int row);
    void onMessageRemoved(int row);
    void onModelCleared();
    void onScrollValueChanged(int value);
    void onScrollRangeChanged(int min, int max);

private:
    int contentWidth() const;
    int bubbleWidthForRow(int row, int contentWidth) const;
    int bubbleXForRow(int row, int contentWidth, int bubbleWidth) const;
    int measureRow(int row, int width);
    void rebuildPrefix();
    void recomputeAllHeights();
    void relayoutVisibleRows(int width);
    void scheduleFullRelayout();
    qint64 totalHeight() const;
    int rowAtY(qint64 y) const;
    void updateScrollRange();
    void updateVisible();
    void clearWidgets();
    void updateHeightForRow(int row);
    void invalidateHeightCache(quint64 msgId);
    void markRowDirty(int row);

    ChatList *m_list = nullptr;
    std::unique_ptr<MessageBubble> m_measurer;
    QTimer *m_relayoutTimer = nullptr;
    QVector<int> m_heights;
    QVector<qint64> m_prefix;
    QHash<quint64, QHash<int, int>> m_heightCache;
    QHash<int, MessageBubble *> m_widgets;
    bool m_stickBottom = true;
    bool m_prepending = false;
    qint64 m_prependOldTotal = 0;
    int m_prependAnchor = 0;
    int m_lastWidth = -1;
    bool m_inUpdate = false;
    bool m_suspended = true;
    bool m_forceFullRecompute = true;
    QSet<int> m_dirtyRows;
};

} // namespace ada
