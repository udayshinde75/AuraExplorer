"""Builds a bounded set of numbered sources from page content."""

from __future__ import annotations

import hashlib
import json
from collections import OrderedDict
from collections.abc import Sequence
from dataclasses import dataclass, field

from ..api.schemas import ContextInfo, PageContent, SourceRef
from ..rag.chunking import Block, Chunk, chunk_blocks
from ..rag.lexical import bm25_scores
from .html_cleaner import prepare_page
from .tokens import estimate_tokens, truncate_to_tokens

SOURCE_OVERHEAD = 40  # tokens of delimiter and attributes around each source


@dataclass(frozen=True)
class Source:
    id: int
    title: str
    url: str
    text: str
    heading: str = ""
    page: int | None = None
    document_id: str | None = None

    def ref(self) -> SourceRef:
        excerpt = " ".join(self.text.split())
        return SourceRef(
            id=self.id,
            title=self.title,
            url=self.url,
            heading=self.heading,
            page=self.page,
            document_id=self.document_id,
            excerpt=excerpt[:280] + ("…" if len(excerpt) > 280 else ""),
        )


@dataclass
class ContextBundle:
    sources: list[Source] = field(default_factory=list)
    truncated: bool = False
    coverage: float = 1.0
    page_hash: str | None = None

    @property
    def tokens(self) -> int:
        return sum(estimate_tokens(s.text) + SOURCE_OVERHEAD for s in self.sources)

    def info(self) -> ContextInfo:
        return ContextInfo(
            page_hash=self.page_hash,
            tokens=self.tokens,
            truncated=self.truncated,
            coverage=round(self.coverage, 3),
        )


def page_hash(page: PageContent) -> str:
    data = json.dumps(page.model_dump(exclude={"selection"}), sort_keys=True, ensure_ascii=False)
    return hashlib.sha256(data.encode()).hexdigest()[:32]


def page_blocks(page: PageContent) -> list[Block]:
    blocks = [Block(s.text, s.heading) for s in page.sections if s.text.strip()]
    if not blocks and page.description:
        blocks = [Block(page.description)]
    return blocks


def select_chunks(chunks: Sequence[Chunk], query: str, budget: int) -> list[Chunk]:
    """Keep everything if it fits. Otherwise the opening plus the best matches, in document order."""
    cost = [c.tokens + SOURCE_OVERHEAD for c in chunks]
    if sum(cost) <= budget:
        return list(chunks)
    scores = bm25_scores(query, [f"{c.heading}\n{c.heading}\n{c.text}" for c in chunks])
    ranked = sorted(range(len(chunks)), key=lambda i: (-scores[i], i))
    order = [0, *(i for i in ranked if i != 0)] if chunks else []
    chosen: set[int] = set()
    used = 0
    for i in order:
        if used + cost[i] <= budget:
            chosen.add(i)
            used += cost[i]
    return [chunks[i] for i in sorted(chosen)]


def build_page_context(
    page: PageContent, query: str, budget: int, *, first_id: int = 1, selection_only: bool = False
) -> ContextBundle:
    """`page` must already have been through prepare_page()."""
    sources: list[Source] = []
    remaining = budget
    truncated = page.truncated

    if page.selection:
        share = remaining if selection_only else remaining // 2
        text = truncate_to_tokens(page.selection, max(share - SOURCE_OVERHEAD, 0))
        if text:
            sources.append(Source(first_id, page.title, page.url, text, heading="Selected text"))
            remaining -= estimate_tokens(text) + SOURCE_OVERHEAD
            truncated = truncated or len(text) < len(page.selection)
    if selection_only:
        return ContextBundle(sources, truncated)

    # Chunk size follows the budget so that a small window still holds several different passages.
    chunks = chunk_blocks(page_blocks(page), max_tokens=min(420, max(120, budget // 5)), overlap_tokens=0)
    picked = select_chunks(chunks, query, remaining)
    for chunk in picked:
        sources.append(Source(first_id + len(sources), page.title, page.url, chunk.text, chunk.heading, chunk.page))
    total = sum(c.tokens for c in chunks) or 1
    share = sum(c.tokens for c in picked) / total
    return ContextBundle(sources, truncated or len(picked) < len(chunks), share)


class PageCache:
    """Pages already sent by the browser, so follow-ups refer to them by hash instead of resending."""

    def __init__(self, capacity: int = 32):
        self._capacity = capacity
        self._pages: OrderedDict[str, PageContent] = OrderedDict()

    def put(self, page: PageContent) -> tuple[str, PageContent]:
        prepared = prepare_page(page)
        key = page_hash(prepared)
        self._pages[key] = prepared.model_copy(update={"selection": ""})
        self._pages.move_to_end(key)
        while len(self._pages) > self._capacity:
            self._pages.popitem(last=False)
        return key, prepared

    def get(self, key: str) -> PageContent | None:
        page = self._pages.get(key)
        if page is not None:
            self._pages.move_to_end(key)
        return page

    def clear(self) -> None:
        self._pages.clear()
