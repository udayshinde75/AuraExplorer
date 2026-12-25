"""Resolves follow-up references such as "the second point" against the previous answer."""

from __future__ import annotations

import re

_ORDINALS = {
    "first": 1, "1st": 1, "second": 2, "2nd": 2, "third": 3, "3rd": 3, "fourth": 4, "4th": 4, "fifth": 5,
    "5th": 5, "sixth": 6, "6th": 6, "seventh": 7, "7th": 7, "eighth": 8, "8th": 8, "ninth": 9, "9th": 9,
    "tenth": 10, "10th": 10, "last": -1, "final": -1,
}  # fmt: skip
_NOUN = (
    r"(?:key\s+)?(?:point|item|one|reason|step|bullet|finding|term|advantage|disadvantage|pro|con|benefit|"
    r"drawback|argument|example|option|method|approach|idea|topic)s?"
)
_ORDINAL_REF = re.compile(rf"\b({'|'.join(_ORDINALS)})\s+{_NOUN}\b", re.IGNORECASE)
_NUMBER_REF = re.compile(rf"(?:\b{_NOUN}\s+(?:number\s+|no\.?\s*|#)?|\bnumber\s+|#)(\d{{1,2}})\b", re.IGNORECASE)
_ITEM = re.compile(r"^\s{0,3}(?:[-*•]|\d{1,2}[.)])\s+(.*)$")
_PRONOUN = re.compile(r"\b(it|its|that|this|these|those|they|them|the same|more detail|elaborate|go on|why)\b", re.I)


def list_items(answer: str) -> list[str]:
    items: list[str] = []
    for line in answer.split("\n"):
        if match := _ITEM.match(line):
            items.append(match.group(1).strip())
        elif items and line.startswith(("   ", "\t")) and line.strip():
            items[-1] += " " + line.strip()
    return items


def resolve_reference(question: str, previous_answer: str) -> str | None:
    """The list item of the previous answer that the question points at, if that is unambiguous."""
    items = list_items(previous_answer)
    if not items:
        return None
    if match := _ORDINAL_REF.search(question):
        index = _ORDINALS[match.group(1).lower()]
    elif match := _NUMBER_REF.search(question):
        index = int(match.group(1))
    else:
        return None
    if index == -1:
        return items[-1]
    return items[index - 1] if 1 <= index <= len(items) else None


def retrieval_query(question: str, previous_question: str, reference: str | None) -> str:
    """What to look for in the page. A bare "why is that?" carries no search terms of its own."""
    if reference:
        plain = re.sub(r"\[[\d, ]+\]", "", reference)
        return f"{question}\n{plain}"
    if previous_question and (len(question.split()) <= 4 or _PRONOUN.search(question)):
        return f"{question}\n{previous_question}"
    return question
