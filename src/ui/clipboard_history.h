#pragma once

#include <QObject>
#include <QStringList>

class QClipboard;

namespace ada {

// Keeps a small persisted history of text clipboard entries for the paste menu.
class ClipboardHistory : public QObject {
    Q_OBJECT
public:
    explicit ClipboardHistory(QObject *parent = nullptr);

    QStringList entries() const { return m_entries; }
    bool isEmpty() const { return m_entries.isEmpty(); }
    void pushText(const QString &text);
    void clear();

    static QString previewOf(const QString &text);

signals:
    void changed();

private slots:
    void onClipboardChanged();

private:
    void load();
    void save() const;
    static QString storagePath();

    QClipboard *m_clipboard = nullptr;
    QStringList m_entries;
    bool m_updating = false;
};

} // namespace ada
