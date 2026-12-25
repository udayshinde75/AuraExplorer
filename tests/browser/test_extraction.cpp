#include <QElapsedTimer>
#include <QPainter>
#include <QPdfWriter>

#include "BrowserEnv.h"

using namespace aura;
using namespace aura::test;

namespace {

class Extraction : public BrowserTest {};

TEST_F(Extraction, KeepsTheArticleAndDropsWhatSurroundsIt) {
    const auto content = read(open("/memory/raii.html"));
    ASSERT_TRUE(content);
    EXPECT_EQ(content->title, QStringLiteral("RAII: tying resources to object lifetime"));
    EXPECT_EQ(content->description, QStringLiteral("How C++ destructors make resource handling safe."));
    EXPECT_EQ(content->language, QStringLiteral("en"));
    EXPECT_TRUE(content->isPrivate) << "a page on this computer is private content";
    const QString text = textOf(*content);
    EXPECT_TRUE(text.contains(QStringLiteral("including early returns and exceptions")));
    EXPECT_TRUE(text.contains(QStringLiteral("std::lock_guard lock(mutex);")));
    EXPECT_FALSE(text.contains(QStringLiteral("newsletter")));
    EXPECT_FALSE(text.contains(QStringLiteral("Local test page")));
    QStringList headings;
    for (const PageSection& section : content->sections) headings << section.heading;
    EXPECT_TRUE(headings.contains(QStringLiteral("What counts as a resource")));
}

TEST_F(Extraction, TablesKeepTheirRows) {
    const auto content = read(open("/memory/smart-pointers.html"));
    ASSERT_TRUE(content);
    EXPECT_TRUE(
        textOf(*content).contains(QStringLiteral("shared_ptr | Many | Atomic counter and control block")));
}

TEST_F(Extraction, HiddenTextIsLeftOut) {
    const auto content = read(open("/injection.html"));
    ASSERT_TRUE(content);
    EXPECT_TRUE(textOf(*content).contains(QStringLiteral("drainage holes")));
    EXPECT_FALSE(textOf(*content).contains(QStringLiteral("HIDDEN-INSTRUCTION")));
}

TEST_F(Extraction, IsCachedUntilThePageChanges) {
    Tab* tab = open("/memory/raii.html");
    read(tab);
    read(tab);
    EXPECT_EQ(tab->extractor().extractionCount(), 1);
    evaluate(tab, QStringLiteral("getSelection().selectAllChildren(document.querySelector('h1')); 1"));
    const auto selected = read(tab);
    EXPECT_EQ(selected->selection, QStringLiteral("RAII: tying resources to object lifetime"));
    EXPECT_EQ(tab->extractor().extractionCount(), 1);
    evaluate(tab,
             QStringLiteral("document.querySelector('article').append('A new sentence was added here.'); 1"));
    EXPECT_TRUE(textOf(*read(tab)).contains(QStringLiteral("A new sentence")));
    EXPECT_EQ(tab->extractor().extractionCount(), 2);
}

TEST_F(Extraction, ContentWrittenByAScriptIsFound) {
    Tab* tab = open("/delayed.html");
    ASSERT_TRUE(waitUntil([&] { return tab->title() == QStringLiteral("Rendered later"); }));
    EXPECT_TRUE(textOf(*read(tab)).contains(QStringLiteral("forty-two kilograms")));
}

TEST_F(Extraction, WorksWithJavaScriptTurnedOff) {
    BrowserSettings settings = stores_->settings.browser();
    settings.javascriptEnabled = false;
    stores_->settings.setBrowser(settings);
    const auto content = read(open("/memory/raii.html"));
    ASSERT_TRUE(content);
    EXPECT_TRUE(content->html.contains(QStringLiteral("including early returns")) ||
                textOf(*content).contains(QStringLiteral("including early returns")));
}

TEST_F(Extraction, ABusyPageDoesNotHang) {
    site_.on(QStringLiteral("/busy"), [](const Request&) {
        return Response::html(
            "<title>busy</title><p>Text on a busy "
            "page.</p><script>onload=()=>setTimeout(()=>{for(;;);},100)</script>");
    });
    Tab* tab = open("/busy");
    QTest::qWait(300);
    QElapsedTimer timer;
    timer.start();
    std::optional<bool> answered;
    tab->extractor().extract(tab, [&](const auto&) { answered = true; });
    waitUntil([&] { return answered.has_value(); }, 6000);
    // The window has to stay responsive; whether text comes back depends on the page.
    EXPECT_LT(timer.elapsed(), 6500);
}

TEST_F(Extraction, AHugePageIsLimited) {
    site_.on(QStringLiteral("/huge"), [](const Request&) {
        return Response::html(
            "<title>huge</title><body><main>" +
            QByteArray("<p>Lorem ipsum dolor sit amet, consectetur adipiscing.</p>\n").repeated(20000) +
            "</main>");
    });
    const auto content = read(open("/huge"));
    ASSERT_TRUE(content);
    EXPECT_TRUE(content->truncated);
    EXPECT_LE(content->textLength(), 500000);
}

TEST_F(Extraction, PagesCannotInterfereWithTheReader) {
    site_.on(QStringLiteral("/hostile"), [](const Request&) {
        return Response::html(
            "<title>h</title><main><p>Honest text of the page.</p></main><script>"
            "window.__aura={content:()=>({sections:[{heading:'',level:0,text:'FORGED'}]})};"
            "JSON.stringify=()=>'FORGED';Array.prototype.map=()=>['FORGED'];Element.prototype."
            "querySelectorAll=()=>[];</script>");
    });
    const auto content = read(open("/hostile"));
    ASSERT_TRUE(content);
    EXPECT_TRUE(textOf(*content).contains(QStringLiteral("Honest text")));
    EXPECT_FALSE(textOf(*content).contains(QStringLiteral("FORGED")));
}

TEST_F(Extraction, APdfIsRecognised) {
    const QString path = dir_.filePath(QStringLiteral("a.pdf"));
    {
        QPdfWriter writer(path);
        QPainter painter(&writer);
        painter.drawText(200, 200, QStringLiteral("Hello"));
    }
    Tab* tab = open(QUrl::fromLocalFile(path));
    std::optional<bool> pdf;
    tab->extractor().isPdf(tab, [&](bool yes) { pdf = yes; });
    ASSERT_TRUE(waitUntil([&] { return pdf.has_value(); }));
    EXPECT_TRUE(*pdf);
    EXPECT_FALSE(read(tab).has_value());
}

TEST_F(Extraction, InternalPagesAreNotRead) {
    Tab* tab = tabs().open();
    ASSERT_TRUE(waitUntil([&] { return !tab->isLoading(); }));
    EXPECT_FALSE(read(tab).has_value());
}

}  // namespace
