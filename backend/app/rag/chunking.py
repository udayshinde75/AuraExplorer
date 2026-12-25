"""Splits text into passages that keep their heading and page number."""

from __future__ import annotations

import re
from collections.abc import Iterable, Iterator
from dataclasses import dataclass

from ..orchestration.tokens import estimate_tokens, truncate_to_tokens


@dataclass(frozen=True)
class Block:
    """Input unit: a web page section or a PDF page."""

    text: str
    heading: str = ""
    page: int | None = None


@dataclass(frozen=True)
class Chunk:
    ordinal: int
    text: str
    heading: str
    page: int | None
    tokens: int


_SENTENCE = re.compile(r"(?<=[.!?])\s+(?=[A-Z0-9\"'(\[])|\n+")


def _pieces(text: str, limit: int) -> Iterator[str]:
    """Paragraphs, then sentences, then hard cuts, each within the limit. Code blocks stay together."""
    for part in re.split(r"(```.*?```)", text, flags=re.DOTALL):
        if not part.strip():
            continue
        if part.startswith("```") and estimate_tokens(part) <= limit:
            yield part
            continue
        for paragraph in part.split("\n"):
            paragraph = paragraph.strip()
            if not paragraph:
                continue
            if estimate_tokens(paragraph) <= limit:
                yield paragraph
                continue
            for sentence in _SENTENCE.split(paragraph):
                while sentence and estimate_tokens(sentence) > limit:
                    head = truncate_to_tokens(sentence, limit) or sentence[: limit * 2]
                    yield head
                    sentence = sentence[len(head) :].lstrip()
                if sentence:
                    yield sentence


def chunk_blocks(blocks: Iterable[Block], max_tokens: int = 320, overlap_tokens: int = 40) -> list[Chunk]:
    """Chunks never span two pages or two headings, so each has one exact citation."""
    chunks: list[Chunk] = []

    def add(parts: list[str], block: Block) -> None:
        text = "\n".join(parts).strip()
        if text:
            chunks.append(Chunk(len(chunks), text, block.heading, block.page, estimate_tokens(text)))

    for block in blocks:
        current: list[str] = []
        used = 0
        fresh = False
        for piece in _pieces(block.text, max_tokens):
            size = estimate_tokens(piece)
            if current and used + size > max_tokens:
                add(current, block)
                tail = current[-1]
                keep = not tail.startswith("```") and estimate_tokens(tail) <= overlap_tokens
                current = [tail] if keep and estimate_tokens(tail) + size <= max_tokens else []
                used = sum(estimate_tokens(p) for p in current)
            current.append(piece)
            used += size
            fresh = True
        if fresh:
            add(current, block)
    return chunks
