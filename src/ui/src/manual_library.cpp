#include "manual_library.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <algorithm>
#include <utility>

namespace mr::ui::detail {

namespace {

const QString kReferencePrefix = QStringLiteral("reference/");
const QString kDocsDir = QStringLiteral("docs/");
const QString kManualDir = QStringLiteral("docs/manual/");
const QString kImagesDir = QStringLiteral("docs/manual/images/");
constexpr qsizetype kSnippetChars = 80;

/// The page's path in the repository: chapters are in `docs/manual/`, reference pages in `docs/`.
QString repositoryPath(const QString& page) {
    if (page.startsWith(kReferencePrefix)) {
        return kDocsDir + page.mid(kReferencePrefix.size());
    }
    return kManualDir + page;
}

/// `path` (relative, decoded) as written in `fromPage`, as a cleaned repository path. Empty when it
/// climbs above the repository root.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the page, then the path written in it
QString joinRepositoryPath(const QString& fromPage, const QString& path) {
    const QString dir = QFileInfo(repositoryPath(fromPage)).path();
    QString joined = QDir::cleanPath(dir + QLatin1Char('/') + path);
    if (joined == QStringLiteral("..") || joined.startsWith(QStringLiteral("../"))) {
        return {};
    }
    return joined;
}

/// The file name after `dir` when `path` is directly inside it; empty otherwise.
QString directChild(const QString& path, const QString& dir) {
    if (!path.startsWith(dir)) {
        return {};
    }
    QString rest = path.mid(dir.size());
    if (rest.isEmpty() || rest.contains(QLatin1Char('/'))) {
        return {};
    }
    return rest;
}

/// True when `url` is not a plain relative reference: a backslash (UNC or Windows path), a
/// scheme, an authority or an absolute path.
bool isNotRelative(const QUrl& url) {
    return url.path(QUrl::FullyDecoded).contains(QLatin1Char('\\')) || !url.scheme().isEmpty() ||
           !url.authority().isEmpty() || url.path().startsWith(QLatin1Char('/'));
}

/// A block's text as one line: no object replacement characters (images), no line separators.
QString renderedText(const QString& text) {
    QString out = text;
    out.remove(QChar::ObjectReplacementCharacter);
    out.replace(QChar::LineSeparator, QLatin1Char(' '));
    out.replace(QChar::ParagraphSeparator, QLatin1Char(' '));
    return out;
}

/// At most `kSnippetChars` characters of `text` around `pos`..`pos + length`, `…` where cut.
QString snippetAround(const QString& text, qsizetype pos, qsizetype length) {
    if (text.size() <= kSnippetChars) {
        return text;
    }
    const qsizetype room = kSnippetChars - 2; // Two ellipses at most.
    qsizetype start = pos - std::max<qsizetype>(0, (room - length) / 2);
    start = std::clamp<qsizetype>(start, 0, text.size() - room);
    qsizetype end = start + room;
    // Never cut inside a surrogate pair.
    if (start > 0 && text[start].isLowSurrogate()) {
        ++start;
    }
    if (end < text.size() && text[end - 1].isHighSurrogate()) {
        --end;
    }
    QString out = text.mid(start, end - start);
    if (start > 0) {
        out.prepend(QChar(0x2026));
    }
    if (end < text.size()) {
        out.append(QChar(0x2026));
    }
    return out;
}

/// `base`, or (as GitHub's slugger does) `base-N` with N bumped until the result is not in
/// `occurrences`; the result is recorded there.
QString uniqueAnchor(const QString& base, QHash<QString, int>& occurrences) {
    QString result = base;
    while (occurrences.contains(result)) {
        result = base + QLatin1Char('-') + QString::number(++occurrences[base]);
    }
    occurrences.insert(result, 0);
    return result;
}

/// The sorted `*.md` file names in `dir`.
QStringList markdownFiles(const QString& dir) {
    QStringList files = QDir(dir).entryList({QStringLiteral("*.md")}, QDir::Files);
    std::ranges::sort(files);
    return files;
}

/// True for letters, marks, digits and connector punctuation (`_`): what GitHub keeps.
bool keepsInAnchor(QChar::Category category) {
    switch (category) {
    case QChar::Letter_Uppercase:
    case QChar::Letter_Lowercase:
    case QChar::Letter_Titlecase:
    case QChar::Letter_Modifier:
    case QChar::Letter_Other:
    case QChar::Mark_NonSpacing:
    case QChar::Mark_SpacingCombining:
    case QChar::Mark_Enclosing:
    case QChar::Number_DecimalDigit:
    case QChar::Number_Letter:
    case QChar::Number_Other:
    case QChar::Punctuation_Connector:
        return true;
    default:
        return false;
    }
}

} // namespace

QString headingAnchor(const QString& text) {
    QString out;
    const QString lower = text.toLower();
    for (const char32_t codePoint : lower.toUcs4()) {
        const bool keep =
            codePoint == U' ' || codePoint == U'-' || keepsInAnchor(QChar::category(codePoint));
        if (keep) {
            out += codePoint == U' ' ? QString(QLatin1Char('-')) : QString::fromUcs4(&codePoint, 1);
        }
    }
    return out;
}

const ManualLibrary& ManualLibrary::instance() {
    static const ManualLibrary library(QStringLiteral(":/manual"));
    return library;
}

ManualLibrary::ManualLibrary(QString root) : root_(std::move(root)) {
    QStringList paths;
    QStringList chapters = markdownFiles(root_);
    const auto index = chapters.indexOf(QStringLiteral("index.md"));
    if (index > 0) {
        chapters.move(index, 0);
    }
    paths << chapters;
    for (const auto& name : markdownFiles(root_ + QStringLiteral("/reference"))) {
        paths << kReferencePrefix + name;
    }
    const QStringList images = QDir(root_ + QStringLiteral("/images")).entryList(QDir::Files);
    images_.assign(images.begin(), images.end());

    for (const auto& path : paths) {
        QFile file(root_ + QLatin1Char('/') + path);
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        ManualPage page;
        page.path = path;
        // A Windows checkout may turn the bundled files' line ends into CRLF; pages are LF.
        page.markdown =
            QString::fromUtf8(file.readAll()).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));

