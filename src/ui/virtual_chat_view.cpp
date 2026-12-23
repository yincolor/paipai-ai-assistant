#include "virtual_chat_view.h"

#include "message_bubble.h"

#include <QHideEvent>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QTimer>

#include <algorithm>

namespace ada {
namespace {
const int kSideMargin = 6;
const int kTopMargin = 6;
const int kBottomMargin = 10;
const int kRowGap = 4;
const int kOverscan = 3;
}

VirtualChatView::VirtualChatView(ChatList *list, QWidget *parent)
    : QAbstractScrollArea(parent)
    , m_list(list)
{
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    viewport()->setBackgroundRole(QPalette::Base);
    viewport()->setAutoFillBackground(true);
    m_measurer = std::make_unique<MessageBubble>(nullptr);
    m_measurer->hide();
    m_prefix = QVector<qint64>(1, kTopMargin);
    m_relayoutTimer = new QTimer(this);
    m_relayoutTimer->setSingleShot(true);
    m_relayoutTimer->setInterval(120);
    connect(m_relayoutTimer, &QTimer::timeout,
            this, &VirtualChatView::recomputeAllHeights);

    if (m_list) {
        connect(m_list, &ChatList::messageAppended, this, &VirtualChatView::onMessageAppended);
        connect(m_list, &ChatList::messagesAppended, this, &VirtualChatView::onMessagesAppended);
        connect(m_list, &ChatList::aboutToPrepend, this, &VirtualChatView::onAboutToPrepend);
        connect(m_list, &ChatList::messagesPrepended, this, &VirtualChatView::onMessagesPrepended);
        connect(m_list, &ChatList::messageUpdated, this, &VirtualChatView::onMessageUpdated);
        connect(m_list, &ChatList::messageRemoved, this, &VirtualChatView::onMessageRemoved);
        connect(m_list, &ChatList::modelCleared, this, &VirtualChatView::onModelCleared);
    }
    connect(verticalScrollBar(), &QScrollBar::valueChanged,
            this, &VirtualChatView::onScrollValueChanged);
    connect(verticalScrollBar(), &QScrollBar::rangeChanged,
            this, &VirtualChatView::onScrollRangeChanged);

}

VirtualChatView::~VirtualChatView() = default;

int VirtualChatView::rowCount() const
{
    return m_list ? m_list->size() : 0;
}

int VirtualChatView::cachedRowHeight(int row) const
{
    if (row < 0 || row >= m_heights.size())
        return 0;
    return m_heights.at(row);
}

QRect VirtualChatView::rowViewportRect(int row) const
{
    MessageBubble *b = m_widgets.value(row, nullptr);
    if (!b)
        return QRect();
    return b->geometry();
}

int VirtualChatView::contentWidth() const
{
    return qMax(120, viewport()->width() - 2 * kSideMargin);
}

int VirtualChatView::cachedHeightEntries() const
{
    int n = 0;
    for (auto it = m_heightCache.constBegin(); it != m_heightCache.constEnd(); ++it)
        n += it.value().size();
    return n;
}

void VirtualChatView::invalidateHeightCache(quint64 msgId)
{
    m_heightCache.remove(msgId);
}

void VirtualChatView::markRowDirty(int row)
{
    if (row < 0)
        return;
    m_dirtyRows.insert(row);
    if (m_list) {
        if (ChatMessagePtr msg = m_list->at(row))
            invalidateHeightCache(msg->id);
    }
}

int VirtualChatView::bubbleWidthForRow(int row, int contentWidth) const
{
    Q_UNUSED(row);
    return contentWidth;
}

int VirtualChatView::bubbleXForRow(int row, int contentWidth, int bubbleWidth) const
{
    Q_UNUSED(row);
    Q_UNUSED(contentWidth);
    Q_UNUSED(bubbleWidth);
    return kSideMargin;
}

int VirtualChatView::measureRow(int row, int width)
{
    if (!m_list)
        return 0;
    ChatMessagePtr msg = m_list->at(row);
    if (!msg)
        return kRowGap;
    const int bubbleWidth = bubbleWidthForRow(row, width);
    auto &widthMap = m_heightCache[msg->id];
    auto cached = widthMap.constFind(bubbleWidth);
    if (cached != widthMap.constEnd())
        return cached.value();
    m_measurer->setMessage(msg);
    const int h = qMax(m_measurer->preferredHeightForWidth(bubbleWidth), 16) + kRowGap;
    // Keep a few recently seen widths per row; revisiting a width becomes a
    // lookup instead of a full QLabel layout pass.
    if (widthMap.size() >= 6)
        widthMap.erase(widthMap.begin());
    widthMap.insert(bubbleWidth, h);
    return h;
}

void VirtualChatView::scheduleFullRelayout()
{
    if (m_suspended) {
        m_forceFullRecompute = true;
        return;
    }
    if (!m_relayoutTimer)
        return;
    if (!m_relayoutTimer->isActive())
        m_relayoutTimer->start();
}

void VirtualChatView::recomputeAllHeights()
{
    if (m_suspended) {
        m_forceFullRecompute = true;
        return;
    }
    if (!m_list)
        return;
    m_forceFullRecompute = false;
    m_dirtyRows.clear();
    const int n = m_list->size();
    const int cw = contentWidth();
    const QScrollBar *sb = verticalScrollBar();
    int anchorRow = -1;
    int anchorOffset = 0;
    if (!m_stickBottom && n > 0 && !m_heights.isEmpty()) {
        anchorRow = rowAtY(sb->value());
        if (anchorRow >= 0 && anchorRow < m_prefix.size())
            anchorOffset = sb->value() - static_cast<int>(m_prefix.at(anchorRow));
    }
    m_lastWidth = cw;
    m_heights.resize(n);
    for (int i = 0; i < n; ++i)
        m_heights[i] = measureRow(i, cw);
    rebuildPrefix();
    updateScrollRange();
    if (m_stickBottom) {
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    } else if (anchorRow >= 0 && n > 0) {
        const int row = qBound(0, anchorRow, n - 1);
        const int value = static_cast<int>(m_prefix.at(row)) + anchorOffset;
        verticalScrollBar()->setValue(qBound(0, value,
                                             verticalScrollBar()->maximum()));
    }
    updateVisible();
}

void VirtualChatView::relayoutVisibleRows(int width)
{
    if (m_suspended || !m_list || m_heights.isEmpty())
        return;
    const int n = qMin(m_heights.size(), m_list->size());
    if (n <= 0)
        return;
    const QScrollBar *sb = verticalScrollBar();
    const int top = sb->value();
    const int vh = qMax(1, viewport()->height());
    int first = rowAtY(top);
    int last = rowAtY(top + vh);
    if (first < 0)
        first = 0;
    if (last < first)
        last = first;
    first = qMax(0, first - 1);
    last = qMin(n - 1, last + 1);
    bool changed = false;
    for (int r = first; r <= last; ++r) {
        const int h = measureRow(r, width);
        if (h != m_heights[r]) {
            m_heights[r] = h;
            changed = true;
        }
    }
    if (changed) {
        rebuildPrefix();
        updateScrollRange();
        if (m_stickBottom)
            verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    }
}

void VirtualChatView::rebuildPrefix()
{
    const int n = m_heights.size();
    m_prefix.resize(n + 1);
    if (n == 0) {
        m_prefix[0] = kTopMargin;
        return;
    }
    m_prefix[0] = kTopMargin;
    for (int i = 0; i < n; ++i)
        m_prefix[i + 1] = m_prefix[i] + m_heights[i];
}

qint64 VirtualChatView::totalHeight() const
{
    if (m_prefix.isEmpty())
        return kTopMargin;
    return m_prefix.last() + kBottomMargin;
}

int VirtualChatView::rowAtY(qint64 y) const
{
    const int n = m_heights.size();
    if (n == 0)
        return -1;
    if (y < m_prefix[0])
        return 0;
    if (y >= m_prefix[n])
        return n - 1;
    auto it = std::upper_bound(m_prefix.begin(), m_prefix.end(), y);
    int idx = static_cast<int>(it - m_prefix.begin()) - 1;
    if (idx < 0)
        idx = 0;
    if (idx >= n)
        idx = n - 1;
    return idx;
}

void VirtualChatView::updateScrollRange()
{
    const int page = qMax(1, viewport()->height());
    const qint64 total = totalHeight();
    const int maxVal = static_cast<int>(qMax<qint64>(0, total - page));
    QScrollBar *sb = verticalScrollBar();
    m_inUpdate = true;
    sb->setPageStep(page);
    sb->setSingleStep(48);
    sb->setRange(0, maxVal);
    m_inUpdate = false;
}

void VirtualChatView::clearWidgets()
{
    for (auto it = m_widgets.begin(); it != m_widgets.end(); ++it) {
        if (it.value()) {
            it.value()->hide();
            it.value()->deleteLater();
        }
    }
    m_widgets.clear();
}

void VirtualChatView::onModelCleared()
{
    if (m_relayoutTimer)
        m_relayoutTimer->stop();
    clearWidgets();
    m_heights.clear();
    m_heightCache.clear();
    m_dirtyRows.clear();
    m_forceFullRecompute = false;
    m_prefix = QVector<qint64>(1, kTopMargin);
    m_lastWidth = contentWidth();
    updateScrollRange();
    verticalScrollBar()->setValue(0);
    m_stickBottom = true;
    updateVisible();
}

void VirtualChatView::onMessageAppended(int row)
{
    if (!m_list || row < 0)
        return;
    if (m_suspended) {
        markRowDirty(row);
        return;
    }
    const int n = m_list->size();
    if (m_heights.size() < n) {
        const int old = m_heights.size();
        m_heights.resize(n);
        for (int i = old; i < n; ++i)
            m_heights[i] = measureRow(i, contentWidth());
    } else {
        m_heights[row] = measureRow(row, contentWidth());
    }
    rebuildPrefix();
    const bool wasStick = m_stickBottom;
    updateScrollRange();
    if (wasStick || m_stickBottom) {
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        updateVisible();
    } else {
        updateVisible();
    }
}

void VirtualChatView::onMessagesAppended(int firstRow, int count)
{
    if (!m_list || count <= 0)
        return;
    if (m_suspended) {
        for (int r = qMax(0, firstRow); r < firstRow + count; ++r)
            markRowDirty(r);
        return;
    }
    const int n = m_list->size();
    const int cw = contentWidth();
    if (m_heights.size() < n) {
        const int old = m_heights.size();
        m_heights.resize(n);
        for (int i = old; i < n; ++i)
            m_heights[i] = measureRow(i, cw);
    } else {
        const int end = qMin(n, firstRow + count);
        for (int i = qMax(0, firstRow); i < end; ++i)
            m_heights[i] = measureRow(i, cw);
    }
    rebuildPrefix();
    updateScrollRange();
    if (m_stickBottom || verticalScrollBar()->value() >= verticalScrollBar()->maximum())
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    updateVisible();
}

void VirtualChatView::onAboutToPrepend(int count)
{
    (void)count;
    if (m_suspended) {
        m_forceFullRecompute = true;
        return;
    }
    m_prepending = true;
    m_prependAnchor = verticalScrollBar()->value();
    m_prependOldTotal = totalHeight();
}

void VirtualChatView::onMessagesPrepended(int count)
{
    if (!m_list)
        return;
    if (m_suspended) {
        m_forceFullRecompute = true;
        m_dirtyRows.clear();
        return;
    }
    const int n = m_list->size();
    QVector<int> newHeights;
    newHeights.reserve(n);
    for (int i = 0; i < count && i < n; ++i)
        newHeights.push_back(measureRow(i, contentWidth()));
    for (int i = 0; i < m_heights.size(); ++i)
        newHeights.push_back(m_heights.at(i));
    while (newHeights.size() < n)
        newHeights.push_back(measureRow(newHeights.size(), contentWidth()));
    m_heights = newHeights;
    rebuildPrefix();
    const qint64 delta = totalHeight() - m_prependOldTotal;
    updateScrollRange();
    if (!m_stickBottom) {
        verticalScrollBar()->setValue(qMax<int>(0, m_prependAnchor + static_cast<int>(delta)));
    }
    updateVisible();
    m_prepending = false;
}

void VirtualChatView::onMessageUpdated(int row)
{
    if (!m_list || row < 0)
        return;
    if (m_suspended) {
        markRowDirty(row);
        return;
    }
    if (row >= m_heights.size())
        return;
    if (ChatMessagePtr msg = m_list->at(row))
        invalidateHeightCache(msg->id);
    m_heights[row] = measureRow(row, contentWidth());
    rebuildPrefix();
    updateScrollRange();
    if (m_stickBottom)
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    updateVisible();
}

void VirtualChatView::onMessageRemoved(int row)
{
    if (m_suspended) {
        m_forceFullRecompute = true;
        m_dirtyRows.clear();
        return;
    }
    if (row < 0 || row >= m_heights.size())
        return;
    // Drop visible widgets; row indices shift, so clear and re-create lazily.
    clearWidgets();
    m_heights.remove(row);
    const int n = m_list ? m_list->size() : 0;
    if (m_heights.size() != n) {
        m_heights.resize(n);
        for (int i = qMax(0, row); i < n; ++i)
            m_heights[i] = measureRow(i, contentWidth());
    }
    rebuildPrefix();
    updateScrollRange();
    if (m_stickBottom)
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    updateVisible();
}

void VirtualChatView::updateHeightForRow(int row)
{
    if (m_suspended) {
        markRowDirty(row);
        return;
    }
    if (!m_list || row < 0 || row >= m_heights.size())
        return;
    if (ChatMessagePtr msg = m_list->at(row))
        invalidateHeightCache(msg->id);
    const int h = measureRow(row, contentWidth());
    if (h == m_heights[row])
        return;
    m_heights[row] = h;
    rebuildPrefix();
    updateScrollRange();
    if (m_stickBottom)
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    updateVisible();
}

void VirtualChatView::onScrollRangeChanged(int min, int max)
{
    (void)min;
    if (m_suspended)
        return;
    const QScrollBar *sb = verticalScrollBar();
    if (m_stickBottom && !m_inUpdate) {
        const int target = max;
        if (sb->value() != target)
            verticalScrollBar()->setValue(target);
    }
}

void VirtualChatView::onScrollValueChanged(int value)
{
    if (m_inUpdate || m_suspended)
        return;
    const QScrollBar *sb = verticalScrollBar();
    if (value >= sb->maximum() - 2)
        m_stickBottom = true;
    else if (value < sb->maximum() - 2)
        m_stickBottom = false;
    if (value <= 80 && !m_prepending)
        emit loadOlderRequested();
    updateVisible();
}

void VirtualChatView::updateVisible()
{
    if (m_suspended)
        return;
    if (!m_list) {
        clearWidgets();
        return;
    }
    const int n = m_heights.size();
    if (n == 0) {
        clearWidgets();
        return;
    }
    const int cw = contentWidth();
    if (cw != m_lastWidth) {
        m_lastWidth = cw;
        relayoutVisibleRows(cw);
        scheduleFullRelayout();
    }

    const int top = verticalScrollBar()->value();
    const int vh = qMax(1, viewport()->height());
    int first = rowAtY(top);
    int last = rowAtY(top + vh);
    if (first < 0)
        first = 0;
    if (last < first)
        last = first;
    first = qMax(0, first - kOverscan);
    last = qMin(static_cast<int>(m_heights.size()) - 1, last + kOverscan);

    QSet<int> wanted;
    for (int r = first; r <= last; ++r)
        wanted.insert(r);
    for (auto it = m_widgets.begin(); it != m_widgets.end();) {
        if (!wanted.contains(it.key())) {
            if (it.value()) {
                it.value()->hide();
                it.value()->deleteLater();
            }
            it = m_widgets.erase(it);
        } else {
            ++it;
        }
    }

    for (int r = first; r <= last; ++r) {
        ChatMessagePtr msg = m_list->at(r);
        if (!msg)
            continue;
        MessageBubble *bubble = m_widgets.value(r, nullptr);
        if (!bubble) {
            bubble = new MessageBubble(viewport());
            bubble->hide();
            m_widgets.insert(r, bubble);
            connect(bubble, &MessageBubble::heightChanged, this, [this, msg]() {
                if (!m_list)
                    return;
                const int row = m_list->indexOf(msg);
                if (row >= 0)
                    updateHeightForRow(row);
            });
            connect(bubble, &MessageBubble::exportSessionRequested,
                    this, &VirtualChatView::exportSessionRequested);
            connect(bubble, &MessageBubble::copySessionMarkdownRequested,
                    this, &VirtualChatView::copySessionMarkdownRequested);
        }
        bubble->setMessage(msg);
        const int h = m_heights.at(r);
        const int bw = bubbleWidthForRow(r, cw);
        bubble->setFixedWidth(bw);
        bubble->resize(bw, qMax(1, h - kRowGap));
        bubble->move(bubbleXForRow(r, cw, bw), static_cast<int>(m_prefix.at(r) - top));
        bubble->show();
    }
    viewport()->update();
}

void VirtualChatView::retranslateAll()
{
    for (auto it = m_widgets.begin(); it != m_widgets.end(); ++it) {
        if (it.value() && it.value()->isVisible())
            it.value()->retranslate();
    }
    if (m_measurer)
        m_measurer->retranslate();
}

void VirtualChatView::relayoutAll()
{
    if (m_relayoutTimer)
        m_relayoutTimer->stop();
    m_heightCache.clear();
    if (m_suspended) {
        m_forceFullRecompute = true;
        m_dirtyRows.clear();
        return;
    }
    recomputeAllHeights();
}

void VirtualChatView::scrollToRow(int row)
{
    if (m_suspended)
        return;
    if (!m_list || row < 0 || row >= m_heights.size() || row + 1 >= m_prefix.size())
        return;
    const int target = static_cast<int>(m_prefix.at(row)) - 16;
    verticalScrollBar()->setValue(qBound(0, target, verticalScrollBar()->maximum()));
    updateVisible();
}

void VirtualChatView::scrollToBottom()
{
    m_stickBottom = true;
    if (m_suspended)
        return;
    updateScrollRange();
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    updateVisible();
    QTimer::singleShot(0, this, [this]() {
        if (!m_stickBottom)
            return;
        updateScrollRange();
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        updateVisible();
    });
    QTimer::singleShot(50, this, [this]() {
        if (!m_stickBottom)
            return;
        updateScrollRange();
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        updateVisible();
    });
}

void VirtualChatView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    if (m_suspended) {
        const int cw = contentWidth();
        if (cw != m_lastWidth) {
            m_forceFullRecompute = true;
            m_dirtyRows.clear();
        }
        return;
    }
    const int cw = contentWidth();
    if (cw != m_lastWidth) {
        m_lastWidth = cw;
        // Interactive resize: only re-measure the rows currently on screen so
        // dragging stays responsive. Off-screen heights are corrected once the
        // resize settles (debounced below).
        relayoutVisibleRows(cw);
        scheduleFullRelayout();
    }
    updateScrollRange();
    if (m_stickBottom)
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    updateVisible();
}

