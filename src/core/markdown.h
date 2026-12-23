#pragma once

#include <QString>
#include <QVector>

namespace ada {

// Convert Markdown to Qt rich-text HTML using md4c.
QString markdownToHtml(const QString &markdown);

// Escape plain text and preserve line breaks as HTML.
QString plainTextToHtml(const QString &text);

// Incremental top-level block Markdown renderer. Unchanged top-level blocks
// keep their cached HTML while streaming; only the changed tail block(s) are
// passed through md4c again. This is what makes long streaming responses cheap
// instead of re-parsing the whole document on every update.
class IncrementalMarkdown {
public:
    QString update(const QString &markdown);
    void reset();

    int blockCount() const { return m_blocks.size(); }
    int lastParsedBlockCount() const { return m_lastParsed; }
    int lastReusedBlockCount() const { return m_lastReused; }

private:
    struct Block {
        QString source;
        QString html;
    };
    QVector<Block> m_blocks;
    int m_lastParsed = 0;
    int m_lastReused = 0;
};

} // namespace ada
