#include "attachments.h"
#include "i18n.h"

#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>

namespace ada {

bool Attachments::mimeAllowed(const QString &mime)
{
    return mime == QLatin1String("image/png") ||
           mime == QLatin1String("image/jpeg") ||
           mime == QLatin1String("image/webp") ||
           mime == QLatin1String("image/gif");
}

bool Attachments::load(const QString &path, Attachment *out, QString *errorOut)
{
    if (!out) {
        if (errorOut)
            *errorOut = T("无效的附件参数", "Invalid attachment parameter");
        return false;
    }
    if (path.trimmed().isEmpty()) {
        if (errorOut)
            *errorOut = T("无效的附件路径", "Invalid attachment path");
        return false;
    }
    QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) {
        if (errorOut)
            *errorOut = T("无法读取附件：%1", "Unable to read attachment: %1").arg(path);
        return false;
    }
    if (fi.size() <= 0 || fi.size() > kMaxBytes) {
        if (errorOut)
            *errorOut = T("图片过大（最大 5 MiB）：%1", "Image too large (max 5 MiB): %1").arg(path);
        return false;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = T("无法读取附件：%1", "Unable to read attachment: %1").arg(path);
        return false;
    }
    const QByteArray data = f.readAll();
    if (data.isEmpty() || data.size() > kMaxBytes) {
        if (errorOut)
            *errorOut = T("图片过大或为空（最大 5 MiB）：%1", "Image is too large or empty (max 5 MiB): %1").arg(path);
        return false;
    }
    QMimeDatabase db;
    QString mime = db.mimeTypeForFileNameAndData(path, data).name();
    if (!mimeAllowed(mime)) {
        if (errorOut)
            *errorOut = T("仅支持 PNG/JPEG/WebP/GIF 图片：%1", "Only PNG/JPEG/WebP/GIF images are supported: %1").arg(path);
        return false;
    }
    out->path = path;
    out->name = fi.fileName();
    out->mime = mime;
    out->bytes = data.size();
    out->base64 = data.toBase64();
    return true;
}

} // namespace ada
