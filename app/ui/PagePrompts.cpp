#include "aura/ui/PagePrompts.h"

#include "aura/common/UrlUtils.h"
#include "aura/tabs/Tab.h"
#include "aura/ui/NoticeBar.h"

#include <QAuthenticator>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>

namespace aura {

namespace {

QString tr(const char* text) {
    return QObject::tr(text);
}

void askForLogin(const QString& host, bool encrypted, QAuthenticator& login, QWidget& window) {
    QDialog dialog(&window);
    dialog.setWindowTitle(tr("Log in"));
    auto* form = new QFormLayout(&dialog);
    auto* text = new QLabel(
        encrypted ? tr("%1 asks for a user name and password.").arg(host)
                  : tr("%1 asks for a user name and password. The connection is not encrypted.").arg(host));
    text->setTextFormat(Qt::PlainText);
    text->setWordWrap(true);
    form->addRow(text);
    auto* user = new QLineEdit(&dialog);
    auto* password = new QLineEdit(&dialog);
    password->setEchoMode(QLineEdit::Password);
    form->addRow(tr("User name"), user);
    form->addRow(tr("Password"), password);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted) {
        login.setUser(user->text());
        login.setPassword(password->text());
    } else {
        login = QAuthenticator();  // cancels the request
    }
}

}  // namespace

void connectPagePrompts(Tab& tab, NoticeBar& notices, QWidget& window) {
    WebPage* page = tab.page();
    QObject::connect(
        page, &WebPage::permissionAsked, &notices,
        [&notices, page](const QUrl& origin, const QString& what, const std::function<void(bool)>& answer) {
            notices.ask(
                page, tr("%1 wants to %2.").arg(origin.host(), what),
                {{tr("Allow"), [answer] { answer(true); }}, {tr("Block"), [answer] { answer(false); }}});
        });
    QObject::connect(
        page, &WebPage::navigationBlocked, &notices, [&notices](const QUrl& url, const QString& reason) {
            notices.inform(tr("Blocked for the agent: %1. %2").arg(url::forDisplay(url).left(120), reason));
        });
    QObject::connect(page, &QWebEnginePage::authenticationRequired, &window,
                     [page, &window](const QUrl& url, QAuthenticator* login) {
                         if (page->isAgent()) {
                             *login = QAuthenticator();
                         } else {
                             askForLogin(url.host(), url.scheme() == QLatin1String("https"), *login, window);
                         }
                     });
    QObject::connect(page, &QWebEnginePage::proxyAuthenticationRequired, &window,
                     [&window](const QUrl&, QAuthenticator* login, const QString& proxy) {
                         askForLogin(proxy, false, *login, window);
                     });
    QObject::connect(page, &QWebEnginePage::renderProcessTerminated, &notices,
                     [&notices, &tab, page](QWebEnginePage::RenderProcessTerminationStatus status) {
                         if (status == QWebEnginePage::NormalTerminationStatus) return;
                         notices.ask(page, tr("\"%1\" stopped working.").arg(tab.title()),
                                     {{tr("Reload"), [page] { page->triggerAction(QWebEnginePage::Reload); }},
                                      {tr("Dismiss"), {}}});
                     });
}

}  // namespace aura
