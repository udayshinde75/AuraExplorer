"""PDF import: validation, isolated extraction, and detection of scanned pages."""

from __future__ import annotations

import asyncio
import json
import re
import sys
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path

from ..errors import DocumentError
from ..orchestration.html_cleaner import normalise_text

_BACKEND_ROOT = Path(__file__).resolve().parents[2]
_MESSAGES = {
    "encrypted": "This PDF is password-protected and cannot be read.",
    "too_many_pages": "This PDF has too many pages to import.",
    "too_much_text": "This PDF contains too much text to import.",
    "invalid": "This file is damaged or not a valid PDF.",
}
_MIN_CHARS = 25  # a page with less text than this is treated as having no text layer


@dataclass
class PdfContent:
    pages: list[str]
    metadata: dict[str, str] = field(default_factory=dict)
    pages_without_text: list[int] = field(default_factory=list)

    @property
    def ocr_needed(self) -> bool:
        return bool(self.pages) and len(self.pages_without_text) == len(self.pages)


async def extract_pdf(path: Path, timeout_seconds: float) -> PdfContent:
    process = await asyncio.create_subprocess_exec(
        sys.executable,
        "-m",
        "app.documents.pdf_worker",
        str(path),
        cwd=_BACKEND_ROOT,
        stdin=asyncio.subprocess.DEVNULL,
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.DEVNULL,
        env={"PYTHONPATH": "", "PATH": "", "PYTHONWARNINGS": "ignore"},  # in particular: no token, no API key
    )
    try:
        async with asyncio.timeout(timeout_seconds):
            output, _ = await process.communicate()
    except TimeoutError as exc:
        raise DocumentError("Reading this PDF took too long.") from exc
    finally:
        if process.returncode is None:
            process.kill()
            await process.wait()
    if process.returncode != 0:
        raise DocumentError(_MESSAGES["invalid"])
    result = json.loads(output)
    if "error" in result:
        raise DocumentError(_MESSAGES[result["error"]], details={"reason": result["error"]})
    return build_content(result["pages"], result["metadata"])


def build_content(raw_pages: list[dict], metadata: dict[str, str]) -> PdfContent:
    pages = [normalise_text(p["text"]) for p in raw_pages]
    empty = [
        i + 1
        for i, (text, raw) in enumerate(zip(pages, raw_pages, strict=True))
        if len(text) < _MIN_CHARS and (raw["has_images"] or not text)
    ]
    return PdfContent(strip_running_lines(pages), metadata, empty)


def strip_running_lines(pages: list[str]) -> list[str]:
    """Drop headers and footers: first or last lines that repeat on most pages."""
    if len(pages) < 4:
        return pages

    def key(line: str) -> str:
        # Page numbers vary, so numbers are ignored in short lines. Longer lines have to be identical.
        line = line.strip().lower()
        return re.sub(r"\d+", "#", line) if len(line.split()) <= 4 else line

    counts: Counter[str] = Counter()
    for text in pages:
        lines = [line for line in text.split("\n") if line.strip()]
        counts.update({key(line) for line in lines[:2] + lines[-2:]})
    running = {k for k, n in counts.items() if n > len(pages) * 0.6 and len(k) < 120}
    result = []
    for text in pages:
        lines = text.split("\n")
        filled = [i for i, line in enumerate(lines) if line.strip()]
        edges = {i for i in filled[:2] + filled[-2:] if key(lines[i]) in running}
        result.append("\n".join(line for i, line in enumerate(lines) if i not in edges).strip())
    return result
