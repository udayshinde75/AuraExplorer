// Measures the parts of the browser that a user waits for. Not a test: it prints numbers, and what is good
// depends on the machine. Pages come from a server in the same process, so the network is left out.
#include <QElapsedTimer>
#include <QFile>
#include <QPointer>

#include "BrowserEnv.h"
#include <algorithm>
#include <cstdio>
#include <vector>

using namespace aura;
using namespace aura::test;

namespace {

class Measure : public BrowserTest {
protected:
    static void print(const char* what, std::vector<double> values) {
        std::sort(values.begin(), values.end());
        std::printf("%-44s median %7.1f ms   min %7.1f   max %7.1f   (n=%zu)\n", what,
                    values[values.size() / 2], values.front(), values.back(), values.size());
        std::fflush(stdout);
    }
    static double ms(const QElapsedTimer& timer) { return double(timer.nsecsElapsed()) / 1e6; }
    static QString article(int paragraphs) {
        QString html = QStringLiteral("<title>Long</title><main><h1>Long article</h1>");
        for (int i = 0; i < paragraphs; ++i) {
            if (i % 10 == 0) html += QStringLiteral("<h2>Section %1</h2>").arg(i / 10);
            html += QStringLiteral(
                        "<p>Paragraph %1 explains in some detail how <a href='/p%1'>objects</a> are created, "
                        "used and "
                        "destroyed, who owns them, and what that costs at run time in this case.</p>")
                        .arg(i);
        }
        return html + QStringLiteral("</main>");
    }
};

TEST_F(Measure, Navigation) {
    Tab* tab = open("/memory/index.html");
    std::vector<double> finished;
    for (int i = 0; i < 15; ++i) {
        const QUrl url = page(i % 2 == 0 ? "/memory/raii.html" : "/memory/smart-pointers.html");
        QElapsedTimer timer;
        timer.start();
        tab->load(url);
        ASSERT_TRUE(waitUntil([&] { return tab->url() == url && !tab->isLoading(); }));
        finished.push_back(ms(timer));
    }
    print("Load a small local page in an open tab", finished);
}

TEST_F(Measure, NewTab) {
    open("/memory/index.html");
    std::vector<double> created;
    std::vector<double> loaded;
    for (int i = 0; i < 8; ++i) {
        QElapsedTimer timer;
        timer.start();
        Tab* tab = tabs().open(page("/memory/raii.html"));
        created.push_back(ms(timer));
        ASSERT_TRUE(waitUntil([&] { return !tab->isLoading() && tab->progress() == 100; }));
        loaded.push_back(ms(timer));
    }
    print("Open a tab: GUI thread busy", created);
    print("Open a tab: page finished", loaded);
}

#ifdef Q_OS_LINUX
TEST_F(Measure, MemoryOfClosedTabs) {
    const auto resident = [] {
        QFile file(QStringLiteral("/proc/self/statm"));
        file.open(QIODevice::ReadOnly);
        return file.readAll().split(' ').at(1).toDouble() * 4 / 1024;
    };
    open("/memory/index.html");
    double early = 0;
    for (int i = 1; i <= 150; ++i) {
        const QPointer<Tab> tab = tabs().open(page("/memory/raii.html"));
        ASSERT_TRUE(waitUntil([&] { return !tab->isLoading() && tab->progress() == 100; }));
        tabs().close(1);
        ASSERT_TRUE(waitUntil([&] { return tab.isNull(); }));
        if (i == 50) early = resident();
    }
    std::printf("%-44s %.1f MB after 50, %.1f MB after 150\n", "Browser process, tabs opened and closed",
                early, resident());
}
#endif

TEST_F(Measure, Extraction) {
    for (const int paragraphs : {50, 1000}) {
        site_.on(QStringLiteral("/long"),
                 [=](const Request&) { return Response::html(article(paragraphs).toUtf8()); });
        Tab* tab = open("/long");
        std::vector<double> times;
        qsizetype characters = 0;
        for (int i = 0; i < 10; ++i) {
            evaluate(tab, QStringLiteral("document.querySelector('h1').textContent='Change %1';1").arg(i));
            QElapsedTimer timer;
            timer.start();
            const auto content = read(tab);
            times.push_back(ms(timer));
            ASSERT_TRUE(content);
            characters = textOf(*content).size();
        }
        print(qPrintable(QStringLiteral("Read a page of %1 characters").arg(characters)), times);
        tabs().close(tabs().currentIndex());
    }
}

}  // namespace
