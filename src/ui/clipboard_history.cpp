#include "clipboard_history.h"
#include "core/i18n.h"

#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QTextStream>

namespace ada {
namespace {
const int kMaxEntries = 20;
const int kMaxEntryBytes = 64 * 1024;
}

ClipboardHistory::ClipboardHistory(QObject *parent)
    : QObject(parent)
{
    load();
    m_clipboard = QGuiApplication::clipboard();
    if (m_clipboard) {
        connect(m_clipboard, &QClipboard::dataChanged,
                this, &ClipboardHistory::onClipboardChanged);
        const QString current = m_clipboard->text().trimmed();
        if (!current.isEmpty())
            pushText(current);
    }
}

QString ClipboardHistory::storagePath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    return QDir(base).filePath(QStringLiteral("paipai-ai-assistant/clipboard_history.txt"));
}

void ClipboardHistory::load()
{
    QFile f(storagePath());
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return;
    QTextStream in(&f);
    while (!in.atEnd() && m_entries.size() < kMaxEntries) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QByteArray decoded = QByteArray::fromBase64(line.toLatin1());
        if (decoded.isEmpty() || decoded.size() > kMaxEntryBytes)
            continue;
        const QString text = QString::fromUtf8(decoded);
        if (!text.isEmpty() && !m_entries.contains(text))
            m_entries.push_back(text);
    }
}

void ClipboardHistory::save() const
{
    const QString path = storagePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return;
    QTextStream out(&f);
    for (const QString &entry : m_entries) {
        const QByteArray bytes = entry.toUtf8();
        out << QString::fromLatin1(bytes.toBase64()) << '\n';
    }
}

void ClipboardHistory::pushText(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty() || trimmed.toUtf8().size() > kMaxEntryBytes)
        return;
    if (!m_entries.isEmpty() && m_entries.first() == trimmed)
        return;
    m_entries.removeAll(trimmed);
    m_entries.prepend(trimmed);
    while (m_entries.size() > kMaxEntries)
        m_entries.removeLast();
    save();
    emit changed();
}

void ClipboardHistory::clear()
{
    if (m_entries.isEmpty())
        return;
    m_entries.clear();
    save();
    emit changed();
}

void ClipboardHistory::onClipboardChanged()
{
    if (m_updating || !m_clipboard)
        return;
    m_updating = true;
    const QString text = m_clipboard->text().trimmed();
    if (!text.isEmpty())
        pushText(text);
    m_updating = false;
}

QString ClipboardHistory::previewOf(const QString &text)
{
    QString firstLine = text.section(QLatin1Char('\n'), 0, 0);
    firstLine.replace(QLatin1Char('\t'), QLatin1Char(' '));
    firstLine.replace(QLatin1Char('\r'), QLatin1Char(' '));
    QString out = firstLine.simplified();
    if (out.size() > 70)
        out = out.left(70) + QStringLiteral("…");
    const int lines = text.count(QLatin1Char('\n')) + 1;
    if (lines > 1)
        out += T(" …（%1 行）", " … (%1 lines)").arg(lines);
    return out;
}

} // namespace ada
