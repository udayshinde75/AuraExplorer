CREATE TABLE downloads (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    url        TEXT NOT NULL,
    path       TEXT NOT NULL,
    state      TEXT NOT NULL CHECK (state IN ('in_progress','completed','cancelled','interrupted')),
    bytes      INTEGER NOT NULL DEFAULT 0,
    started_at INTEGER NOT NULL
);
CREATE INDEX idx_downloads_started ON downloads(started_at DESC);
