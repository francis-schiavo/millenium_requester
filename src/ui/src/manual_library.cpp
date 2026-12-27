#include "manual_library.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIODevice>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QUrl>
#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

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

/// `markdown` without what cannot hold an image: fenced code blocks and inline code spans become
/// spaces (so nothing shifts).
QString withoutCode(const QString& markdown) {
    QString out = markdown;
    static const QRegularExpression fence(
        QStringLiteral(R"(^[ ]{0,3}(`{3,}|~{3,}).*?$[\s\S]*?(^[ ]{0,3}\1[`~]*[ \t]*$|\z))"),
        QRegularExpression::MultilineOption);
    static const QRegularExpression span(QStringLiteral(R"((`+)[\s\S]*?[^`]\1(?!`))"));
    for (const auto* pattern : {&fence, &span}) {
        for (auto it = pattern->globalMatch(out); it.hasNext();) {
            const QRegularExpressionMatch match = it.next();
            out.replace(match.capturedStart(), match.capturedLength(),
                        QString(match.capturedLength(), QLatin1Char(' ')));
        }
    }
    return out;
}

/// The inline images `![alt](source "title")` of `markdown`, in order: source and alt text (with
/// backslash escapes removed). Qt before 6.8 keeps no alt text in the rendered document.
std::vector<ManualImage> markdownImages(const QString& markdown) {
    static const QRegularExpression image(QStringLiteral(
        R"(!\[((?:[^\]\\]|\\.)*)\]\(\s*(?:<([^>\n]*)>|([^\s)]+))(?:\s+(?:"[^"]*"|'[^']*'))?\s*\))"));
    static const QRegularExpression escape(QStringLiteral(R"(\\([!-/:-@\[-`{-~]))"));
    std::vector<ManualImage> images;
    for (auto it = image.globalMatch(withoutCode(markdown)); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        QString alt = match.captured(1);
        alt.replace(escape, QStringLiteral("\\1"));
        const QString source = match.hasCaptured(2) ? match.captured(2) : match.captured(3);
        images.push_back({.source = source, .alt = alt.trimmed()});
    }
    return images;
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

std::vector<ImageRun> imageRuns(const QTextDocument& document) {
    std::vector<ImageRun> runs;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        bool inRun = false; // the previous fragment of this block was an image
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) {
                inRun = false;
                continue;
            }
            const QTextImageFormat format = fragment.charFormat().toImageFormat();
            QString alt;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            alt = format.stringProperty(QTextFormat::ImageAltText);
#endif
            if (inRun && runs.back().format.name() == format.name() &&
                runs.back().position + runs.back().length == fragment.position()) {
                runs.back().length += fragment.length();
                runs.back().formatAlt += alt;
                continue;
            }
            runs.push_back({.position = fragment.position(),
                            .length = fragment.length(),
                            .format = format,
                            .formatAlt = alt});
            inRun = true;
        }
    }
    return runs;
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
        const std::vector<ManualImage> written = markdownImages(page.markdown);
        std::size_t nextWritten = 0;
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
                blocks.push_back({.text = text,
                                  .heading = static_cast<int>(page.headings.size()) - 1,
                                  .isHeading = level > 0});
            }
            QString lastHref;
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (!fragment.isValid()) {
                    continue;
                }
                const QTextCharFormat format = fragment.charFormat();
                const QString href = format.isAnchor() ? format.anchorHref() : QString();
                if (!href.isEmpty() && href != lastHref) {
                    page.links.push_back(href);
                }
                lastHref = href;
            }
        }
        for (const ImageRun& run : imageRuns(document)) {
            // The alt text of the next image written with this source.
            ManualImage image{.source = run.format.name(), .alt = {}};
            for (std::size_t i = nextWritten; i < written.size(); ++i) {
                if (written[i].source == image.source) {
                    image.alt = written[i].alt;
                    nextWritten = i + 1;
                    break;
                }
            }
            page.images.push_back(std::move(image));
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
        const std::vector<Block>& blocks = blocks_[p];
        std::size_t onPage = 0;
        // Records a match at `pos` in `text`; false once no more hits are wanted.
        const auto add = [&](const Block& block, const QString& text, qsizetype pos,
                             bool acrossBlocks) {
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
            hit.snippet = snippetAround(text, pos, needle.size());
            hit.acrossBlocks = acrossBlocks;
            hits.push_back(std::move(hit));
            ++onPage;
            return onPage < kMaxHitsPerPage && hits.size() < maxHits;
        };
        for (std::size_t b = 0; b < blocks.size(); ++b) {
            if (onPage >= kMaxHitsPerPage) {
                break; // the next pages get their say
            }
            const Block& block = blocks[b];
            bool more = true;
            for (qsizetype pos = block.text.indexOf(needle, 0, Qt::CaseInsensitive);
                 pos >= 0 && more;
                 pos = block.text.indexOf(needle, pos + needle.size(), Qt::CaseInsensitive)) {
                more = add(block, block.text, pos, false);
            }
            // Across the boundary into the next block of the same section: a match that starts in
            // this block and ends in the next (one wholly inside either is found there).
            if (more && b + 1 < blocks.size()) {
                const Block& next = blocks[b + 1];
                if (!block.isHeading && !next.isHeading && next.heading == block.heading) {
                    const QString joined = block.text + QLatin1Char(' ') + next.text;
                    const qsizetype from =
                        std::max<qsizetype>(0, block.text.size() - needle.size() + 1);
                    for (qsizetype pos = joined.indexOf(needle, from, Qt::CaseInsensitive);
                         pos >= 0 && pos < block.text.size() && more;
                         pos = joined.indexOf(needle, pos + 1, Qt::CaseInsensitive)) {
                        if (pos + needle.size() > block.text.size() + 1) {
                            more = add(block, joined, pos, true);
                        }
                    }
                }
            }
            if (hits.size() >= maxHits) {
                return hits;
            }
        }
    }
    return hits;
}

} // namespace mr::ui::detail
