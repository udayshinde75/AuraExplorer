#include "aura/browser/WebPage.h"

#include "aura/agent/AgentPolicy.h"
#include "aura/common/Log.h"
#include "aura/common/UrlUtils.h"

#include <QPointer>
#include <QTimer>
#include <QWebEngineCertificateError>
#include <QWebEngineSettings>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QWebEnginePermission>
#endif

namespace aura {

WebPage::WebPage(QWebEngineProfile* profile, bool agent, QObject* parent)
    : QWebEnginePage(profile, parent), agent_(agent) {
    if (agent_) {
        settings()->setUnknownUrlSchemePolicy(QWebEngineSettings::DisallowUnknownUrlSchemes);
        settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
    }
    // Invalid certificates are always rejected. There is no "continue anyway".
    connect(this, &QWebEnginePage::certificateError, this, [](QWebEngineCertificateError error) {
        qCWarning(lcBrowser) << "rejected certificate:" << error.type();
        error.rejectCertificate();
    });
    handlePermissions();
}

void WebPage::handlePermissions() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    connect(this, &QWebEnginePage::permissionRequested, this, [this](QWebEnginePermission permission) {
        QString what;
        switch (permission.permissionType()) {
            case QWebEnginePermission::PermissionType::MediaAudioCapture:
                what = tr("use your microphone");
                break;
            case QWebEnginePermission::PermissionType::MediaVideoCapture:
                what = tr("use your camera");
                break;
            case QWebEnginePermission::PermissionType::MediaAudioVideoCapture:
                what = tr("use your camera and microphone");
                break;
            case QWebEnginePermission::PermissionType::Geolocation:
                what = tr("know your location");
                break;
            case QWebEnginePermission::PermissionType::Notifications:
                what = tr("show notifications");
                break;
            default:
                break;
        }
        if (agent_ || what.isEmpty()) {
            permission.deny();
            return;
        }
        emit permissionAsked(permission.origin(), what, [permission](bool granted) {
            granted ? permission.grant() : permission.deny();
        });
    });
#else
    connect(this, &QWebEnginePage::featurePermissionRequested, this,
            [this](const QUrl& origin, Feature feature) {
                QString what;
                switch (feature) {
                    case MediaAudioCapture:
                        what = tr("use your microphone");
                        break;
                    case MediaVideoCapture:
                        what = tr("use your camera");
                        break;
                    case MediaAudioVideoCapture:
                        what = tr("use your camera and microphone");
                        break;
                    case Geolocation:
                        what = tr("know your location");
                        break;
                    case Notifications:
                        what = tr("show notifications");
                        break;
                    default:
                        break;
                }
                if (agent_ || what.isEmpty()) {
                    setFeaturePermission(origin, feature, PermissionDeniedByUser);
                    return;
                }
                emit permissionAsked(origin, what, [self = QPointer(this), origin, feature](bool granted) {
                    if (self) {
                        self->setFeaturePermission(
                            origin, feature, granted ? PermissionGrantedByUser : PermissionDeniedByUser);
                    }
                });
            });
#endif
}

bool WebPage::acceptNavigationRequest(const QUrl& target, NavigationType type, bool isMainFrame) {
    if (agent_ && isMainFrame && target != QUrl(QStringLiteral("about:blank"))) {
        // Covers redirects and scripts too, not only the addresses the agent asked for.
        if (const auto problem = AgentPolicy::checkUrl(target, allowedPrivateHosts_)) {
            qCInfo(lcAgent) << "blocked navigation on an agent page:" << *problem;
            // Not emitted directly: receivers may delete this page, which must not happen inside this call.
            QTimer::singleShot(0, this,
                               [this, target, reason = *problem] { emit navigationBlocked(target, reason); });
            return false;
        }
    }
    // Web content must not open AURA's own pages. A typed address or a restored tab may.
    if (isMainFrame && target.scheme() == QLatin1String("qrc") && type != NavigationTypeTyped &&
        type != NavigationTypeBackForward && type != NavigationTypeReload && !url::isInternal(url())) {
        return false;
    }
    return QWebEnginePage::acceptNavigationRequest(target, type, isMainFrame);
}

QWebEnginePage* WebPage::createWindow(WebWindowType type) {
    return openWindow ? openWindow(type) : nullptr;
}

void WebPage::javaScriptAlert(const QUrl& origin, const QString& message) {
    if (!agent_) QWebEnginePage::javaScriptAlert(origin, message);
}

bool WebPage::javaScriptConfirm(const QUrl& origin, const QString& message) {
    return !agent_ && QWebEnginePage::javaScriptConfirm(origin, message);
}

bool WebPage::javaScriptPrompt(const QUrl& origin, const QString& message, const QString& preset,
                               QString* result) {
    return !agent_ && QWebEnginePage::javaScriptPrompt(origin, message, preset, result);
}

QStringList WebPage::chooseFiles(FileSelectionMode mode, const QStringList& old, const QStringList& types) {
    return agent_ ? QStringList() : QWebEnginePage::chooseFiles(mode, old, types);
}

void WebPage::javaScriptConsoleMessage(JavaScriptConsoleMessageLevel, const QString& message, int line,
                                       const QString&) {
    qCDebug(lcBrowser).noquote() << "console:" << message.left(300) << "line" << line;
}

}  // namespace aura
