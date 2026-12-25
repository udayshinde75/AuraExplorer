"""The comparison part of a research report.

Small models garble tables written as free text, and when they see all sources at once they copy one source's
statement into every column. So the work is split: the aspects are chosen from all notes, then each column is filled
in by a call that sees the notes on one source only, and the summary is written from the finished table. The Markdown
is written here, which ties every table cell to its source without depending on the model.

Ollama generates the keys of a schema in alphabetical order. They are named so that the model compares first and
concludes last. Lengths are limited so that no reply can reach the output limit before it is complete.
"""

from __future__ import annotations

import json
import re
from collections.abc import Mapping, Sequence
from typing import Any

from ..rag.lexical import content_terms, terms
from .context import Source

_EMPTY = "not stated"
_REMOVED = "—"


MAX_ASPECTS = 5


def _object(properties: dict[str, Any]) -> dict[str, Any]:
    return {"type": "object", "properties": properties, "required": list(properties)}


def aspects_schema() -> dict[str, Any]:
    name = {"type": "string", "maxLength": 40}
    return _object({"aspects": {"type": "array", "items": name, "minItems": 3, "maxItems": MAX_ASPECTS}})


def column_schema(aspects: Sequence[str]) -> dict[str, Any]:
    return _object({f"aspect_{i}": {"type": "string", "maxLength": 220} for i in range(1, len(aspects) + 1)})


def summary_schema(source_ids: Sequence[int]) -> dict[str, Any]:
    ids = {"type": "array", "items": {"type": "integer", "enum": list(source_ids)}, "maxItems": len(source_ids)}
    points = {"type": "array", "items": _object({"text": {"type": "string", "maxLength": 220}, "sources": ids})}
    final = {"type": "string", "maxLength": 500}
    return _object({"common": {**points, "maxItems": 3}, "differences": {**points, "maxItems": 3}, "final": final})


def read_aspects(reply: str) -> list[str]:
    names = parse_object(reply).get("aspects")
    cleaned = [_clean(n, 50) for n in names] if isinstance(names, list) else []
    return list({n.lower(): n for n in cleaned if n}.values())[:MAX_ASPECTS]


def read_column(column: Mapping[str, Any], aspects: Sequence[str]) -> list[str]:
    """One cell per aspect. '' for a cell that only repeats the aspect or another cell of this column."""
    cells: list[str] = []
    for i, aspect in enumerate(aspects, 1):
        text = _clean(column.get(f"aspect_{i}"))
        label, colon, rest = text.partition(":")
        if set(content_terms(label)) & set(content_terms(aspect)) and len(label) <= 40 and (colon or label == aspect):
            text = rest.strip()  # "Cost of memory: It is high." or just "Cost"
        text = text[:1].upper() + text[1:]
        cells.append("" if text in cells else text)
    return cells


def table_as_text(rows: Sequence[Mapping[str, Any]], source_ids: Sequence[int]) -> str:
    """The finished table as the model reads it for the summary."""
    parts = []
    for row in rows:
        cells = [f"[{i}] {text}" for i in source_ids if _says_something(text := _clean(row.get(f"source_{i}")))]
        parts.append("\n".join([f"{row['aspect']}:", *cells]))
    return "\n\n".join(parts)


def _clean(value: Any, limit: int = 400) -> str:
    text = re.sub(r"\s*\[\d+\]", "", value) if isinstance(value, str) else ""
    text = " ".join(text.replace("|", "/").split()).lstrip("#>*- ")
    return text[:limit].rstrip()


_MARKER = re.compile(r"\[(\d+(?:\s*,\s*\d+)*)\]|\bsource_(\d+)\b", re.IGNORECASE)


def _with_markers(value: Any, known: set[int], limit: int = 400) -> str:
    """Like _clean, but "source [1] says" keeps its marker: without it the sentence means nothing.

    '' if a sentence is about a source that does not exist.
    """
    text = value if isinstance(value, str) else ""
    # What stands at the end is cited by _points.
    text = re.sub(r"(?:\s*\[\d+(?:\s*,\s*\d+)*\])+\s*([.!]?)\s*$", r"\1", text)
    kept = []
    for sentence in re.split(r"(?<=[.!?])\s+", text):
        named = {int(n) for m in _MARKER.finditer(sentence) for n in re.findall(r"\d+", m.group())}
        if named <= known:
            kept.append(_MARKER.sub(lambda m: "".join(f"[{n}]" for n in re.findall(r"\d+", m.group())), sentence))
    text = " ".join(" ".join(kept).replace("|", "/").split()).lstrip("#>*- ")
    return text[:limit].rstrip()


def about_missing_text(text: str) -> bool:
    """True for remarks such as "The article does not provide details about other articles"."""
    return bool(_NOTHING_SAID.match(text.strip()))


_NOTHING_SAID = re.compile(
    r"(?:the|this) (?:(?:provided|given) )?(?:article|source|page|text|document|author)s?(?: material| text)? "
    r"(?:do not|does not|doesn't|did not) (?:\w+ ){0,2}?"
    r"(?:mention|state|provide|discuss|contain|specify|address|give|compare)\b"
    r"|no (?:\w+ )?(?:information|details?|mention|notes?)\b",
    re.IGNORECASE,
)


