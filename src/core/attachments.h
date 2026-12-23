#pragma once

#include <QByteArray>
#include <QString>

namespace ada {

struct Attachment {
    QString path;
    QString name;
    QString mime;
    QByteArray base64;
    qint64 bytes = 0;
};

class Attachments {
public:
    static constexpr qint64 kMaxBytes = 5 * 1024 * 1024;

    static bool mimeAllowed(const QString &mime);
    static bool load(const QString &path, Attachment *out, QString *errorOut = nullptr);
};

} // namespace ada
