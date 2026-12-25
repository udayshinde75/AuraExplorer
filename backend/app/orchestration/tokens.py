"""Token estimation without a tokenizer.

Tokenizers differ between models and none is available for an arbitrary local one, so this estimates
on the high side: a budget that is slightly under-used is harmless, an overflowing one truncates silently.
"""

from __future__ import annotations

import math
import re

_WORDISH = re.compile(r"[A-Za-z]+|\d|[^\sA-Za-z\d]")


def estimate_tokens(text: str) -> int:
    total = 0.0
    for match in _WORDISH.finditer(text):
        piece = match.group()
        if piece[0].isascii():
            total += 1 + max(0, len(piece) - 6) / 5 if piece.isalpha() else 0.9
        else:
            total += 1.1  # CJK and other scripts: about one token per character
    return math.ceil(total)


def truncate_to_tokens(text: str, limit: int) -> str:
    """Longest prefix within the limit, cut at a sentence or word boundary."""
    if limit <= 0:
        return ""
    if estimate_tokens(text) <= limit:
        return text
    low, high = 0, len(text)
    while low < high:
        middle = (low + high + 1) // 2
        if estimate_tokens(text[:middle]) <= limit:
            low = middle
        else:
            high = middle - 1
    cut = text[:low]
    boundary = max(cut.rfind(". "), cut.rfind("\n"), cut.rfind("? "), cut.rfind("! "))
    if boundary < low * 0.6:
        boundary = cut.rfind(" ")
    return (cut[: boundary + 1] if boundary > 0 else cut).rstrip()
