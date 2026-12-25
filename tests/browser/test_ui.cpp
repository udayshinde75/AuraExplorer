#include "aura/Application.h"
#include "aura/common/UrlUtils.h"
#include "aura/ui/AddressBar.h"
#include "aura/ui/AiPanel.h"
#include "aura/ui/ChatView.h"
#include "aura/ui/CommandPalette.h"
#include "aura/ui/MainWindow.h"
#include "aura/ui/MessageView.h"
#include "aura/ui/NoticeBar.h"
#include "aura/ui/TabPicker.h"
#include "aura/ui/TabStrip.h"

#include <QAbstractButton>
#include <QAction>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTextBlock>
#include <QTextTable>

#include "BrowserEnv.h"

using namespace aura;
using namespace aura::test;

namespace {

// ---- without a window ------------------------------------------------------------------------------------

TEST(MessageView, CitationsBecomeLinksExceptInCode) {
    EXPECT_EQ(MarkdownView::linkCitations(QStringLiteral("a [1][23] `x[1]` [2](https://x.y)")),
              QStringLiteral("a [\\[1\\]](cite:1)[\\[23\\]](cite:23) `x[1]` [2](https://x.y)"));
    EXPECT_EQ(MarkdownView::linkCitations(QStringLiteral("```\na[0]\n")), QStringLiteral("```\na[0]\n"));
}

TEST(MessageView, ModelTextCannotLoadOrRunAnything) {
    HttpServer server;
    MarkdownView view;
    view.resize(300, 100);
    view.show();
    view.setContent(
        QStringLiteral("![x](%1)\n\n<img src=\"%1\"><script>x</script>\n\n| a | b |\n|---|---|\n| 1 | 2 |")
            .arg(server.url(QStringLiteral("/leak.png")).toString()));
    QTest::qWait(300);
    EXPECT_TRUE(server.requests().isEmpty());
    EXPECT_TRUE(view.toPlainText().contains(QStringLiteral("<script>"))) << "HTML is shown as text";
    EXPECT_EQ(view.document()->rootFrame()->childFrames().size(), 1);
}

TEST(MessageView, AVeryLongAnswerStaysUsable) {
    QString text;
    for (int i = 0; i < 3000; ++i) text += QStringLiteral("- Statement %1 about memory [1]\n").arg(i);
    AnswerView view;
    view.resize(380, 400);
    view.show();
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < text.size(); i += 2000) {
        view.append(text.mid(i, 2000));
        QCoreApplication::processEvents();
    }
    Answer answer;
    answer.text = text;
    view.finish(answer);
    EXPECT_LT(timer.elapsed(), 15000);
    EXPECT_GT(view.sizeHint().height(), 20000);
}

TEST(MessageView, AnAddressOnlyTheModelWroteNeedsAConfirmation) {
    AnswerView view;
    Answer answer;
    answer.text = QStringLiteral("See https://good.example/a and https://evil.example/login");
    answer.sources = {{1, QStringLiteral("Good"), QStringLiteral("https://good.example/a"), {}, {}, {}, {}}};
    view.finish(answer);
    view.show();
    QSignalSpy opened(&view, &AnswerView::linkActivated);
    auto* body = view.findChild<MarkdownView*>();
    const auto question = [&view] { return view.findChild<QMessageBox*>(); };

    emit body->anchorClicked(QUrl(QStringLiteral("https://good.example/a")));
    EXPECT_EQ(opened.size(), 1);
    EXPECT_EQ(question(), nullptr);

    emit body->anchorClicked(QUrl(QStringLiteral("https://evil.example/login")));
    EXPECT_EQ(opened.size(), 1);
    ASSERT_NE(question(), nullptr);
    EXPECT_TRUE(question()->informativeText().contains(QStringLiteral("evil.example/login")));
    question()->button(QMessageBox::Cancel)->click();
    EXPECT_EQ(opened.size(), 1);
    // There is no outer event loop here, so nothing else would carry out the deletion.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_EQ(question(), nullptr);

    emit body->anchorClicked(QUrl(QStringLiteral("https://evil.example/login")));
    question()->button(QMessageBox::Open)->click();
    EXPECT_EQ(opened.size(), 2);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_EQ(question(), nullptr);
    emit body->anchorClicked(QUrl(QStringLiteral("javascript:alert(1)")));
    EXPECT_EQ(question(), nullptr);
}