void VirtualChatView::showEvent(QShowEvent *event)
{
    QAbstractScrollArea::showEvent(event);
    if (!isVisible())
        return;
    if (m_suspended) {
        m_suspended = false;
        const int cw = contentWidth();
        if (m_forceFullRecompute || m_lastWidth != cw) {
            recomputeAllHeights();
        } else {
            const int n = m_list ? m_list->size() : 0;
            if (m_heights.size() != n)
                m_heights.resize(n);
            const int w = contentWidth();
            bool changed = false;
            for (int r : m_dirtyRows) {
                if (r >= 0 && r < n) {
                    m_heights[r] = measureRow(r, w);
                    changed = true;
                }
            }
            m_dirtyRows.clear();
            for (int r = 0; r < n; ++r) {
                if (m_heights.at(r) <= 0) {
                    m_heights[r] = measureRow(r, w);
                    changed = true;
                }
            }
            if (changed) {
                rebuildPrefix();
            }
            updateScrollRange();
            if (m_stickBottom)
                verticalScrollBar()->setValue(verticalScrollBar()->maximum());
            updateVisible();
        }
    } else if (m_stickBottom) {
        scrollToBottom();
    } else {
        updateVisible();
    }
}

void VirtualChatView::hideEvent(QHideEvent *event)
{
    QAbstractScrollArea::hideEvent(event);
    m_suspended = true;
    if (m_relayoutTimer && m_relayoutTimer->isActive()) {
        m_relayoutTimer->stop();
        m_forceFullRecompute = true;
        m_dirtyRows.clear();
    }
    clearWidgets();
}

} // namespace ada