def parse_object(reply: str) -> dict[str, Any]:
    """The JSON object in the reply. If the output was cut off, everything up to the last complete item."""
    start = reply.find("{")
    text = reply[start:] if start >= 0 else ""
    open_brackets: list[str] = []
    candidates: list[str] = []  # valid objects, if closed at this point
    in_string = escaped = False
    for i, c in enumerate(text):
        if in_string:
            in_string, escaped = c != '"' or escaped, c == "\\" and not escaped
        elif c == '"':
            in_string = True
        elif c in "{[":
            open_brackets.append("}" if c == "{" else "]")
        elif c in "}]" and open_brackets:
            open_brackets.pop()
            candidates.append(text[: i + 1] + "".join(reversed(open_brackets)))
            if not open_brackets:
                break
    for candidate in reversed(candidates[-20:]):
        try:
            value = json.loads(candidate)
        except json.JSONDecodeError:
            continue
        return value if isinstance(value, dict) else {}
    return {}


def _items(value: Any) -> list[dict[str, Any]]:
    return [v for v in value if isinstance(v, dict)] if isinstance(value, list) else []


def _says_something(cell: str) -> bool:
    return bool(cell) and cell != _REMOVED and cell.lower().rstrip(".") != _EMPTY and not about_missing_text(cell)


def _supports(vocabulary: set[str], text: str, share: float) -> bool:
    """A cheap lexical check: this share of the words that carry meaning occurs in the source."""
    words = set(content_terms(text))
    return not words or len(words & vocabulary) >= len(words) * share


def _points(value: Any, vocabulary: dict[int, set[str]], minimum: int) -> list[str]:
    lines = []
    for item in _items(value):
        text = _with_markers(item.get("text"), set(vocabulary))
        listed = item.get("sources")
        known = {i for i in listed if isinstance(i, int) and i in vocabulary} if isinstance(listed, list) else set()
        # Small models like to name every source. A statement about agreement needs two sources that really
        # say it, otherwise it is dropped.
        cited = sorted(i for i in known if _supports(vocabulary[i], text, 0.75 if minimum > 1 else 0.5))
        if text and len(cited) >= minimum:
            lines.append(f"- {text} " + "".join(f"[{i}]" for i in cited if f"[{i}]" not in text))
    return lines


def _sentences(text: str) -> list[str]:
    """Without the last one if it was cut off by the length limit."""
    sentences = re.split(r"(?<=[.!?])\s+", text.strip())
    return sentences if len(sentences) < 2 or re.search(r"[.!?][\"')\]]*$", sentences[-1]) else sentences[:-1]


def _attributed_rightly(sentence: str, vocabulary: dict[int, set[str]]) -> bool:
    """A sentence such as "[2] and [3] both mention…" needs support in each source it names."""
    named = {int(n) for n in re.findall(r"\[(\d+)\]", sentence)}
    plain = re.sub(r"\b[Ss]ources?\b|\[\d+\]", " ", sentence)
    return all(_supports(vocabulary[i], plain, 0.5) for i in named if i in vocabulary)


def render_comparison(data: Mapping[str, Any], sources: Sequence[Source], notes: Mapping[int, str]) -> str:
    """Markdown for `aspects` (rows), `common`, `differences` and `final`, or '' if there is nothing usable in it.

    Statements are checked against the text of a source and the notes on it. The notes matter when the source is
    written in another language than the answer.
    """
    vocabulary = {s.id: set(terms(f"{s.title} {s.text} {notes.get(s.id, '')}")) for s in sources}
    rows = []
    for row in _items(data.get("aspects")):
        aspect = _clean(row.get("aspect"), 80)
        cells = [(s.id, _clean(row.get(f"source_{s.id}"))) for s in sources]
        # Not offered to the model as an answer, because small ones then fill the table with it. What a source
        # does not support is taken out here instead.
        cells = [
            (i, text if not _says_something(text) or _supports(vocabulary[i], text, 0.4) else _REMOVED)
            for i, text in cells
        ]
        if aspect and any(_says_something(text) for _, text in cells):
            shown = [
                f"{text} [{i}]" if _says_something(text) else text if text == _REMOVED else _EMPTY for i, text in cells
            ]
            rows.append(f"| {aspect} | " + " | ".join(shown) + " |")
    if not rows:
        return ""
    head = " | ".join(f"[{s.id}] {_clean(s.title, 40)}" for s in sources)
    parts = ["## Comparison", f"| Aspect | {head} |", "|" + "---|" * (len(sources) + 1), *rows]
    for title, key, minimum in (("Agreements", "common", 2), ("Differences", "differences", 1)):
        lines = _points(data.get(key), vocabulary, minimum)
        if lines:
            parts += ["", f"## {title}", *lines]
    conclusion = _with_markers(data.get("final"), set(vocabulary), 1200)
    conclusion = re.sub(r"^interpretation:\s*", "", conclusion, flags=re.IGNORECASE)
    conclusion = " ".join(s for s in _sentences(conclusion) if _attributed_rightly(s, vocabulary))
    if conclusion:
        parts += ["", "## Conclusion", f"Interpretation: {conclusion}"]
    return "\n".join(line.rstrip() for line in parts)
