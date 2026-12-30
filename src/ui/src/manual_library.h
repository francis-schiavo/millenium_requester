/// @file
/// Internal: the bundled user manual as data: pages, GitHub-style heading anchors, link
/// resolution and plain-text search. No widgets; the manual window renders what this returns.
#pragma once

#include <QString>
#include <QTextImageFormat>
#include <QUrl>
#include <cstddef>
#include <vector>

class QTextDocument;

namespace mr::ui::detail {

/// One heading of a manual page.
struct ManualHeading {
    int level = 0;  ///< 1 for `#`, 2 for `##`, ...
    QString text;   ///< The heading as rendered (no Markdown markup).
    QString anchor; ///< GitHub-style anchor, unique within the page (`setup`, `setup-1`, ...).
};

/// One image of a manual page.
struct ManualImage {
    QString source; ///< The image source, as written.
    QString alt;    ///< Its alt text as written in the Markdown (empty when none).
};

/// One image of a rendered page: the run of adjacent image fragments with one source that Qt's
/// Markdown reader makes of one written image (one per piece of its alt text: `a \[b\]` gives
/// three). An image without alt text is not rendered at all.
struct ImageRun {
    int position = 0;        ///< Document position of the first fragment.
    int length = 0;          ///< Characters the run covers.
    QTextImageFormat format; ///< The first fragment's format.
    QString formatAlt;       ///< The alt text Qt kept in the formats (Qt 6.8 and newer), joined.
};

/// Every image of `document` (rendered from Markdown), in order, one per written image.
std::vector<ImageRun> imageRuns(const QTextDocument& document);

/// One page of the manual: a chapter (`index.md`, `06-scripting-tutorial.md`) or a reference page
/// (`reference/scripting-api.md`).
struct ManualPage {
    QString path;                        ///< Path inside the manual, e.g. `reference/oauth2.md`.
    QString title;                       ///< The first `#` heading (the file name if none).
    QString markdown;                    ///< The page source.
    std::vector<ManualHeading> headings; ///< Every heading, in order.
    std::vector<QString> links;          ///< Every link target in the page, as written.
    std::vector<ManualImage> images;     ///< Every image of the page, in order (`imageRuns`).
};

/// Where a link in a manual page leads.
struct ManualLink {
    /// What kind of target the link has.
    enum class Kind {
        Page,     ///< A bundled page (`page`, optional `anchor`).
        External, ///< An http(s) URL (`url`), opened in the browser only on click.
        Refused,  ///< Any other scheme, an absolute path or a UNC path: never opened.
        Missing,  ///< A relative link to a file that is not bundled (`page` is its path).
    };
    Kind kind = Kind::Missing; ///< The kind of target.
    QString page;              ///< The manual path for Page and Missing.
    QString anchor;            ///< The fragment for Page (may be empty).
    QUrl url;                  ///< The link as given.
};

/// One search result.
struct ManualHit {
    QString page;    ///< Manual path of the page.
    QString heading; ///< Nearest heading above the match (the page title if none).
    QString anchor;  ///< Anchor of that heading (empty when it is the page start).
    QString snippet; ///< At most 80 characters around the match, `…` where cut.
    /// True when the match runs from the end of one text block into the next (two list items, say)
    /// of the same section, joined by a space.
    bool acrossBlocks = false;
};

/// The most search hits one page contributes (`ManualLibrary::search`).
inline constexpr std::size_t kMaxHitsPerPage = 5;

/// The most search hits in all by default (`ManualLibrary::search`): room for the per-page share
/// of every page of the manual (22 pages × `kMaxHitsPerPage` = 110).
inline constexpr std::size_t kMaxSearchHits = 150;

/// The GitHub anchor of a heading, without the duplicate suffix: lowercase, characters that are not
/// letters, marks, digits, spaces, `-` or `_` dropped, then spaces turned into `-`.
QString headingAnchor(const QString& text);

/// The bundled manual: every page under a root (`:/manual` in the app), loaded once.
class ManualLibrary {
  public:
    /// The app's manual, loaded from the `:/manual` resources on first use.
    static const ManualLibrary& instance();

    /// Loads the chapters `<root>/*.md`, the reference pages `<root>/reference/*.md` and knows the
    /// images in `<root>/images/`. `root` is a resource (`:/…`) or a filesystem directory.
    explicit ManualLibrary(QString root);

    /// `index.md` first, then the other chapters by file name, then the reference pages by name.
    const std::vector<ManualPage>& pages() const;

    /// The page at `path` (`05-auth.md`, `reference/oauth2.md`), or null.
    const ManualPage* page(const QString& path) const;

    /// Resolves `link` as written in the page `fromPage`. Paths follow the repository layout
    /// (chapters in `docs/manual/`, reference pages in `docs/`), so `../oauth2.md` from a chapter
    /// and `oauth2.md` from a reference page both reach `reference/oauth2.md`.
    ManualLink resolve(const QString& fromPage, const QUrl& link) const;

    /// The absolute path (under `<root>/images/`) of the image `source` written in `fromPage`, or
    /// an empty string when it is not a bundled image.
    QString imagePath(const QString& fromPage, const QString& source) const;

    /// Case-insensitive plain-text search over the rendered text of every page, in page order.
    /// A match may also run across the boundary of two adjacent text blocks (paragraphs, list
    /// items, table cells) of one section, joined by a space; never into or out of a heading. At
    /// most `kMaxHitsPerPage` hits per page (so one page cannot crowd out the rest) and
    /// `maxHits` in all (by default `kMaxSearchHits`, so every page can show). A blank query gives
    /// no hits.
    std::vector<ManualHit> search(const QString& query, std::size_t maxHits = kMaxSearchHits) const;

  private:
    /// One rendered text block of a page and the heading it belongs to.
    struct Block {
        QString text;
        int heading = -1;       ///< Index into the page's headings; -1 before the first.
        bool isHeading = false; ///< The block is that heading itself.
    };

    QString root_;
    std::vector<ManualPage> pages_;
    std::vector<std::vector<Block>> blocks_; ///< Per page, same order as `pages_`.
    std::vector<QString> images_;            ///< File names in `<root>/images/`.
};

} // namespace mr::ui::detail
