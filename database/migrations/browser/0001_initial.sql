-- Browser database. Owned exclusively by the C++ application.
-- Cookies and site logins are NOT stored here: they live in the QtWebEngine profile directory.
CREATE TABLE history (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    url         TEXT NOT NULL UNIQUE,
    title       TEXT NOT NULL DEFAULT '',
    visit_count INTEGER NOT NULL DEFAULT 1,
    last_visit  INTEGER NOT NULL
);
CREATE INDEX idx_history_last_visit ON history(last_visit DESC);

CREATE TABLE bookmarks (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    url        TEXT NOT NULL UNIQUE,
    title      TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL
);

CREATE TABLE session_tabs (
    position INTEGER PRIMARY KEY,
    url      TEXT NOT NULL,
    title    TEXT NOT NULL DEFAULT '',
    active   INTEGER NOT NULL DEFAULT 0 CHECK (active IN (0, 1))
);

CREATE TABLE settings (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
