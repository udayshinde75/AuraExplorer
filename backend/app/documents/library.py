"""The knowledge library: saving, listing, deleting, searching and retrieving passages."""

from __future__ import annotations

import asyncio
import hashlib
import json
import logging
import re
import sqlite3
import uuid
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import numpy as np

from ..api.schemas import (
    DocumentDetail,
    DocumentInfo,
    KnowledgeSaveRequest,
    SaveKind,
    SaveResponse,
    SearchHit,
    SearchResponse,
)
from ..config import Settings
from ..errors import AppError, InvalidRequest, NotFound
from ..orchestration.context import Source, page_blocks
from ..orchestration.html_cleaner import prepare_page
from ..rag.chunking import Block, chunk_blocks
from ..rag.embeddings import Embedder
from ..rag.lexical import content_terms, coverage
from ..storage.database import Database, utc_now
from .pdf import extract_pdf

log = logging.getLogger("aura.library")

_WORD = re.compile(r"[^\W_]+", re.UNICODE)
_COLUMNS = {"title": "{title}", "url": "{url}", "content": "{heading text}", "all": ""}
_RRF_K = 60
# A passage counts as relevant if it has this share of the question's words, or this cosine similarity.
MIN_COVERAGE = 0.4
MIN_SIMILARITY = 0.62
# Seconds to wait for vectors before going on without the missing ones.
SAVE_WAIT = 3.0
QUESTION_WAIT = 6.0


@dataclass(frozen=True)
class Passage:
    chunk_id: int
    document_id: str
    kind: str
    title: str
    url: str
    heading: str
    page: int | None
    text: str
    score: float

    def source(self, number: int) -> Source:
        return Source(number, self.title, self.url, self.text, self.heading, self.page, self.document_id)


def _note_failure(task: asyncio.Task[None]) -> None:
    if not task.cancelled() and (problem := task.exception()):
        log.warning("computing vectors failed: %s", type(problem).__name__)


def fts_query(text: str, field: str = "all", *, any_term: bool = False) -> str:
    """Build an FTS5 expression from user text. Every word is quoted, so no input can be FTS syntax."""
    phrases = re.findall(r'"([^"]+)"', text)
    rest = re.sub(r'"[^"]*"?', " ", text)
    parts = [f'"{" ".join(words)}"' for p in phrases if (words := _WORD.findall(p))]
    words = _WORD.findall(rest)
    parts += [f'"{w}"' for w in words[:-1]]
    if words:
        parts.append(f'"{words[-1]}"' + ("*" if not any_term else ""))
    if not parts:
        return ""
    expression = (" OR " if any_term else " AND ").join(parts)
    column = _COLUMNS[field]
    return f"{column} : ({expression})" if column else expression


