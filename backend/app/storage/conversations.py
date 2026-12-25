"""Conversation storage: on disk, or in memory only for private windows."""

from __future__ import annotations

import json
import sqlite3
import uuid
from collections import OrderedDict
from collections.abc import Sequence
from typing import Any

from ..api.schemas import ConversationDetail, ConversationInfo, MessageInfo, SourceRef
from ..errors import NotFound
from .database import Database, utc_now

EPHEMERAL_PREFIX = "private-"


def _title(text: str) -> str:
    line = " ".join(text.split())
    return line[:80] + ("…" if len(line) > 80 else "")


class ConversationStore:
    def __init__(self, db: Database, ephemeral_capacity: int = 50):
        self._db = db
        self._memory: OrderedDict[str, ConversationDetail] = OrderedDict()
        self._capacity = ephemeral_capacity

    def start(
        self,
        first_message: str,
        *,
        page_url: str = "",
        page_title: str = "",
        ephemeral: bool = False,
        private: bool = False,
    ) -> str:
        now = utc_now()
        info = ConversationDetail(
            id=(EPHEMERAL_PREFIX if ephemeral else "") + uuid.uuid4().hex,
            title=_title(first_message) or "Conversation",
            page_url=page_url,
            page_title=page_title,
            created_at=now,
            updated_at=now,
            messages=[],
        )
        if ephemeral:  # always treated as private, see is_private()
            self._memory[info.id] = info
            while len(self._memory) > self._capacity:
                self._memory.popitem(last=False)
        else:
            with self._db.write() as conn:
                conn.execute(
                    "INSERT INTO conversations (id, title, page_url, page_title, created_at, updated_at, private)"
                    " VALUES (:id, :title, :page_url, :page_title, :created_at, :updated_at, :private)",
                    {**info.model_dump(exclude={"messages"}), "private": private},
                )
        return info.id

    def exists(self, conversation_id: str) -> bool:
        if conversation_id in self._memory:
            return True
        with self._db.read() as conn:
            row = conn.execute("SELECT 1 FROM conversations WHERE id = ?", (conversation_id,)).fetchone()
        return row is not None

    def is_private(self, conversation_id: str) -> bool:
        """Whether private content ever went into this conversation. False if it does not exist."""
        if conversation_id in self._memory:
            return True
        with self._db.read() as conn:
            row = conn.execute("SELECT private FROM conversations WHERE id = ?", (conversation_id,)).fetchone()
        return bool(row and row["private"])

    def mark_private(self, conversation_id: str) -> None:
        with self._db.write() as conn:
            conn.execute("UPDATE conversations SET private = 1 WHERE id = ?", (conversation_id,))

    def add(
        self,
        conversation_id: str,
        role: str,
        content: str,
        *,
        status: str = "complete",
        provider: str = "",
        model: str = "",
        sources: Sequence[SourceRef] = (),
    ) -> None:
        now = utc_now()
        if (memory := self._memory.get(conversation_id)) is not None:
            memory.messages.append(
                MessageInfo(
                    role=role,
                    content=content,
                    status=status,
                    provider=provider,
                    model=model,
                    sources=list(sources),
                    created_at=now,
                )
            )
            return
        dumped = json.dumps([s.model_dump() for s in sources], ensure_ascii=False)
        with self._db.write() as conn:
            changed = conn.execute("UPDATE conversations SET updated_at = ? WHERE id = ?", (now, conversation_id))
            if changed.rowcount == 0:
                return  # deleted by the user while the answer was still being generated
            conn.execute(
                "INSERT INTO messages (conversation_id, role, content, status, provider, model, sources, created_at)"
                " VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                (conversation_id, role, content, status, provider, model, dumped, now),
            )

    def list(self, query: str = "", limit: int = 100) -> list[ConversationInfo]:
        sql = "SELECT * FROM conversations"
        params: list[Any] = []
        if query:
            sql += (
                " WHERE title LIKE ? ESCAPE '\\' OR id IN"
                " (SELECT conversation_id FROM messages WHERE content LIKE ? ESCAPE '\\')"
            )
            escaped = query.replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_")
            params += [f"%{escaped}%"] * 2
        sql += " ORDER BY updated_at DESC LIMIT ?"
        with self._db.read() as conn:
            return [ConversationInfo(**dict(r)) for r in conn.execute(sql, (*params, limit))]

    def get(self, conversation_id: str) -> ConversationDetail:
        if (memory := self._memory.get(conversation_id)) is not None:
            return memory
        with self._db.read() as conn:
            row = conn.execute("SELECT * FROM conversations WHERE id = ?", (conversation_id,)).fetchone()
            if row is None:
                raise NotFound("This conversation does not exist.")
            messages = conn.execute(
                "SELECT * FROM messages WHERE conversation_id = ? ORDER BY id", (conversation_id,)
            ).fetchall()
        return ConversationDetail(**dict(row), messages=[_message(m) for m in messages])

    def delete(self, conversation_id: str) -> int:
        if self._memory.pop(conversation_id, None) is not None:
            return 1
        with self._db.write() as conn:
            return conn.execute("DELETE FROM conversations WHERE id = ?", (conversation_id,)).rowcount

    def clear(self) -> int:
        count = len(self._memory)
        self._memory.clear()
        with self._db.write() as conn:
            return count + conn.execute("DELETE FROM conversations").rowcount


def _message(row: sqlite3.Row) -> MessageInfo:
    data = dict(row)
    data["sources"] = json.loads(data["sources"])
    return MessageInfo(**{k: v for k, v in data.items() if k not in ("id", "conversation_id")})
