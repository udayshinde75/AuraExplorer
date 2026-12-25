"""Extracts text from one PDF. Runs as a separate process.

PDF files come from the web. If a malformed one crashes or hangs the native parser, only this process is
lost. Usage: python -m app.documents.pdf_worker FILE  (JSON on stdout)
"""

from __future__ import annotations

import json
import sys

import pymupdf

MAX_PAGES = 5000
MAX_CHARS = 20_000_000


def extract(path: str) -> dict:
    pymupdf.TOOLS.mupdf_display_errors(False)
    with pymupdf.open(path, filetype="pdf") as doc:
        if doc.needs_pass:
            return {"error": "encrypted"}
        if doc.page_count > MAX_PAGES:
            return {"error": "too_many_pages"}
        flags = pymupdf.TEXT_PRESERVE_WHITESPACE | pymupdf.TEXT_DEHYPHENATE | pymupdf.TEXT_MEDIABOX_CLIP
        pages, total = [], 0
        for page in doc:
            blocks = page.get_text("blocks", flags=flags, sort=True)
            text = "\n\n".join(b[4].strip() for b in blocks if b[6] == 0 and b[4].strip())
            total += len(text)
            if total > MAX_CHARS:
                return {"error": "too_much_text"}
            pages.append({"text": text, "has_images": bool(page.get_images())})
        meta = {k: v for k, v in (doc.metadata or {}).items() if v}
        return {"pages": pages, "metadata": meta}


def main() -> int:
    try:
        result = extract(sys.argv[1])
    except (pymupdf.FileDataError, pymupdf.EmptyFileError, RuntimeError, ValueError):
        result = {"error": "invalid"}
    sys.stdout.buffer.write(json.dumps(result).encode())
    return 0


if __name__ == "__main__":
    sys.exit(main())
