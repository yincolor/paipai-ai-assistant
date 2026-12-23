#pragma once

#include "core/chat_model.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QTimer>
#include <QVector>

namespace ada {

class MessageBubble;

class VirtualChatView : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit VirtualChatView(ChatList *list, QWidget *parent = nullptr);
    ~VirtualChatView() override;

    ChatList *list() const { return m_list; }
    void scrollToBottom();
    bool isStickBottom() const { return m_stickBottom; }
    int visibleBubbleCount() const { return m_widgets.size(); }
    int rowCount() const;
    int cachedRowHeight(int row) const;
    QRect rowViewportRect(int row) const;

signals:
    void loadOlderRequested();

protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private slots:
    void onMessageAppended(int row);
    void onAboutToPrepend(int count);
    void onMessagesPrepended(int count);
    void onMessageUpdated(int row);
    void onMessageRemoved(int row);
    void onModelCleared();
    void onScrollValueChanged(int value);
    void onScrollRangeChanged(int min, int max);

private:
    int contentWidth() const;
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

    ChatList *m_list = nullptr;
    MessageBubble *m_measurer = nullptr;
    QTimer *m_relayoutTimer = nullptr;
    QVector<int> m_heights;
    QVector<qint64> m_prefix;
    QHash<int, MessageBubble *> m_widgets;
    bool m_stickBottom = true;
    bool m_prepending = false;
    qint64 m_prependOldTotal = 0;
    int m_prependAnchor = 0;
    int m_lastWidth = -1;
    bool m_inUpdate = false;
};

} // namespace ada
