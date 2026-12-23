#include "response_format.h"

#include <QStringDecoder>
#include <algorithm>

namespace mr::ui::detail {

QString wrapLongLines(const QString& text) {
    QString out;
    out.reserve(text.size() + text.size() / kMaxLineChars + 1);
    qsizetype pos = 0;
    while (pos < text.size()) {
        const qsizetype eol = text.indexOf('\n', pos);
        const qsizetype end = eol < 0 ? text.size() : eol + 1;
        while (end - pos > kMaxLineChars) {
            out.append(QStringView(text).mid(pos, kMaxLineChars));
            out.append('\n');
            pos += kMaxLineChars;
        }
        out.append(QStringView(text).mid(pos, end - pos));
        pos = end;
    }
    return out;
}

QString formatSize(std::size_t bytes) {
    constexpr double kKb = 1024.0;
    const auto size = static_cast<double>(bytes);
    if (size < kKb) {
        return QString::number(bytes) + " B";
    }
    if (size < kKb * kKb) {
        return QString::number(size / kKb, 'f', 1) + " KB";
    }
    return QString::number(size / (kKb * kKb), 'f', 1) + " MB";
}

QString formatMillis(long long microseconds) {
    return QString::number(static_cast<double>(microseconds) / 1000.0, 'f', 1) + " ms";
}

bool looksBinary(const std::string& body) {
    const auto length = static_cast<qsizetype>(std::min(body.size(), kHexBytes));
    const QByteArray head = QByteArray::fromRawData(body.data(), length);
    if (head.contains('\0')) {
        return true;
    }
    // A stateful decoder does not flag a character that the cut at `kHexBytes` left unfinished.
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString decoded = decoder.decode(head);
    return decoder.hasError();
}

QString headerValue(const core::Response& response, const char* name) {
    const auto it = std::ranges::find_if(response.headers, [name](const core::Header& header) {
        return QString::fromStdString(header.name)
                   .compare(QLatin1String(name), Qt::CaseInsensitive) == 0;
    });
    return it == response.headers.end() ? QString() : QString::fromStdString(it->value).trimmed();
}

QString hexDump(const std::string& body) {
    constexpr std::size_t kPerLine = 16;
    const std::size_t count = std::min(body.size(), kHexBytes);
    QString out;
    out.reserve(static_cast<qsizetype>(count / kPerLine + 1) * 78);
    for (std::size_t offset = 0; offset < count; offset += kPerLine) {
        const std::size_t end = std::min(offset + kPerLine, count);
        QString hex;
        QString ascii;
        for (std::size_t i = offset; i < end; ++i) {
            const auto byte = static_cast<unsigned char>(body[i]);
            hex += QString("%1 ").arg(byte, 2, 16, QLatin1Char('0'));
            ascii += (byte >= 0x20 && byte < 0x7f) ? QChar(byte) : QChar('.');
        }
        out += QString("%1  %2 %3\n")
                   .arg(offset, 8, 16, QLatin1Char('0'))
                   .arg(hex, -static_cast<int>(kPerLine) * 3)
                   .arg(ascii);
    }
    return out;
}

QString statusColour(int status) {
    if (status >= 200 && status < 300) {
        return "#008000";
    }
    if (status >= 300 && status < 400) {
        return "#000080";
    }
    if (status >= 400) {
        return "#c00000";
    }
    return "#000000";
}

} // namespace mr::ui::detail
