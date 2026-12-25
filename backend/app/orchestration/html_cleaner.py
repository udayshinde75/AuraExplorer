"""Turns raw HTML into clean sections. Fallback for pages where in-page extraction could not run."""

from __future__ import annotations

import re

from bs4 import BeautifulSoup, Comment, NavigableString, Tag

from ..api.schemas import PageContent, Section

_DROP = (
    "script style noscript template svg canvas iframe object embed nav aside footer form button input select "
    "textarea dialog menu"
).split()
_BLOCK = {"p", "li", "pre", "blockquote", "td", "th", "dt", "dd", "figcaption", "caption", "tr"}
_JUNK = re.compile(
    r"(^|[\s_-])(ad|ads|advert\w*|sponsor\w*|promo\w*|cookie\w*|consent|newsletter|subscribe|social|share|"
    r"sidebar|breadcrumbs?|related|popup|modal|banner|toc)($|[\s_-])",
    re.IGNORECASE,
)
_HIDDEN_STYLE = re.compile(
    r"display\s*:\s*none|visibility\s*:\s*hidden|font-size\s*:\s*0(?![.\d])|opacity\s*:\s*0(?![.\d])", re.I
)
_SPACE = re.compile(r"[ \t\r\f\v\u00a0]+")
# Zero-width and bidi control characters: invisible to a reader, usable to smuggle or disguise text.
_INVISIBLE = re.compile("[\u200b-\u200f\u202a-\u202e\u2060-\u2064\u2066-\u206f\ufeff\u00ad\U000e0000-\U000e007f]")
_CONTROL = re.compile(r"[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]")


def normalise_text(text: str) -> str:
    text = _CONTROL.sub("", _INVISIBLE.sub("", text))
    lines = [_SPACE.sub(" ", line).strip() for line in text.split("\n")]
    return re.sub(r"\n{3,}", "\n\n", "\n".join(lines)).strip()


def normalise_code(text: str) -> str:
    text = _CONTROL.sub("", _INVISIBLE.sub("", text)).replace("\t", "    ")
    return "\n".join(line.rstrip() for line in text.split("\n")).strip("\n")


def _is_hidden(tag: Tag) -> bool:
    return (
        tag.has_attr("hidden")
        or tag.get("aria-hidden") == "true"
        or bool(_HIDDEN_STYLE.search(str(tag.get("style", ""))))
    )


def _is_junk(tag: Tag) -> bool:
    if tag.name in ("html", "body", "main", "article"):
        return False
    label = " ".join(tag.get("class") or []) + " " + str(tag.get("id") or "") + " " + str(tag.get("role") or "")
    return bool(_JUNK.search(label)) or tag.get("role") in (
        "navigation",
        "banner",
        "contentinfo",
        "complementary",
    )


def _choose_root(soup: BeautifulSoup) -> Tag:
    body = soup.body or soup
    total = len(body.get_text(" ", strip=True)) or 1
    candidates = soup.select("main, [role=main], article")
    best = max(candidates, key=lambda t: len(t.get_text(" ", strip=True)), default=None)
    # A tiny <article> on a page full of other text is a teaser, not the content.
    if best is not None and len(best.get_text(" ", strip=True)) > 0.3 * total:
        return best
    return body


