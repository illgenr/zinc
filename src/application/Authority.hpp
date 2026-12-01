#pragma once

// Who may edit a page (docs/application-api-ownership.md section 3). Pure: the live registry
// supplies one EndpointInfo per editor holding the page and this decides.

#include <QList>
#include <QString>

namespace zinc::application {

enum class EndpointKind { Block, Markdown };
enum class EndpointState { Loading, Clean, Dirty };

// A plain snapshot of one live editor's state (no QML or Qt GUI types).
struct EndpointInfo {
    QString registrationId;      // random per registration, never reused
    EndpointKind kind = EndpointKind::Block;
    QString tabId;               // diagnostics and tie-breaks only
    QString pageId;
    EndpointState state = EndpointState::Clean;
    bool saveFailed = false;     // informational: the last save failed (state stays Dirty)
    bool readOnly = false;
    bool visible = false;        // visible and enabled
    int registrationOrder = 0;   // lower registered earlier
};

struct Authority {
    enum class Kind { Headless, Endpoint, Busy };
    Kind kind = Kind::Headless;
    QString registrationId;   // Kind::Endpoint
    QString busyReason;       // Kind::Busy: "loading" | "competing-dirty-copies"
    int copies = 0;           // Kind::Busy "competing-dirty-copies": number of dirty copies
};

// Decision table of the ownership design, section 3.2:
//   none                      -> Headless
//   any Loading               -> Busy "loading"
//   two or more Dirty         -> Busy "competing-dirty-copies"
//   exactly one Dirty         -> that endpoint (wherever it lives)
//   none dirty, some clean    -> a clean one: `preferredRegistration` if present, then a visible one,
//                                then Block over Markdown, then the earliest registration.
[[nodiscard]] Authority chooseAuthority(const QList<EndpointInfo>& endpoints, const QString& preferredRegistration = {});

} // namespace zinc::application