TEST(Palette, WordsMatchAbbreviatedAndInAnyOrder) {
    EXPECT_TRUE(CommandPalette::matches(QStringLiteral("Close tab"), QStringLiteral("cl ta")));
    EXPECT_TRUE(CommandPalette::matches(QStringLiteral("Close tab"), QStringLiteral("TAB close")));
    EXPECT_TRUE(CommandPalette::matches(QStringLiteral("Close tab"), QString()));
    EXPECT_FALSE(CommandPalette::matches(QStringLiteral("Close tab"), QStringLiteral("lose")));
}

TEST(Notices, QuestionsQueueAndEachIsAnsweredOnce) {
    NoticeBar bar;
    QObject first;
    auto second = std::make_unique<QObject>();
    QStringList answers;
    const auto choice = [&](const char* name) {
        return QList<NoticeBar::Choice>{
            {QStringLiteral("Allow"), [&, name] { answers << QString::fromLatin1(name); }}};
    };
    bar.ask(&first, QStringLiteral("One?"), choice("one"));
    bar.ask(second.get(), QStringLiteral("Two?"), choice("two"));
    bar.ask(&first, QStringLiteral("Three?"), choice("three"));
    second.reset();  // its tab was closed: the question goes with it, unanswered
    for (int i = 0; i < 2; ++i) {
        auto* button = bar.findChild<QPushButton*>();
        ASSERT_NE(button, nullptr);
        button->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    EXPECT_EQ(answers, (QStringList{QStringLiteral("one"), QStringLiteral("three")}));
    EXPECT_FALSE(bar.isVisibleTo(nullptr));
}

// ---- parts that need tabs --------------------------------------------------------------------------------

class Parts : public BrowserTest {};

TEST_F(Parts, TheStripFollowsTheTabs) {
    TabStrip strip(tabs());
    open("/memory/index.html");
    Tab* second = open("/memory/raii.html");
    tabs().open(page("/memory/garbage-collection.html"), true);
    ASSERT_EQ(strip.count(), 3);
    EXPECT_EQ(strip.currentIndex(), 1);
    EXPECT_EQ(strip.tabText(1), second->title());
    strip.moveTab(1, 0);
    EXPECT_EQ(tabs().at(0), second);
    strip.setCurrentIndex(2);
    EXPECT_EQ(tabs().currentIndex(), 2);
    tabs().close(0);
    EXPECT_EQ(strip.count(), 2);
}

TEST_F(Parts, OnlyTheCurrentTabIsPreselectedForReading) {
    open("/memory/index.html");
    Tab* current = open("/memory/raii.html");
    TabPicker picker(tabs(), TabPicker::Purpose::Compare);
    EXPECT_EQ(picker.selected(), QList<int>{current->id()});
    auto* ok = picker.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
    EXPECT_FALSE(ok->isEnabled()) << "a comparison needs two";
    picker.findChild<QListWidget*>()->item(0)->setCheckState(Qt::Checked);
    EXPECT_TRUE(ok->isEnabled());
    EXPECT_EQ(picker.selected().size(), 2);
}

TEST_F(Parts, TypedTextInTheAddressBarSurvivesPageChanges) {
    AddressBar bar(*context_);
    bar.showUrl(QUrl(QStringLiteral("https://example.com/a")));
    EXPECT_EQ(bar.text(), QStringLiteral("https://example.com/a"));
    bar.show();
    bar.selectAll();
    QTest::keyClicks(&bar, QStringLiteral("raii cpp"));
    bar.showUrl(QUrl(QStringLiteral("https://example.com/b")));
    EXPECT_EQ(bar.text(), QStringLiteral("raii cpp"));
    QSignalSpy submitted(&bar, &AddressBar::submitted);
    QTest::keyClick(&bar, Qt::Key_Return);
    ASSERT_EQ(submitted.size(), 1);
    EXPECT_EQ(submitted.at(0).at(0).toString(), QStringLiteral("raii cpp"));
    bar.reset(QUrl(QStringLiteral("https://example.com/b")));
    EXPECT_EQ(bar.text(), QStringLiteral("https://example.com/b"));
}

// ---- the whole application -------------------------------------------------------------------------------

class App : public testing::Test {
protected:
    App() {
        qputenv("AURA_BACKEND_DIR", "/nonexistent");
        qputenv("AURA_PYTHON", "/nonexistent/python");
    }
    ~App() override {
        app_.reset();
        qunsetenv("AURA_BACKEND_DIR");
        qunsetenv("AURA_PYTHON");
    }
    void start(const QList<QUrl>& addresses = {}) {
        app_ = std::make_unique<Application>(QStringLiteral("default"), dir_.path());
        ASSERT_TRUE(app_->lock());
        app_->start(addresses);
    }
    TabManager& tabs() { return app_->workspace()->tabs(); }
    bool loaded(int count) {
        return waitUntil([&] {
            if (tabs().count() != count) return false;
            Tab* tab = tabs().current();
            return !tab->isLoading() && tab->progress() == 100 && !tab->title().isEmpty();
        });
    }
    QAction* action(const char* text) {
        for (QAction* action : app_->window()->findChildren<QAction*>()) {
            if (action->text().remove(QLatin1Char('&')) == QString::fromLatin1(text)) return action;
        }
        ADD_FAILURE() << "no action " << text;
        return nullptr;
    }

    QTemporaryDir dir_;
    HttpServer site_;
    std::unique_ptr<Application> app_;
};

TEST_F(App, BrowsesWithoutABackendAndSaysWhyTheAssistantIsOff) {
    start({site_.url(QStringLiteral("/memory/raii.html"))});
    ASSERT_TRUE(loaded(1));
    EXPECT_EQ(app_->backend().state(), BackendProcess::State::Failed);
    app_->window()->setPanelVisible(true);
    bool explained = false;
    for (const QLabel* label : app_->window()->panel().chat().findChildren<QLabel*>()) {
        explained |= label->isVisible() && label->text().contains(QStringLiteral("backend"));
    }
    EXPECT_TRUE(explained);
}

TEST_F(App, TabsWindowStateAndBookmarksSurviveARestart) {
    const QUrl first = site_.url(QStringLiteral("/memory/raii.html"));
    const QUrl second = site_.url(QStringLiteral("/memory/smart-pointers.html"));
    start({first, second});
    ASSERT_TRUE(loaded(2));
    action("Bookmark this page")->trigger();
    const bool panel = !app_->window()->isPanelVisible();
    app_->window()->setPanelVisible(panel);
    app_->window()->close();
    app_.reset();

    start();
    ASSERT_TRUE(loaded(2));
    EXPECT_EQ(tabs().at(0)->url(), first);
    EXPECT_EQ(tabs().current()->url(), second);
    EXPECT_EQ(app_->window()->isPanelVisible(), panel);
    EXPECT_TRUE(app_->workspace()->context().stores().bookmarks.contains(second));
}

TEST_F(App, ASecondInstanceOfTheProfileIsRefused) {
    start();
    Application other(QStringLiteral("default"), dir_.path());
    EXPECT_FALSE(other.lock());
}

TEST_F(App, ManyTabsAreRestoredWithoutLoadingThemAll) {
    {
        Database db(dir_.filePath(QStringLiteral("browser.db")));
        SessionStore session(db);
        QList<SessionTab> saved;
        for (int i = 0; i < 60; ++i)
            saved.append(
                {site_.url(QStringLiteral("/memory/raii.html?%1").arg(i)), QStringLiteral("Tab"), i == 5});
        session.save(saved);
    }
    start();
    ASSERT_TRUE(loaded(60));
    EXPECT_EQ(site_.count(QStringLiteral("/memory/raii.html")), 1) << "only the visible tab is loaded";
    EXPECT_EQ(app_->window()->findChild<TabStrip*>()->count(), 60);
    action("Next tab")->trigger();
    ASSERT_TRUE(loaded(60));
    EXPECT_EQ(tabs().currentIndex(), 6);
    while (tabs().count() > 1) tabs().close(tabs().count() - 1);
    EXPECT_EQ(tabs().count(), 1);
}

TEST_F(App, ClosingDuringALoadIsClean) {
    site_.on(QStringLiteral("/slow"), [](const Request&) {
        return Response::html("<title>s</title><script>while(Date.now()%1000<900);</script>");
    });
    start({site_.url(QStringLiteral("/slow"))});
    QTest::qWait(150);
    app_->window()->close();
    app_.reset();
}

}  // namespace
