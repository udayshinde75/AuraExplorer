"""Small in-memory BM25, used to pick the relevant passages of a page that is not in the library."""

from __future__ import annotations

import math
import re
from collections import Counter
from collections.abc import Sequence

_TOKEN = re.compile(r"[^\W_]+(?:[+#]+)?", re.UNICODE)
STOPWORDS = frozenset(
    """a about above after again all also an and any are as at be because been before being between both but by
    can could did do does doing down during each few for from further give had has have having he her here hers
    him his how i if in into is it its itself just let list make me more most my no nor not of off on once only
    or other our out over own page please same say says she should so some such summarize summary tell than that
    the their them then there these they this those through to too under until up us very was we were what when
    where which while who whom why will with would you your article document website text explain describe
    according mention mentioned""".split()
)


def stem(word: str) -> str:
    for suffix in (
        "ization",
        "ations",
        "ation",
        "ingly",
        "ments",
        "ment",
        "ness",
        "ies",
        "ing",
        "ed",
        "es",
        "s",
    ):
        if word.endswith(suffix) and len(word) - len(suffix) >= 3:
            return word[: -len(suffix)] + ("y" if suffix == "ies" else "")
    return word


def terms(text: str) -> list[str]:
    return [stem(w) for w in _TOKEN.findall(text.lower())]


def content_terms(text: str) -> list[str]:
    return [stem(w) for w in _TOKEN.findall(text.lower()) if w not in STOPWORDS and (len(w) > 1 or w in "cr")]


def bm25_scores(query: str, documents: Sequence[str], k1: float = 1.4, b: float = 0.6) -> list[float]:
    wanted = set(content_terms(query))
    if not wanted or not documents:
        return [0.0] * len(documents)
    counts = [Counter(terms(d)) for d in documents]
    lengths = [sum(c.values()) or 1 for c in counts]
    average = sum(lengths) / len(lengths)
    scores = [0.0] * len(documents)
    for term in wanted:
        frequency = sum(1 for c in counts if term in c)
        if not frequency:
            continue
        idf = math.log(1 + (len(documents) - frequency + 0.5) / (frequency + 0.5))
        for i, count in enumerate(counts):
            tf = count[term]
            if tf:
                scores[i] += idf * tf * (k1 + 1) / (tf + k1 * (1 - b + b * lengths[i] / average))
    return scores


def same_language(text: str, source: str) -> bool:
    """Whether comparing words makes sense. False when in doubt: both have to be English, judged by common words."""
    common = {w for w in _TOKEN.findall(text.lower()) if w in STOPWORDS}
    return len(common) >= 4 and len(common & set(_TOKEN.findall(source.lower()))) >= 0.5 * len(common)


def coverage(query: str, text: str) -> float:
    """Share of the query's content words that occur in the text."""
    wanted = set(content_terms(query))
    if not wanted:
        return 0.0
    return len(wanted & set(terms(text))) / len(wanted)
