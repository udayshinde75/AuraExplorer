"""Measures the backend with real local models. Needs a running Ollama with the models named below.

Usage:  backend/.venv/bin/python tests/perf/ai.py [chat model] [embedding model]
"""

import json
import secrets
import sqlite3
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import httpx
import pymupdf

ROOT = Path(__file__).resolve().parents[2]
MODEL = sys.argv[1] if len(sys.argv) > 1 else "qwen2.5:3b"
EMBEDDING = f"ollama:{sys.argv[2] if len(sys.argv) > 2 else 'nomic-embed-text:latest'}"
AI = {"mode": "local", "local_model": MODEL, "max_output_tokens": 200, "timeout_seconds": 100}
FACTS = [
    "RAII ties a resource to the lifetime of an object. The destructor releases it, also when an exception is thrown.",
    "std::unique_ptr has exactly one owner and the size of a raw pointer. std::shared_ptr counts owners atomically.",
    "A tracing garbage collector finds unreachable objects later. It needs spare memory and may pause the program.",
]


def show(label: str, value: str) -> None:
    print(f"{label:<52} {value}", flush=True)


def pdf(path: Path, pages: int) -> None:
    doc = pymupdf.open()
    for number in range(pages):
        page = doc.new_page()
        text = f"Chapter {number + 1}. " + " ".join(f"{FACTS[(number + i) % 3]} Case {number}-{i}." for i in range(12))
        page.insert_textbox((50, 50, 545, 790), text, fontsize=10)
    doc.save(path)


def count(data: str) -> int:
    with sqlite3.connect(Path(data) / "knowledge.db") as conn:
        return conn.execute("SELECT count(*) FROM chunk_embeddings").fetchone()[0]


def main() -> None:
    token = secrets.token_urlsafe(32)
    with tempfile.TemporaryDirectory() as data:
        env = {"AURA_SESSION_TOKEN": token, "AURA_DATA_DIR": data, "PATH": "/usr/bin:/bin", "AURA_LOG_LEVEL": "WARNING"}
        process = subprocess.Popen(
            [sys.executable, "-m", "app", "--parent-pipe"],
            cwd=ROOT / "backend",
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
        )
        port = json.loads(process.stdout.readline().split(" ", 1)[1])["port"]
        api = httpx.Client(
            base_url=f"http://127.0.0.1:{port}/api/v1/",
            headers={"Authorization": f"Bearer {token}"},
            timeout=120,
            trust_env=False,
        )

        def ask(label: str, body: dict) -> dict:
            started = time.perf_counter()
            first, done = None, {}
            with api.stream("POST", "chat/stream", json=body) as reply:
                event = ""
                for line in reply.iter_lines():
                    if line.startswith("event:"):
                        event = line[6:].strip()
                        if event == "token" and first is None:
                            first = time.perf_counter() - started
                    elif line.startswith("data:") and event in ("done", "error"):
                        done = json.loads(line[5:])
            total = time.perf_counter() - started
            if first is None:
                raise SystemExit(f"{label} failed: {done}")
            show(label, f"first words {first:5.1f} s, complete {total:5.1f} s, {len(done['text'])} characters")
            return done

        page = {
            "url": "https://example.com/memory",
            "title": "Memory",
            "sections": [{"heading": f"Part {i}", "level": 2, "text": f"{FACTS[i % 3]} "} for i in range(9)],
        }
        ask("Question without a page (model may still load)", {"message": "Say hello.", "ai": AI})
        answer = ask("Question about a page", {"message": "When does RAII release a resource?", "page": page, "ai": AI})
        follow = {"message": "And unique_ptr?", "conversation_id": answer["conversation_id"], "page": page, "ai": AI}
        ask("Follow-up about the same page", follow)

        def search(label: str, **options) -> None:
            times = []
            for i in range(12):
                started = time.perf_counter()
                body = {"query": f"unique pointer owner case {i}", "limit": 10, **options}
                api.post("knowledge/search", json=body).raise_for_status()
                times.append((time.perf_counter() - started) * 1000)
            show(label, f"median {statistics.median(times):.1f} ms, max {max(times):.1f} ms")

        for fact in FACTS:
            note = {"kind": "selection", "text": fact, "embedding_model": EMBEDDING}
            api.post("knowledge/save", json=note).raise_for_status()
        search("Search by meaning", mode="passage", embedding_model=EMBEDDING)

        for pages in (10, 200):
            path = Path(data) / f"{pages}.pdf"
            pdf(path, pages)
            started = time.perf_counter()
            reply = api.post("documents/import", files={"file": (path.name, path.read_bytes(), "application/pdf")})
            reply.raise_for_status()
            show(f"Import a PDF of {pages} pages", f"{(time.perf_counter() - started) * 1000:.0f} ms")

        search("Full-text search")
        saved = {"kind": "selection", "text": "A long note. " + " ".join(FACTS * 8), "embedding_model": EMBEDDING}
        started = time.perf_counter()
        api.post("knowledge/save", json=saved).raise_for_status()
        show("Save a note while the library is being embedded", f"{time.perf_counter() - started:.1f} s")
        started, before = time.perf_counter(), count(data)
        time.sleep(15)
        done = count(data) - before
        show("Embed passages in the background", f"{done / (time.perf_counter() - started):.1f} per second")
        search("Search by meaning while passages are embedded", mode="passage", embedding_model=EMBEDDING)
        process.stdin.close()
        process.wait(10)


if __name__ == "__main__":
    main()