class Library:
    def __init__(self, db: Database, embedder: Embedder, settings: Settings):
        self._db = db
        self._embedder = embedder
        self._settings = settings
        self._indexing: dict[str, asyncio.Task[None]] = {}

    # ---- saving -------------------------------------------------------------------------------------

    async def save(self, request: KnowledgeSaveRequest) -> SaveResponse:
        metadata: dict[str, Any] = {}
        if request.kind is SaveKind.WEBPAGE and request.page is not None:
            page = await asyncio.to_thread(prepare_page, request.page)
            blocks = page_blocks(page)
            title, url = request.title or page.title, request.url or page.url
            metadata = {"description": page.description, "language": page.language, "truncated": page.truncated}
            if not blocks:
                raise InvalidRequest("This page has no readable text to save.")
        else:
            blocks = [Block(request.text)]
            title, url = request.title or request.text.strip().split("\n")[0][:120], request.url
            if request.sources:
                metadata["sources"] = [s.model_dump() for s in request.sources]
        return await self._store(request.kind.value, title, url, blocks, metadata, request.embedding_model)

    async def import_pdf(self, path: Path, filename: str, url: str, embedding_model: str) -> SaveResponse:
        """`path` is a temporary upload. On success the file moves into the library's own folder."""
        content = await extract_pdf(path, self._settings.pdf_timeout_seconds)
        digest, target = await asyncio.to_thread(self._keep_file, path)
        title = content.metadata.get("title", "").strip() or Path(filename).stem or "PDF document"
        blocks = [Block(text, page=i + 1) for i, text in enumerate(content.pages)]
        metadata = {
            "filename": filename,
            "pdf": {k: content.metadata[k] for k in ("author", "subject", "creationDate") if k in content.metadata},
            "pages_without_text": content.pages_without_text,
        }
        result = await self._store(
            "pdf",
            title,
            url,
            blocks,
            metadata,
            embedding_model,
            file_path=str(target),
            page_count=len(content.pages),
            ocr_needed=content.ocr_needed,
            content_hash=digest,
        )
        if content.ocr_needed:
            result.warnings.append(
                "This PDF is a scan without a text layer. AURA has no OCR, so it can be stored but not searched, "
                "summarized or questioned."
            )
        elif content.pages_without_text:
            listed = ", ".join(map(str, content.pages_without_text[:20]))
            result.warnings.append(f"These pages have no text layer and were skipped (OCR needed): {listed}.")
        return result

    def _keep_file(self, path: Path) -> tuple[str, Path]:
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        folder = self._settings.data_dir / "files"
        folder.mkdir(parents=True, exist_ok=True, mode=0o700)
        target = folder / f"{digest}.pdf"
        path.replace(target)
        return digest, target

    async def _store(
        self,
        kind: str,
        title: str,
        url: str,
        blocks: Sequence[Block],
        metadata: dict[str, Any],
        embedding_model: str,
        *,
        file_path: str = "",
        page_count: int = 0,
        ocr_needed: bool = False,
        content_hash: str = "",
    ) -> SaveResponse:
        def work() -> tuple[str, bool]:
            chunks = chunk_blocks(blocks)
            content = "\n\n".join(f"## {b.heading}\n{b.text}" if b.heading else b.text for b in blocks).strip()
            digest = content_hash or hashlib.sha256(content.encode()).hexdigest()
            now = utc_now()
            with self._db.write() as conn:
                row = conn.execute(
                    "SELECT id FROM documents WHERE kind = ? AND url = ? AND content_hash = ?", (kind, url, digest)
                ).fetchone()
                if row:
                    conn.execute("UPDATE documents SET updated_at = ? WHERE id = ?", (now, row["id"]))
                    return row["id"], False
                document_id = uuid.uuid4().hex
                conn.execute(
                    "INSERT INTO documents (id, kind, title, url, file_path, content_hash, content, metadata,"
                    " page_count, ocr_needed, created_at, updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
                    (
                        document_id,
                        kind,
                        title[:500],
                        url,
                        file_path,
                        digest,
                        content,
                        json.dumps(metadata, ensure_ascii=False),
                        page_count,
                        int(ocr_needed),
                        now,
                        now,
                    ),
                )
                conn.executemany(
                    "INSERT INTO chunks (document_id, ordinal, page_number, heading, text, token_count)"
                    " VALUES (?,?,?,?,?,?)",
                    [(document_id, c.ordinal, c.page, c.heading, c.text, c.tokens) for c in chunks],
                )
            return document_id, True

        document_id, created = await asyncio.to_thread(work)
        warnings: list[str] = []
        if embedding_model:
            try:
                await self.index_meaning(embedding_model, SAVE_WAIT)
            except AppError as exc:
                warnings.append(f"Saved with keyword search only, embeddings failed: {exc.message}")
        info = await asyncio.to_thread(self.info, document_id)
        return SaveResponse(document=info, created=created, warnings=warnings)

    async def index_meaning(self, model: str, wait: float) -> int:
        """Compute missing vectors in the background and wait for them for a limited time.

        A long PDF takes minutes on a CPU, and nobody should have to wait for that: keyword search works at once.
        Returns how many passages are still without a vector. Raises when the model does not work.
        """
        task = self._indexing.get(model)
        if task is None or task.done():
            task = asyncio.create_task(self._embed_missing(model))
            task.add_done_callback(_note_failure)
            self._indexing[model] = task
        done, _ = await asyncio.wait({task}, timeout=wait)
        if done:
            task.result()
        return await asyncio.to_thread(self._count_missing, model)

    async def aclose(self) -> None:
        for task in self._indexing.values():
            task.cancel()
        await asyncio.gather(*self._indexing.values(), return_exceptions=True)

    _MISSING = (
        " FROM chunks c LEFT JOIN chunk_embeddings e ON e.chunk_id = c.id AND e.model = ? WHERE e.chunk_id IS NULL"
    )

    def _count_missing(self, model: str) -> int:
        with self._db.read() as conn:
            return conn.execute(f"SELECT count(*){self._MISSING}", (model,)).fetchone()[0]

    async def _embed_missing(self, model: str) -> None:
        def load() -> list[sqlite3.Row]:
            with self._db.read() as conn:
                return conn.execute(
                    f"SELECT c.id, c.heading, c.text{self._MISSING} ORDER BY c.id DESC LIMIT 4", (model,)
                ).fetchall()

        def save(rows: list[sqlite3.Row], vectors: np.ndarray) -> None:
            with self._db.write() as conn:
                conn.executemany(
                    # The document may have been deleted while its vectors were computed.
                    "INSERT OR REPLACE INTO chunk_embeddings SELECT id, ?, ?, ? FROM chunks WHERE id = ?",
                    [(model, vectors.shape[1], v.tobytes(), r["id"]) for r, v in zip(rows, vectors, strict=True)],
                )

        # Small batches, so that a question gets its turn between them. Read again for every batch: passages saved
        # meanwhile are included, deleted ones are not.
        while rows := await asyncio.to_thread(load):
            vectors = await self._embedder.embed(model, [f"{r['heading']}\n{r['text']}".strip() for r in rows])
            await asyncio.to_thread(save, rows, vectors)

    # ---- managing -----------------------------------------------------------------------------------

    _INFO = (
        "SELECT d.id, d.kind, d.title, d.url, d.file_path, d.page_count, d.ocr_needed, d.created_at, d.updated_at,"
        " d.metadata, (SELECT count(*) FROM chunks c WHERE c.document_id = d.id) AS chunk_count FROM documents d"
    )

    def info(self, document_id: str) -> DocumentInfo:
        with self._db.read() as conn:
            row = conn.execute(f"{self._INFO} WHERE d.id = ?", (document_id,)).fetchone()
        if row is None:
            raise NotFound("This document is not in the library.")
        return DocumentInfo(**{**dict(row), "metadata": json.loads(row["metadata"])})

    def detail(self, document_id: str) -> DocumentDetail:
        info = self.info(document_id)
        with self._db.read() as conn:
            row = conn.execute("SELECT content FROM documents WHERE id = ?", (document_id,)).fetchone()
        return DocumentDetail(**info.model_dump(), content=row["content"])

    def list(self, kind: str | None = None, limit: int = 200, offset: int = 0) -> list[DocumentInfo]:
        with self._db.read() as conn:
            rows = conn.execute(
                f"{self._INFO} WHERE :kind IS NULL OR d.kind = :kind"
                " ORDER BY d.updated_at DESC LIMIT :limit OFFSET :offset",
                {"kind": kind, "limit": limit, "offset": offset},
            ).fetchall()
        return [DocumentInfo(**{**dict(r), "metadata": json.loads(r["metadata"])}) for r in rows]

    def delete(self, document_id: str | None) -> int:
        """Delete one document, or everything if None, including stored files nobody else uses."""
        with self._db.write() as conn:
            where, args = ("WHERE id = ?", (document_id,)) if document_id else ("", ())
            files = {r["file_path"] for r in conn.execute(f"SELECT file_path FROM documents {where}", args)}  # noqa: S608
            count = conn.execute(f"DELETE FROM documents {where}", args).rowcount  # noqa: S608
            files -= {r["file_path"] for r in conn.execute("SELECT file_path FROM documents")}
        folder = (self._settings.data_dir / "files").resolve()
        for name in files - {""}:
            path = Path(name).resolve()
            if path.parent == folder:
                path.unlink(missing_ok=True)
        return count

    def blocks(self, document_id: str) -> list[Block]:
        with self._db.read() as conn:
            rows = conn.execute(
                "SELECT text, heading, page_number FROM chunks WHERE document_id = ? ORDER BY ordinal", (document_id,)
            ).fetchall()
        return [Block(r["text"], r["heading"], r["page_number"]) for r in rows]

    # ---- finding ------------------------------------------------------------------------------------

    def _match(
        self, expression: str, kinds: Sequence[str], documents: Sequence[str], limit: int
    ) -> list[tuple[Passage, str]]:
        if not expression:
            return []
        with self._db.read() as conn:
            rows = conn.execute(
                "SELECT c.id, c.document_id, c.heading, c.page_number, c.text, d.kind, d.title, d.url,"
                " bm25(chunks_fts, 4.0, 2.0, 2.0, 1.0) AS rank,"
                " snippet(chunks_fts, 3, '', '', '…', 28) AS snippet"
                " FROM chunks_fts JOIN chunks c ON c.id = chunks_fts.rowid JOIN documents d ON d.id = c.document_id"
                " WHERE chunks_fts MATCH :q"
                " AND (:kinds = '[]' OR d.kind IN (SELECT value FROM json_each(:kinds)))"
                " AND (:docs = '[]' OR d.id IN (SELECT value FROM json_each(:docs)))"
                " ORDER BY rank LIMIT :limit",
                {
                    "q": expression,
                    "kinds": json.dumps(list(kinds)),
                    "docs": json.dumps(list(documents)),
                    "limit": limit,
                },
            ).fetchall()
        return [(_passage(r, -r["rank"]), r["snippet"]) for r in rows]

    def _nearest(self, vector: np.ndarray, model: str, documents: Sequence[str], limit: int) -> list[Passage]:
        with self._db.read() as conn:
            rows = conn.execute(
                "SELECT e.chunk_id, e.vector FROM chunk_embeddings e JOIN chunks c ON c.id = e.chunk_id"
                " WHERE e.model = :model AND e.dimension = :dim"
                " AND (:docs = '[]' OR c.document_id IN (SELECT value FROM json_each(:docs)))",
                {"model": model, "dim": int(vector.shape[0]), "docs": json.dumps(list(documents))},
            ).fetchall()
            if not rows:
                return []
            matrix = np.frombuffer(b"".join(r["vector"] for r in rows), dtype=np.float32).reshape(len(rows), -1)
            similarity = matrix @ vector
            best = np.argsort(-similarity)[:limit]
            scores = {rows[i]["chunk_id"]: float(similarity[i]) for i in best}
            found = conn.execute(
                "SELECT c.id, c.document_id, c.heading, c.page_number, c.text, d.kind, d.title, d.url"
                " FROM chunks c JOIN documents d ON d.id = c.document_id"
                " WHERE c.id IN (SELECT value FROM json_each(?))",
                (json.dumps(list(scores)),),
            ).fetchall()
        return sorted((_passage(r, scores[r["id"]]) for r in found), key=lambda p: -p.score)

    async def search(
        self, query: str, *, field: str, mode: str, kinds: Sequence[str], limit: int, embedding_model: str
    ) -> SearchResponse:
        warnings: list[str] = []

        def keyword() -> list[tuple[Passage, str]]:
            wide = limit * 6 if mode == "keyword" else limit
            hits = self._match(fts_query(query, field), kinds, (), wide)
            return hits or self._match(fts_query(query, field, any_term=True), kinds, (), wide)

        pairs = await asyncio.to_thread(keyword)
        semantic = False
        if mode == "passage" and embedding_model and field in ("all", "content"):
            try:
                vector = (await self._embedder.embed(embedding_model, [query], query=True))[0]
                near = await asyncio.to_thread(self._nearest, vector, embedding_model, (), limit * 2)
                near = [p for p in near if p.score >= MIN_SIMILARITY and (not kinds or p.kind in kinds)]
                snippets = {p.chunk_id: s for p, s in pairs}
                merged = _fuse([p for p, _ in pairs], near)
                pairs = [(p, snippets.get(p.chunk_id) or _snippet(p.text)) for p in merged]
                semantic = True
            except AppError as exc:
                warnings.append(f"Keyword results only: {exc.message}")
        hits: list[SearchHit] = []
        seen: set[str] = set()
        for passage, snippet in pairs:
            if mode == "keyword":  # one entry per document
                if passage.document_id in seen:
                    continue
                seen.add(passage.document_id)
            hits.append(
                SearchHit(
                    document_id=passage.document_id,
                    chunk_id=passage.chunk_id,
                    kind=passage.kind,
                    title=passage.title,
                    url=passage.url,
                    heading=passage.heading,
                    page=passage.page,
                    snippet=" ".join(snippet.split()),
                    score=round(passage.score, 4),
                )
            )
        return SearchResponse(hits=hits[:limit], semantic=semantic, warnings=warnings)

    async def retrieve(
        self, question: str, *, documents: Sequence[str], top_k: int, embedding_model: str
    ) -> tuple[list[Passage], list[str]]:
        """Passages that plausibly answer the question. An empty list means the library does not cover it."""
        warnings: list[str] = []
        words = " ".join(content_terms_raw(question)) or question
        lexical = [
            p
            for p, _ in await asyncio.to_thread(self._match, fts_query(words, any_term=True), (), documents, 40)
            if coverage(question, f"{p.title} {p.heading} {p.text}") >= MIN_COVERAGE
        ]
        near: list[Passage] = []
        if embedding_model:
            try:
                missing = await self.index_meaning(embedding_model, QUESTION_WAIT)
                if missing:
                    warnings.append(f"Search by meaning is still being prepared for {missing} passages of the library.")
                vector = (await self._embedder.embed(embedding_model, [question], query=True))[0]
                near = await asyncio.to_thread(self._nearest, vector, embedding_model, documents, 40)
                near = [p for p in near if p.score >= MIN_SIMILARITY]
            except AppError as exc:
                warnings.append(f"Keyword retrieval only: {exc.message}")
        return _fuse(lexical, near)[:top_k], warnings


def content_terms_raw(question: str) -> list[str]:
    """The question's words without stopwords, unstemmed: FTS5 applies its own stemmer."""
    return [w for w in _WORD.findall(question) if content_terms(w)]


def _passage(row: sqlite3.Row, score: float) -> Passage:
    return Passage(
        row["id"],
        row["document_id"],
        row["kind"],
        row["title"],
        row["url"],
        row["heading"],
        row["page_number"],
        row["text"],
        score,
    )


def _snippet(text: str) -> str:
    flat = " ".join(text.split())
    return flat[:200] + ("…" if len(flat) > 200 else "")


def _fuse(*rankings: Sequence[Passage]) -> list[Passage]:
    """Reciprocal rank fusion: BM25 and cosine scores are not comparable, ranks are."""
    scores: dict[int, float] = {}
    passages: dict[int, Passage] = {}
    for ranking in rankings:
        for rank, passage in enumerate(ranking):
            scores[passage.chunk_id] = scores.get(passage.chunk_id, 0.0) + 1 / (_RRF_K + rank + 1)
            passages.setdefault(passage.chunk_id, passage)
    return [passages[i] for i in sorted(scores, key=lambda i: -scores[i])]