def clean_html(html: str, url: str = "") -> PageContent:
    soup = BeautifulSoup(html, "html.parser")
    title = normalise_text(soup.title.get_text()) if soup.title else ""
    meta = soup.find("meta", attrs={"name": re.compile("^description$", re.I)}) or soup.find(
        "meta", attrs={"property": "og:description"}
    )
    description = normalise_text(str(meta.get("content", ""))) if isinstance(meta, Tag) else ""
    language = str(soup.html.get("lang", "")) if soup.html else ""

    for comment in soup.find_all(string=lambda s: isinstance(s, Comment)):
        comment.extract()
    for tag in soup.find_all(_DROP):
        tag.decompose()
    for tag in soup.find_all(True):
        if not tag.decomposed and (_is_hidden(tag) or _is_junk(tag)):
            tag.decompose()

    sections: list[Section] = []
    heading, level, buffer = "", 0, []

    def flush() -> None:
        nonlocal buffer
        text = "\n".join(buffer).strip()
        if text or heading:
            sections.append(Section(heading=heading[:1000], level=level, text=text[:400_000]))
        buffer = []

    def emit(text: str) -> None:
        if text := normalise_text(text):
            buffer.append(text)

    def walk(node: Tag) -> None:
        nonlocal heading, level
        inline: list[str] = []

        def flush_inline() -> None:
            if inline:
                emit(re.sub(r"\s+", " ", "".join(inline)))
                inline.clear()

        for child in node.children:
            if isinstance(child, NavigableString):
                inline.append(str(child))
            elif not isinstance(child, Tag):
                continue
            elif re.fullmatch(r"h[1-6]", child.name):
                flush_inline()
                flush()
                heading, level = normalise_text(child.get_text(" ")), int(child.name[1])
            elif child.name == "pre":
                flush_inline()
                if code := normalise_code(child.get_text()):
                    buffer.append("```\n" + code + "\n```")
            elif child.name == "li" and not child.find(["ul", "ol", "p", "pre"]):
                flush_inline()
                emit("- " + re.sub(r"\s+", " ", child.get_text(" ")).strip())
            elif child.name == "tr":
                flush_inline()
                cells = [re.sub(r"\s+", " ", c.get_text(" ")).strip() for c in child.find_all(["td", "th"])]
                emit(" | ".join(cells))
            elif child.name == "br":
                flush_inline()
            elif child.name in _BLOCK and not child.find(["p", "ul", "ol", "pre", "table", "div"]):
                flush_inline()
                emit(re.sub(r"\s+", " ", child.get_text("")))
            elif child.find(True) is None or child.name in _INLINE:
                inline.append(child.get_text(""))
            else:
                flush_inline()
                walk(child)
        flush_inline()

    walk(_choose_root(soup))
    flush()
    return PageContent(
        url=url,
        title=title[:2000],
        description=description[:8000],
        language=language[:64],
        sections=sections[:2000],
    )


_INLINE = {
    "a", "abbr", "b", "bdi", "cite", "code", "data", "del", "dfn", "em", "font", "i", "ins", "kbd", "label",
    "mark", "q", "s", "samp", "small", "span", "strong", "sub", "sup", "time", "u", "var",
}  # fmt: skip


def deduplicate(sections: list[Section]) -> list[Section]:
    """Remove repeated lines (menus, teasers, legal text) and sections left empty by that."""
    seen: set[str] = set()
    result: list[Section] = []
    for section in sections:
        lines: list[str] = []
        in_code = False
        for line in section.text.split("\n"):
            if line.startswith("```"):
                in_code = not in_code
                lines.append(line)
                continue
            key = line.strip().lower()
            if not in_code and len(key) >= 12:
                if key in seen:
                    continue
                seen.add(key)
            lines.append(line)
        text = "\n".join(lines).strip()
        if text or section.heading:
            result.append(section.model_copy(update={"text": text}))
    return result


def prepare_page(page: PageContent) -> PageContent:
    """Normalise whatever the browser sent into clean, deduplicated sections."""
    if not page.sections and page.html:
        cleaned = clean_html(page.html, page.url)
        page = page.model_copy(
            update={
                "title": page.title or cleaned.title,
                "description": page.description or cleaned.description,
                "language": page.language or cleaned.language,
                "sections": cleaned.sections,
            }
        )
    sections = [
        Section(heading=normalise_text(s.heading), level=s.level, text=_normalise_keeping_code(s.text))
        for s in page.sections
    ]
    return page.model_copy(
        update={
            "html": "",
            "title": normalise_text(page.title) or page.url,
            "description": normalise_text(page.description),
            "selection": normalise_text(page.selection),
            "sections": deduplicate(sections),
        }
    )


def _normalise_keeping_code(text: str) -> str:
    parts = re.split(r"(```.*?```)", text, flags=re.DOTALL)
    return "\n".join(
        part for part in (normalise_code(p) if p.startswith("```") else normalise_text(p) for p in parts) if part
    )
