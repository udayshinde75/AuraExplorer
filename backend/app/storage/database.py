"""SQLite access: one connection per thread, WAL, explicit write transactions, versioned migrations."""

from __future__ import annotations

import logging
import os
import sqlite3
import threading
from collections.abc import Iterator
from contextlib import contextmanager
from datetime import UTC, datetime
from pathlib import Path

log = logging.getLogger("aura.storage")


def migrations_dir() -> Path:
    override = os.environ.get("AURA_MIGRATIONS_DIR")
    if override:
        return Path(override)
    # Same relative layout in the source tree, the macOS bundle and the container image.
    return Path(__file__).resolve().parents[3] / "database" / "migrations" / "knowledge"


def utc_now() -> str:
    return datetime.now(UTC).isoformat(timespec="milliseconds")


class Database:
    def __init__(self, path: Path, migrations: Path | None = None):
        self.path = path
        self._migrations = migrations or migrations_dir()
        self._local = threading.local()
        self._all: list[sqlite3.Connection] = []
        self._guard = threading.Lock()
        path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        self._migrate()
        os.chmod(path, 0o600)

    def _connection(self) -> sqlite3.Connection:
        conn = getattr(self._local, "conn", None)
        if conn is None:
            # Autocommit mode: transactions are opened explicitly in write(). check_same_thread is off
            # only so close() can release every connection at shutdown.
            conn = sqlite3.connect(self.path, isolation_level=None, check_same_thread=False, timeout=10)
            conn.row_factory = sqlite3.Row
            conn.execute("PRAGMA journal_mode = WAL")
            conn.execute("PRAGMA synchronous = NORMAL")
            conn.execute("PRAGMA foreign_keys = ON")
            conn.execute("PRAGMA busy_timeout = 10000")
            self._local.conn = conn
            with self._guard:
                self._all.append(conn)
        return conn

    @contextmanager
    def read(self) -> Iterator[sqlite3.Connection]:
        yield self._connection()

    @contextmanager
    def write(self) -> Iterator[sqlite3.Connection]:
        conn = self._connection()
        if conn.in_transaction:  # nested call joins the outer transaction
            yield conn
            return
        conn.execute("BEGIN IMMEDIATE")
        try:
            yield conn
        except BaseException:
            conn.execute("ROLLBACK")
            raise
        conn.execute("COMMIT")

    @property
    def version(self) -> int:
        with self.read() as conn:
            return conn.execute("PRAGMA user_version").fetchone()[0]

    def _migrate(self) -> None:
        files = sorted(self._migrations.glob("[0-9][0-9][0-9][0-9]_*.sql"))
        if not files:
            raise RuntimeError(f"No migrations found in {self._migrations}")
        with self.read() as conn:
            current = conn.execute("PRAGMA user_version").fetchone()[0]
            latest = int(files[-1].name[:4])
            if current > latest:
                raise RuntimeError(
                    f"Database version {current} is newer than this build supports ({latest}). Update AURA."
                )
            for file in files:
                number = int(file.name[:4])
                if number <= current:
                    continue
                try:
                    # executescript commits first, so the transaction has to live inside the script.
                    conn.executescript(
                        f"BEGIN IMMEDIATE;\n{file.read_text('utf-8')}\nPRAGMA user_version = {number};\nCOMMIT;"
                    )
                except sqlite3.Error:
                    if conn.in_transaction:
                        conn.execute("ROLLBACK")
                    raise
                log.info("applied migration %s", file.name)

    def close(self) -> None:
        with self._guard:
            for conn in self._all:
                conn.close()
            self._all.clear()
        self._local = threading.local()
