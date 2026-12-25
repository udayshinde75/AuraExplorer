#pragma once

#include "aura/agent/BrowserTools.h"

#include <QObject>
#include <QPointer>
#include <QSet>

namespace aura {

class Tab;
class TabManager;

/// Carries out the agent's eleven tools in the browser. It only ever touches tabs that the agent opened and,
/// if the user allowed it for this task, the one tab the user handed over.
class BrowserController : public QObject, public BrowserTools {
    Q_OBJECT
public:
    explicit BrowserController(TabManager& tabs, QObject* parent = nullptr);

    /// Starts a new task: forgets earlier tabs and clears the agent's cookies.
    void begin(Tab* adopted);
    void end();

    void inspect(const QString& tool, const QJsonObject& arguments,
                 std::function<void(const Inspection&)> callback) override;
    void execute(const QString& tool, const QJsonObject& arguments, const QJsonObject& element,
                 std::function<void(const ToolResult&)> callback) override;
    void abort() override;

private:
    using Done = std::function<void(const ToolResult&)>;

    Tab* tab() const;
    bool owns(int id) const { return owned_.contains(id); }
    QStringList privateHosts() const;
    bool isDangerous(const QUrl& url) const;
    QJsonObject whereabouts(const Tab& tab) const;
    /// Calls `done` once the tab has finished loading, or at once if it does not start to load.
    void whenSettled(Tab* tab, bool mustLoad, int failedBefore, const Done& done);
    void open(const QUrl& url, bool newTab, const Done& done);
    void readPage(Tab& tab, const Done& done);
    void act(Tab& tab, const QString& function, const QJsonArray& arguments, bool mayNavigate,
             const Done& done);

    TabManager& tabs_;
    QSet<int> owned_;
    int currentId_ = 0;
    /// Replaced on abort(). Pending callbacks hold a weak reference and are dropped with it.
    std::shared_ptr<int> run_ = std::make_shared<int>(0);
};

}  // namespace aura