        QTextDocument document;
        document.setMarkdown(page.markdown, QTextDocument::MarkdownDialectGitHub);
        std::vector<Block> blocks;
        QHash<QString, int> anchorCounts;
        for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
            const QString text = renderedText(block.text());
            const int level = block.blockFormat().headingLevel();
            if (level > 0) {
                ManualHeading heading;
                heading.level = level;
                heading.text = text.trimmed();
                heading.anchor = uniqueAnchor(headingAnchor(heading.text), anchorCounts);
                if (page.title.isEmpty() && level == 1) {
                    page.title = heading.text;
                }
                page.headings.push_back(heading);
            }
            if (!text.trimmed().isEmpty()) {
                blocks.push_back({text, static_cast<int>(page.headings.size()) - 1});
            }
            QString lastHref;
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (!fragment.isValid()) {
                    continue;
                }
                const QTextCharFormat format = fragment.charFormat();
                if (format.isImageFormat()) {
                    page.images.push_back(format.toImageFormat().name());
                }
                const QString href = format.isAnchor() ? format.anchorHref() : QString();
                if (!href.isEmpty() && href != lastHref) {
                    page.links.push_back(href);
                }
                lastHref = href;
            }
        }
        if (page.title.isEmpty()) {
            page.title = QFileInfo(path).completeBaseName();
        }
        pages_.push_back(std::move(page));
        blocks_.push_back(std::move(blocks));
    }
}

const std::vector<ManualPage>& ManualLibrary::pages() const { return pages_; }

const ManualPage* ManualLibrary::page(const QString& path) const {
    const auto it = std::ranges::find_if(
        pages_, [&](const ManualPage& candidate) { return candidate.path == path; });
    return it == pages_.end() ? nullptr : &*it;
}

ManualLink ManualLibrary::resolve(const QString& fromPage, const QUrl& link) const {
    ManualLink result;
    result.url = link;
    const QString scheme = link.scheme().toLower();
    if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https")) {
        result.kind = ManualLink::Kind::External;
        return result;
    }
    if (isNotRelative(link)) {
        result.kind = ManualLink::Kind::Refused;
        return result;
    }
    const QString path = link.path(QUrl::FullyDecoded);
    if (path.isEmpty()) {
        result.kind = ManualLink::Kind::Page;
        result.page = fromPage;
        result.anchor = link.fragment(QUrl::FullyDecoded);
        return result;
    }
    const QString joined = joinRepositoryPath(fromPage, path);
    QString target;
    if (const QString chapter = directChild(joined, kManualDir); !chapter.isEmpty()) {
        target = chapter;
    } else if (const QString reference = directChild(joined, kDocsDir); !reference.isEmpty()) {
        target = kReferencePrefix + reference;
    }
    if (!target.isEmpty() && page(target) != nullptr) {
        result.kind = ManualLink::Kind::Page;
        result.page = target;
        result.anchor = link.fragment(QUrl::FullyDecoded);
        return result;
    }
    result.kind = ManualLink::Kind::Missing;
    result.page = target.isEmpty() ? joined : target;
    return result;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the page, then the image written in it
QString ManualLibrary::imagePath(const QString& fromPage, const QString& source) const {
    const QUrl url(source);
    if (isNotRelative(url) || url.path().isEmpty()) {
        return {};
    }
    const QString name =
        directChild(joinRepositoryPath(fromPage, url.path(QUrl::FullyDecoded)), kImagesDir);
    if (name.isEmpty() || std::ranges::find(images_, name) == images_.end()) {
        return {};
    }
    return root_ + QStringLiteral("/images/") + name;
}

std::vector<ManualHit> ManualLibrary::search(const QString& query, std::size_t maxHits) const {
    std::vector<ManualHit> hits;
    const QString needle = query.trimmed();
    if (needle.isEmpty() || maxHits == 0) {
        return hits;
    }
    for (std::size_t p = 0; p < pages_.size(); ++p) {
        const ManualPage& manualPage = pages_[p];
        std::size_t onPage = 0;
        for (const Block& block : blocks_[p]) {
            if (onPage >= kMaxHitsPerPage) {
                break; // the next pages get their say
            }
            if (block.text.size() < needle.size()) {
                continue;
            }
            qsizetype pos = block.text.indexOf(needle, 0, Qt::CaseInsensitive);
            while (pos >= 0 && onPage < kMaxHitsPerPage) {
                ManualHit hit;
                hit.page = manualPage.path;
                if (block.heading >= 0) {
                    const ManualHeading& heading =
                        manualPage.headings[static_cast<std::size_t>(block.heading)];
                    hit.heading = heading.text;
                    hit.anchor = heading.anchor;
                } else {
                    hit.heading = manualPage.title;
                }
                hit.snippet = snippetAround(block.text, pos, needle.size());
                hits.push_back(std::move(hit));
                ++onPage;
                if (hits.size() >= maxHits) {
                    return hits;
                }
                pos = block.text.indexOf(needle, pos + needle.size(), Qt::CaseInsensitive);
            }
        }
    }
    return hits;
}

} // namespace mr::ui::detail
