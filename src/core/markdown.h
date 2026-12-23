#pragma once

#include <QString>

namespace ada {

// Convert Markdown to Qt rich-text HTML using md4c.
QString markdownToHtml(const QString &markdown);

// Escape plain text and preserve line breaks as HTML.
QString plainTextToHtml(const QString &text);

} // namespace ada
