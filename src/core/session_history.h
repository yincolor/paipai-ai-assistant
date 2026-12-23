#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QFile>
#include <QString>
#include <QVector>

#include <memory>

namespace ada {

enum class HistoryKind { User, Assistant, Tool };
enum class ToolPhase { Run, Result, ResultError };

struct HistoryItem {
    HistoryKind kind = HistoryKind::Assistant;
    QString text;
    QString thinking;
    ToolPhase toolPhase = ToolPhase::Run;
    QString toolTitle;
    QString toolBody;
};

class HistoryCursor {
public:
    explicit HistoryCursor(const QString &path);
    ~HistoryCursor();

    bool isValid() const { return m_valid; }
    bool atEof() const;
    QVector<std::shared_ptr<HistoryItem>> load(int maxItems);

private:
    bool readPrevLine(QByteArray *out);
    void processEntryLine(const QJsonObject &root,
                          QVector<std::shared_ptr<HistoryItem>> &revItems);
    void appendMessageItems(const QJsonObject &msg,
                            QVector<std::shared_ptr<HistoryItem>> &items);

    QString m_path;
    QFile m_file;
    qint64 m_pos = 0;
    bool m_valid = false;
    bool m_initialized = false;
    bool m_eof = false;
    QString m_expectedId;
};

} // namespace ada
