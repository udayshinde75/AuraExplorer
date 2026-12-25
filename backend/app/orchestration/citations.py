"""Checks a finished answer against the sources it was given."""

from __future__ import annotations

import re
from collections.abc import Callable, Iterable, Sequence
from dataclasses import dataclass, field

from ..rag.lexical import content_terms, terms
from .context import Source

_CODE = re.compile(r"(```.*?(?:```|\Z)|`[^`\n]+`)", re.DOTALL)
_MARK = re.compile(r"[ \t]?\[((?:source\s*)?\d{1,3}(?:\s*[,;]\s*(?:source\s*)?\d{1,3})*)\](?!\()", re.IGNORECASE)
_LINK = re.compile(r"\[([^\]\n]+)\]\((https?://[^)\s]+)\)")
_URL = re.compile(r"(?<![(\[<\w])https?://[^\s)\]>\"']+")
_ECHO = re.compile(r"<<\s*(?:END\s+)?SOURCE[^>\n]*(?:>>|$)", re.IGNORECASE | re.MULTILINE)
_SENTENCE_END = re.compile(r"(?<=[.!?])\s+|\n+")
_WEAK_BELOW = 0.2


@dataclass
class CheckedAnswer:
    text: str
    cited: list[int] = field(default_factory=list)
    weak: list[int] = field(default_factory=list)
    removed: int = 0


def _outside_code(text: str, change: Callable[[str], str]) -> str:
    parts = _CODE.split(text)
    return "".join(p if i % 2 else change(p) for i, p in enumerate(parts))


def _ids(group: str) -> list[int]:
    return [int(n) for n in re.findall(r"\d+", group)]


def check_answer(text: str, sources: Sequence[Source], trusted_text: Iterable[str] = ()) -> CheckedAnswer:
    """Remove citations and links that match no source, and find citations the passage hardly supports."""
    if not sources:
        return CheckedAnswer(text.strip())
    text = _ECHO.sub("", text)  # small models sometimes repeat the source delimiters
    by_id = {s.id: s for s in sources}
    known = " ".join([*(s.url for s in sources), *(s.text for s in sources), *trusted_text])
    cited: list[int] = []
    removed = 0

    def fix_marks(part: str) -> str:
        def replace(match: re.Match[str]) -> str:
            nonlocal removed
            ids = _ids(match.group(1))
            good = [i for i in ids if i in by_id]
            removed += len(ids) - len(good)
            for i in good:
                if i not in cited:
                    cited.append(i)
            lead = " " if match.group().startswith((" ", "\t")) else ""
            return lead + "".join(f"[{i}]" for i in good) if good else ""

        return _MARK.sub(replace, part)

    def fix_links(part: str) -> str:
        nonlocal removed

        def link(match: re.Match[str]) -> str:
            nonlocal removed
            if match.group(2).rstrip("/.,") in known:
                return match.group()
            removed += 1
            return f"{match.group(1)} (link removed: not in the sources)"

        def bare(match: re.Match[str]) -> str:
            nonlocal removed
            if match.group().rstrip("/.,;:") in known:
                return match.group()
            removed += 1
            return "(link removed: not in the sources)"

        return _URL.sub(bare, _LINK.sub(link, part))

    checked = _outside_code(text, lambda part: fix_links(fix_marks(part))).strip()
    return CheckedAnswer(checked, cited, _weak_citations(checked, by_id), removed)


def _weak_citations(text: str, by_id: dict[int, Source]) -> list[int]:
    """A cheap lexical check, not proof either way: it flags ids whose every use looks unsupported."""
    best: dict[int, float] = {}
    vocabulary = {i: set(terms(f"{s.title} {s.heading} {s.text}")) for i, s in by_id.items()}
    for sentence in _SENTENCE_END.split(_CODE.sub(" ", text)):
        ids = [i for m in _MARK.finditer(sentence) for i in _ids(m.group(1))]
        if not ids:
            continue
        words = set(content_terms(_MARK.sub(" ", sentence)))
        for i in ids:
            score = len(words & vocabulary[i]) / len(words) if words else 1.0
            best[i] = max(best.get(i, 0.0), score)
    return sorted(i for i, score in best.items() if score < _WEAK_BELOW)
