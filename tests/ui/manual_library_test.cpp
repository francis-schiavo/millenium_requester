// The bundled manual as data: pages, anchors, link resolution, search and the bundle's own links.
#include "manual_library.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>
#include <algorithm>
#include <deque>
#include <gtest/gtest.h>

namespace {

using mr::ui::detail::headingAnchor;
using mr::ui::detail::ManualLibrary;
using mr::ui::detail::ManualLink;

const QString kFixture = QStringLiteral(MR_MANUAL_FIXTURE);

const QStringList kChapters = {
    QStringLiteral("index.md"),
    QStringLiteral("01-getting-started.md"),
    QStringLiteral("02-requests-and-responses.md"),
    QStringLiteral("03-collections-and-files.md"),
    QStringLiteral("04-variables-and-environments.md"),
    QStringLiteral("05-auth.md"),
    QStringLiteral("06-scripting-tutorial.md"),
    QStringLiteral("07-run-folder.md"),
    QStringLiteral("08-openapi.md"),
    QStringLiteral("09-history-and-cookies.md"),
    QStringLiteral("10-skins-and-preferences.md"),
    QStringLiteral("11-keyboard-shortcuts.md"),
    QStringLiteral("12-limits-and-troubleshooting.md"),
    QStringLiteral("13-samples-and-mock-server.md"),
    QStringLiteral("14-ai-agents.md"),
};

const QStringList kReference = {
    QStringLiteral("reference/file-format.md"), QStringLiteral("reference/history.md"),
    QStringLiteral("reference/mcp.md"),         QStringLiteral("reference/oauth2.md"),
    QStringLiteral("reference/openapi.md"),     QStringLiteral("reference/scripting-api.md"),
    QStringLiteral("reference/skins.md"),
};

TEST(Library, LoadsBundle) {
    const auto& pages = ManualLibrary::instance().pages();
    ASSERT_FALSE(pages.empty());
    EXPECT_EQ(pages.front().path, QStringLiteral("index.md"));
    QStringList paths;
    for (const auto& page : pages) {
        paths << page.path;
        EXPECT_FALSE(page.title.isEmpty()) << page.path.toStdString();
        EXPECT_FALSE(page.markdown.isEmpty()) << page.path.toStdString();
    }
    QStringList expected = kChapters + kReference;
    EXPECT_EQ(paths, expected);
    EXPECT_NE(ManualLibrary::instance().page(QStringLiteral("05-auth.md")), nullptr);
    EXPECT_EQ(ManualLibrary::instance().page(QStringLiteral("nope.md")), nullptr);
    EXPECT_EQ(ManualLibrary::instance().page(QStringLiteral("reference/oauth2.md"))->title,
              QStringLiteral("OAuth 2.0"));
}

TEST(Anchors, GithubStyle) {
    EXPECT_EQ(headingAnchor(QStringLiteral("Variables & environments")),
              QStringLiteral("variables--environments"));
    EXPECT_EQ(headingAnchor(QStringLiteral("Réponse JSON")), QStringLiteral("réponse-json"));
    EXPECT_EQ(headingAnchor(QStringLiteral("日本語 見出し")), QStringLiteral("日本語-見出し"));
    EXPECT_EQ(headingAnchor(QStringLiteral("OAuth 2.0")), QStringLiteral("oauth-20"));
    EXPECT_EQ(headingAnchor(QStringLiteral("snake_case names")),
              QStringLiteral("snake_case-names"));
    EXPECT_EQ(headingAnchor(QStringLiteral("`req.url` (read-only)")),
              QStringLiteral("requrl-read-only"));

    const ManualLibrary library(kFixture);
    const auto* alpha = library.page(QStringLiteral("a-alpha.md"));
    ASSERT_NE(alpha, nullptr);
    EXPECT_EQ(alpha->title, QStringLiteral("Alpha"));
    ASSERT_EQ(alpha->headings.size(), 4U);
    EXPECT_EQ(alpha->headings[0].level, 1);
    EXPECT_EQ(alpha->headings[0].anchor, QStringLiteral("alpha"));
    EXPECT_EQ(alpha->headings[1].level, 2);
    EXPECT_EQ(alpha->headings[1].text, QStringLiteral("Setup"));
    EXPECT_EQ(alpha->headings[1].anchor, QStringLiteral("setup"));
    EXPECT_EQ(alpha->headings[2].anchor, QStringLiteral("setup-1"));
    // GitHub's slugger keeps bumping until the anchor is unused: "Setup 1" is already taken.
    EXPECT_EQ(alpha->headings[3].text, QStringLiteral("Setup 1"));
    EXPECT_EQ(alpha->headings[3].anchor, QStringLiteral("setup-1-1"));
}

TEST(Links, Resolve) {
    const auto& library = ManualLibrary::instance();
    const QString from = QStringLiteral("05-auth.md");
    auto resolve = [&](const QString& link) { return library.resolve(from, QUrl(link)); };

    auto link = resolve(QStringLiteral("../oauth2.md#token-store"));
    EXPECT_EQ(link.kind, ManualLink::Kind::Page);
    EXPECT_EQ(link.page, QStringLiteral("reference/oauth2.md"));
    EXPECT_EQ(link.anchor, QStringLiteral("token-store"));

    link = resolve(QStringLiteral("06-scripting-tutorial.md"));
    EXPECT_EQ(link.kind, ManualLink::Kind::Page);
    EXPECT_EQ(link.page, QStringLiteral("06-scripting-tutorial.md"));
    EXPECT_TRUE(link.anchor.isEmpty());

    link = resolve(QStringLiteral("#basic"));
    EXPECT_EQ(link.kind, ManualLink::Kind::Page);
    EXPECT_EQ(link.page, QStringLiteral("05-auth.md"));
    EXPECT_EQ(link.anchor, QStringLiteral("basic"));

    link = resolve(QStringLiteral("https://example.com"));
    EXPECT_EQ(link.kind, ManualLink::Kind::External);
    EXPECT_EQ(link.url, QUrl(QStringLiteral("https://example.com")));
    EXPECT_EQ(resolve(QStringLiteral("http://example.com/x")).kind, ManualLink::Kind::External);

    for (const char* refused :
         {"file:///etc/passwd", "search-ms:x", R"(\\host\share)", "mailto:a@example.com",
          "javascript:alert(1)", "C:\\Windows\\win.ini", "/etc/passwd", "//host/share/x.md",
          "qrc:/manual/index.md", "data:text/html,x"}) {
        EXPECT_EQ(resolve(QString::fromUtf8(refused)).kind, ManualLink::Kind::Refused) << refused;
    }

    link = resolve(QStringLiteral("../architecture.md"));
    EXPECT_EQ(link.kind, ManualLink::Kind::Missing);
    EXPECT_EQ(resolve(QStringLiteral("../../README.md")).kind, ManualLink::Kind::Missing);
    EXPECT_EQ(resolve(QStringLiteral("../../../../../etc/passwd")).kind, ManualLink::Kind::Missing);
    EXPECT_EQ(resolve(QStringLiteral("nope.md")).kind, ManualLink::Kind::Missing);

    // From a reference page: siblings are reference pages, `manual/` holds the chapters.
    link = library.resolve(QStringLiteral("reference/oauth2.md"),
                           QUrl(QStringLiteral("file-format.md#oauth-20")));
    EXPECT_EQ(link.kind, ManualLink::Kind::Page);
    EXPECT_EQ(link.page, QStringLiteral("reference/file-format.md"));
    EXPECT_EQ(link.anchor, QStringLiteral("oauth-20"));
    link = library.resolve(QStringLiteral("reference/oauth2.md"),
                           QUrl(QStringLiteral("manual/05-auth.md")));
    EXPECT_EQ(link.kind, ManualLink::Kind::Page);
    EXPECT_EQ(link.page, QStringLiteral("05-auth.md"));
    link = library.resolve(QStringLiteral("reference/oauth2.md"), QUrl(QStringLiteral("#grants")));
    EXPECT_EQ(link.page, QStringLiteral("reference/oauth2.md"));
}

TEST(Search, FindsAcrossPages) {
    const ManualLibrary library(kFixture);
    const auto hits = library.search(QStringLiteral("snippet"));
    ASSERT_EQ(hits.size(), 3U);
    EXPECT_EQ(hits[0].page, QStringLiteral("a-alpha.md"));
    EXPECT_EQ(hits[0].heading, QStringLiteral("Alpha"));
    EXPECT_EQ(hits[1].page, QStringLiteral("a-alpha.md"));
    EXPECT_EQ(hits[1].heading, QStringLiteral("Setup"));
    EXPECT_EQ(hits[1].anchor, QStringLiteral("setup-1"));
    EXPECT_EQ(hits[2].page, QStringLiteral("b-beta.md"));
    EXPECT_EQ(hits[2].heading, QStringLiteral("Install"));
    EXPECT_EQ(hits[2].anchor, QStringLiteral("install"));
    for (const auto& hit : hits) {
        EXPECT_LE(hit.snippet.size(), 80);
        EXPECT_TRUE(hit.snippet.contains(QStringLiteral("snippet"), Qt::CaseInsensitive));
    }
    EXPECT_EQ(library.search(QStringLiteral("snippet"), 2).size(), 2U);
    EXPECT_TRUE(library.search(QStringLiteral("zzz-not-there")).empty());
}

TEST(Search, EveryPageGetsASay) {
    // A common word: without a per-page cap the first chapters fill the result list and later
    // pages never show.
    const auto& library = ManualLibrary::instance();
    const auto hits = library.search(QStringLiteral("the"));
    ASSERT_FALSE(hits.empty());
    EXPECT_LE(hits.size(), mr::ui::detail::kMaxSearchHits);
    // The default total leaves room for the per-page share of every page.
    EXPECT_LE(library.pages().size() * mr::ui::detail::kMaxHitsPerPage,
              mr::ui::detail::kMaxSearchHits);
    QStringList order;
    QHash<QString, int> perPage;
    for (const auto& hit : hits) {
        if (order.isEmpty() || order.back() != hit.page) {
            EXPECT_FALSE(order.contains(hit.page)) << "hits of one page are together";
            order << hit.page;
        }
        ++perPage[hit.page];
    }
    EXPECT_GT(order.size(), 10);
    for (auto it = perPage.cbegin(); it != perPage.cend(); ++it) {
        EXPECT_LE(static_cast<std::size_t>(it.value()), mr::ui::detail::kMaxHitsPerPage)
            << it.key().toStdString();
    }
    // Page order is kept.
    QStringList pageOrder;
    for (const auto& page : library.pages()) {
        if (order.contains(page.path)) {
            pageOrder << page.path;
        }
    }
    EXPECT_EQ(order, pageOrder);
    // Every page that has the word shows.
    for (const auto& page : library.pages()) {
        if (page.markdown.contains(QStringLiteral(" the "), Qt::CaseInsensitive)) {
            EXPECT_TRUE(order.contains(page.path)) << page.path.toStdString();
        }
    }
}

TEST(Search, SnippetIsCutAroundTheMatch) {
    const ManualLibrary library(kFixture);
    const auto hits = library.search(QStringLiteral("SECTION WORDS"));
    ASSERT_EQ(hits.size(), 1U);
    const QString& snippet = hits[0].snippet;
    EXPECT_LE(snippet.size(), 80);
    EXPECT_TRUE(snippet.startsWith(QChar(0x2026))) << snippet.toStdString();
    EXPECT_TRUE(snippet.endsWith(QChar(0x2026))) << snippet.toStdString();
    EXPECT_TRUE(snippet.contains(QStringLiteral("section words")));
}

TEST(Search, SnippetKeepsSurrogatePairs) {
    // Text of emoji (two UTF-16 units each) where the plain cut would land inside a pair: at the
    // start for "jkx", at the end for "vw".
    const ManualLibrary library(kFixture);
    for (const QString& query : {QStringLiteral("jkx"), QStringLiteral("vw")}) {
        const auto hits = library.search(query);
        ASSERT_EQ(hits.size(), 1U) << query.toStdString();
        const QString& snippet = hits[0].snippet;
        EXPECT_LE(snippet.size(), 80);
        EXPECT_TRUE(snippet.contains(query));
        for (qsizetype i = 0; i < snippet.size(); ++i) {
            if (snippet[i].isHighSurrogate()) {
                ASSERT_TRUE(i + 1 < snippet.size() && snippet[i + 1].isLowSurrogate())
                    << query.toStdString() << " at " << i;
            } else if (snippet[i].isLowSurrogate()) {
                ASSERT_TRUE(i > 0 && snippet[i - 1].isHighSurrogate())
                    << query.toStdString() << " at " << i;
            }
        }
    }
}

TEST(Search, QueryIsPlainText) {
    const ManualLibrary library(kFixture);
    EXPECT_TRUE(library.search(QStringLiteral(".*")).empty());
    EXPECT_TRUE(library.search(QStringLiteral("[a-")).empty());
    EXPECT_EQ(library.search(QStringLiteral("(")).size(), 1U);
    EXPECT_TRUE(library.search(QString()).empty());
    EXPECT_TRUE(library.search(QStringLiteral("   ")).empty());
    const auto& bundled = ManualLibrary::instance(); // Loaded outside the timed part.
    QElapsedTimer timer;
    timer.start();
    EXPECT_TRUE(library.search(QString(10000, QLatin1Char('a'))).empty());
    EXPECT_TRUE(bundled.search(QString(10000, QLatin1Char('('))).empty());
    // Linear work is milliseconds; 1 s leaves room for a slow Debug runner and still catches a
    // query-length × text-length blow-up.
    EXPECT_LT(timer.elapsed(), 1000);
}

TEST(Bundle, LinksAndImagesResolve) {
    const auto& library = ManualLibrary::instance();
    QStringList missingInReference;
    QHash<QString, QStringList> graph;
    for (const auto& page : library.pages()) {
        const bool chapter = !page.path.startsWith(QStringLiteral("reference/"));
        for (const auto& target : page.links) {
            const ManualLink link = library.resolve(page.path, QUrl(target));
            const std::string where = page.path.toStdString() + " -> " + target.toStdString();
            if (chapter) {
                EXPECT_NE(link.kind, ManualLink::Kind::Missing) << where;
                EXPECT_NE(link.kind, ManualLink::Kind::Refused) << where;
            } else if (link.kind == ManualLink::Kind::Missing) {
                missingInReference << page.path + QStringLiteral(" -> ") + target;
            }
            EXPECT_NE(link.kind, ManualLink::Kind::Refused) << where;
            if (link.kind == ManualLink::Kind::Page) {
                const auto* targetPage = library.page(link.page);
                EXPECT_NE(targetPage, nullptr) << where;
                graph[page.path] << link.page;
                // A chapter's `#anchor` must name a heading of the page it leads to.
                if (chapter && targetPage != nullptr && !link.anchor.isEmpty()) {
                    const bool found =
                        std::ranges::any_of(targetPage->headings, [&](const auto& heading) {
                            return heading.anchor == link.anchor;
                        });
                    EXPECT_TRUE(found) << where << ": no heading with this anchor";
                }
            }
        }
        for (const auto& image : page.images) {
            const QString& source = image.source;
            const QString path = library.imagePath(page.path, source);
            EXPECT_TRUE(path.startsWith(QStringLiteral(":/manual/images/")))
                << page.path.toStdString() << " image " << source.toStdString();
            EXPECT_TRUE(QFileInfo::exists(path)) << path.toStdString();
        }
    }
    // Reference pages are bundled as they are and link to repository files the manual does not
    // carry. A new entry here must be a deliberate choice (link a bundled page instead if you can).
    const QStringList knownMissing = {
        QStringLiteral("reference/oauth2.md -> backlog.md"),
        QStringLiteral("reference/skins.md -> ../README.md#download"),
        QStringLiteral("reference/skins.md -> ../src/ui/skins/"),
    };
    EXPECT_EQ(missingInReference, knownMissing)
        << missingInReference.join(QLatin1Char('\n')).toStdString();

    // Every chapter is reachable from index.md.
    QSet<QString> seen{QStringLiteral("index.md")};
    std::deque<QString> queue{QStringLiteral("index.md")};
    while (!queue.empty()) {
        const QString current = queue.front();
        queue.pop_front();
        for (const auto& next : graph.value(current)) {
            if (!seen.contains(next)) {
                seen.insert(next);
                queue.push_back(next);
            }
        }
    }
    for (const auto& chapter : kChapters) {
        EXPECT_TRUE(seen.contains(chapter)) << chapter.toStdString();
    }
}

TEST(Bundle, ImagesOnlyFromImagesFolder) {
    const ManualLibrary library(kFixture);
    EXPECT_TRUE(
        library.imagePath(QStringLiteral("index.md"), QStringLiteral("../guide.md")).isEmpty());
    EXPECT_TRUE(
        library.imagePath(QStringLiteral("index.md"), QStringLiteral("https://example.com/a.png"))
            .isEmpty());
    EXPECT_TRUE(
        library.imagePath(QStringLiteral("index.md"), QStringLiteral("images/none.png")).isEmpty());
    EXPECT_EQ(library.imagePath(QStringLiteral("index.md"), QStringLiteral("images/dot.png")),
              kFixture + QStringLiteral("/images/dot.png"));
    EXPECT_EQ(library.imagePath(QStringLiteral("reference/guide.md"),
                                QStringLiteral("manual/images/dot.png")),
              kFixture + QStringLiteral("/images/dot.png"));
}

/// A one-page manual (`index.md` holding `markdown`) in `dir`.
bool writeIndex(const QTemporaryDir& dir, const QByteArray& markdown) {
    QFile file(dir.path() + QStringLiteral("/index.md"));
    return file.open(QIODevice::WriteOnly) && file.write(markdown) == markdown.size();
}

const QByteArray kSections = "# Page\n\n"
                             "## Steps\n\n"
                             "- open the first\n"
                             "- window and go on\n\n"
                             "## Next\n\n"
                             "Last words here\n\n"
                             "## Heading words\n\n"
                             "Body.\n";

TEST(ManualLibrary, PhraseAcrossTwoListItemsIsFound) {
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ASSERT_TRUE(writeIndex(dir, kSections));
    const ManualLibrary library(dir.path());
    const auto hits = library.search(QStringLiteral("the FIRST window"));
    ASSERT_EQ(hits.size(), 1U);
    EXPECT_EQ(hits[0].page, QStringLiteral("index.md"));
    EXPECT_EQ(hits[0].heading, QStringLiteral("Steps"));
    EXPECT_EQ(hits[0].anchor, QStringLiteral("steps"));
    EXPECT_TRUE(hits[0].snippet.contains(QStringLiteral("the first window")))
        << hits[0].snippet.toStdString();
    // A match inside one item is still found once, not again through the join.
    EXPECT_EQ(library.search(QStringLiteral("open the")).size(), 1U);
}

TEST(ManualLibrary, PhraseAcrossSectionsIsNotFound) {
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ASSERT_TRUE(writeIndex(dir, kSections));
    const ManualLibrary library(dir.path());
    // A list item, then the next section's heading.
    EXPECT_TRUE(library.search(QStringLiteral("go on Next")).empty());
    // A paragraph, then the next section's heading.
    EXPECT_TRUE(library.search(QStringLiteral("here Heading")).empty());
    // The last item of one section, then the first paragraph of the next.
    EXPECT_TRUE(library.search(QStringLiteral("on Last")).empty());
}

TEST(ManualLibrary, PhraseAcrossAnEmptyHeadingIsNotFound) {
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    // An empty heading renders no text block but still starts a new section.
    ASSERT_TRUE(writeIndex(dir, "# Page\n\nalpha end\n\n##\n\nbeta start\n"));
    const ManualLibrary library(dir.path());
    ASSERT_EQ(library.search(QStringLiteral("alpha end")).size(), 1U);
    EXPECT_TRUE(library.search(QStringLiteral("end beta")).empty());
}

} // namespace
