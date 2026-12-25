"""Saving, PDF import, search, retrieval, deletion and persistence."""

import asyncio
import dataclasses
import sqlite3
import threading

import pytest
from conftest import ai, page

from app.documents import library
from app.documents.library import fts_query
from app.documents.pdf import strip_running_lines
from app.storage.database import Database


async def save(api, **options):
    return await api.ok("knowledge/save", {"kind": "webpage", "page": page(**options)})


async def upload(api, path, **data):
    with path.open("rb") as file:
        return await api.client.post("/api/v1/documents/import", files={"file": (path.name, file)}, data=data)


async def search(api, query, **options):
    return (await api.ok("knowledge/search", {"query": query, **options}))["hits"]


async def test_save_search_and_reopen(api):
    saved = await save(api)
    assert saved["created"] and saved["document"]["chunk_count"] == 3
    again = await save(api)
    assert not again["created"] and again["document"]["id"] == saved["document"]["id"]
    hits = await search(api, "reference cycles")
    assert hits[0]["heading"] == "weak_ptr" and "cycles" in hits[0]["snippet"]
    detail = (await api.get(f"documents/{saved['document']['id']}")).json()
    assert detail["content"].startswith("## unique_ptr\nA unique_ptr owns")


async def test_search_fields_kinds_and_stemming(api):
    await save(api)
    await api.ok(
        "knowledge/save", {"kind": "selection", "title": "Note", "url": "https://n.test/x", "text": "Pointers"}
    )
    assert len(await search(api, "smart", field="title")) == 1
    assert await search(api, "exclusively", field="title") == []
    assert (await search(api, "docs.example.com", field="url"))[0]["title"] == "Smart pointers"
    assert {h["kind"] for h in await search(api, "pointer")} == {"webpage", "selection"}
    assert {h["kind"] for h in await search(api, "pointer", kinds=["selection"])} == {"selection"}
    assert len(await search(api, "object", mode="passage")) == 3  # passages, not documents


@pytest.mark.parametrize("query", ['"', "a AND", "NEAR(", "title:x", "*", "'; DROP TABLE documents; --", '"x" OR'])
async def test_search_input_is_never_query_syntax(api, query):
    await save(api)
    await search(api, query)
    assert len((await api.get("documents")).json()) == 1


def test_fts_query_building():
    assert fts_query('smart "unique ptr" po') == '"unique ptr" AND "smart" AND "po"*'
    assert fts_query("a b", "title") == '{title} : ("a" AND "b"*)'
    assert fts_query("!!!") == ""


async def test_library_question_is_answered_with_original_sources(api):
    saved = await save(api)
    result = await api.ok("documents/query", {"question": "How are reference cycles broken?", "ai": ai()})
    assert result["found"] and result["sources"][0]["url"] == "https://docs.example.com/ptr"
    assert result["sources"][0]["document_id"] == saved["document"]["id"]
    assert result["citations"]


async def test_library_says_so_when_it_has_no_answer(api, llm):
    await save(api)
    result = await api.ok("documents/query", {"question": "What is the capital of Mongolia?", "ai": ai()})
    assert result["found"] is False and "not contain an answer" in result["text"]
    assert result["sources"] == [] and llm.requests == []  # no model was asked, so nothing can be made up


async def test_library_content_needs_consent_for_the_cloud(api, llm):
    await save(api)
    response = await api.post("documents/query", {"question": "reference cycles?", "ai": ai(mode="cloud")})
    assert response.json()["error"]["code"] == "privacy_consent_required"
    assert llm.requests == []


async def test_pdf_import_question_and_page_citation(api, make_pdf):
    pages = [
        "Introduction to allocation strategies.",
        "The buddy allocator splits blocks into halves.",
        "Slab caches keep initialised objects.",
    ]
    path = make_pdf(pages, title="Allocators")
    response = await upload(api, path, url="https://p.test/a.pdf")
    assert response.status_code == 200, response.text
    document = response.json()["document"]
    assert (document["title"], document["page_count"], document["ocr_needed"]) == ("Allocators", 3, False)
    body = {"question": "What does the buddy allocator do?", "document_ids": [document["id"]], "ai": ai()}
    result = await api.ok("documents/query", body)
    assert result["sources"][0]["page"] == 2
    summary = await api.ok("summarize", {"document_id": document["id"], "ai": ai()})
    assert [s["page"] for s in summary["sources"]] == [1, 2, 3]
    assert (await search(api, "slab caches"))[0]["page"] == 3


async def test_scanned_pdf_is_detected(api, make_pdf):
    response = (await upload(api, make_pdf(["", ""], image_only=True))).json()
    assert response["document"]["ocr_needed"] and "no OCR" in response["warnings"][0]
    summary = await api.post("summarize", {"document_id": response["document"]["id"], "ai": ai()})
    assert summary.status_code == 422 and "OCR" in summary.json()["error"]["message"]


async def test_bad_uploads(api, make_pdf, tmp_path):
    fake = tmp_path / "x.pdf"
    fake.write_bytes(b"MZ not a pdf")
    assert (await upload(api, fake)).status_code == 422
    fake.write_bytes(b"%PDF-1.7\n garbage")
    assert "damaged" in (await upload(api, fake)).json()["error"]["message"]
    locked = await upload(api, make_pdf(["secret"], password="pw"))
    assert locked.json()["error"]["details"]["reason"] == "encrypted"
    assert list((api.services.settings.data_dir / "incoming").iterdir()) == []
    assert (await api.get("documents")).json() == []


def test_running_headers_are_removed():
    pages = [f"Journal of Memory\nContent of page {i} is unique.\nPage {i}" for i in range(6)]
    assert strip_running_lines(pages)[2] == "Content of page 2 is unique."
    assert strip_running_lines(pages[:3]) == pages[:3]


async def test_delete_removes_text_index_vectors_and_file(api, make_pdf, settings):
    document = (await upload(api, make_pdf(["Buddy allocator text here."]), embedding_model="ollama:test-embed")).json()
    document = document["document"]
    keep = await save(api)
    assert len(list((settings.data_dir / "files").iterdir())) == 1
    assert (await api.client.delete(f"/api/v1/documents/{document['id']}")).json() == {"deleted": 1}
    assert await search(api, "buddy") == []
    assert list((settings.data_dir / "files").iterdir()) == []
    with api.services.db.read() as conn:
        assert conn.execute("SELECT count(*) FROM chunk_embeddings").fetchone()[0] == 0
        assert conn.execute("SELECT count(*) FROM chunks_fts").fetchone()[0] == keep["document"]["chunk_count"]
    assert (await api.client.delete("/api/v1/data", params={"what": "library"})).json() == {"deleted": 1}
    assert (await api.get("documents")).json() == []


async def test_embeddings_find_synonyms_that_keywords_miss(api):
    await save(api, title="Cars", url="https://car.test", sections=[("", "An automobile needs regular service.")])
    await save(api, title="Soup", url="https://soup.test", sections=[("", "A recipe for food lovers.")])
    question = {"question": "vehicle?", "ai": ai()}
    assert (await api.ok("documents/query", question))["found"] is False
    question["ai"]["embedding_model"] = "ollama:test-embed"
    result = await api.ok("documents/query", question)
    assert [s["title"] for s in result["sources"]] == ["Cars"]
    found = await api.ok(
        "knowledge/search", {"query": "vehicle", "mode": "passage", "embedding_model": "ollama:test-embed"}
    )
    assert found["semantic"] and found["hits"][0]["title"] == "Cars"


async def test_slow_embeddings_delay_nobody_and_finish_in_the_background(api, monkeypatch):
    embedder = api.services.library._embedder
    real, gate = embedder.embed, asyncio.Event()

    async def slow(spec, texts, *, query=False):
        if not query:
            await gate.wait()
        return await real(spec, texts, query=query)

    monkeypatch.setattr(embedder, "embed", slow)
    monkeypatch.setattr(library, "SAVE_WAIT", 0.05)
    monkeypatch.setattr(library, "QUESTION_WAIT", 0.05)
    body = {"kind": "selection", "text": "An automobile needs service.", "embedding_model": "ollama:test-embed"}
    assert (await api.ok("knowledge/save", body))["warnings"] == []
    found, warnings = await api.services.library.retrieve(
        "vehicle?", documents=(), top_k=3, embedding_model="ollama:test-embed"
    )
    assert found == [] and "still being prepared for 1 passages" in warnings[0]
    gate.set()
    # The background work goes on by itself, and includes what was saved after it started.
    await save(api, title="Soup", url="https://soup.test", sections=[("", "A recipe for food lovers.")])
    assert await api.services.library.index_meaning("ollama:test-embed", 5) == 0
    found, warnings = await api.services.library.retrieve(
        "vehicle?", documents=(), top_k=3, embedding_model="ollama:test-embed"
    )
    assert "automobile" in found[0].text and warnings == []


async def test_broken_embedding_model_degrades_to_keywords(api):
    body = {"kind": "selection", "text": "Arena allocators", "embedding_model": "ollama:absent"}
    # The fake server embeds with any name, so use an unavailable backend instead.
    body["embedding_model"] = "sentence-transformers:absent"
    saved = await api.ok("knowledge/save", body)
    assert "keyword search only" in saved["warnings"][0]
    assert await search(api, "arena")


async def test_saved_ai_answer_keeps_its_sources(api):
    source = {"id": 1, "title": "Smart pointers", "url": "https://docs.example.com/ptr"}
    saved = await api.ok("knowledge/save", {"kind": "ai_response", "text": "Use unique_ptr [1].", "sources": [source]})
    assert saved["document"]["metadata"]["sources"][0]["url"] == source["url"]


async def test_everything_survives_a_restart(settings, make_api, make_pdf):
    first = await make_api(settings)
    await save(first)
    await upload(first, make_pdf(["Buddy allocator."]))
    chat = await first.ok("chat", {"message": "remember me", "ai": ai()})
    await first.services.aclose()
    second = await make_api(dataclasses.replace(settings))
    assert len((await second.get("documents")).json()) == 2
    assert await search(second, "buddy")
    assert (await second.get(f"conversations/{chat['conversation_id']}")).json()["title"] == "remember me"
    await second.services.aclose()


# ---- database ---------------------------------------------------------------------------------------


def test_failed_migration_is_rolled_back(tmp_path):
    folder = tmp_path / "m"
    folder.mkdir()
    (folder / "0001_a.sql").write_text("CREATE TABLE a (x);")
    Database(tmp_path / "x.db", folder).close()
    (folder / "0002_b.sql").write_text("CREATE TABLE b (x); CREATE TABLE a (x);")
    with pytest.raises(sqlite3.OperationalError):
        Database(tmp_path / "x.db", folder)
    conn = sqlite3.connect(tmp_path / "x.db")
    assert conn.execute("PRAGMA user_version").fetchone()[0] == 1
    assert [r[0] for r in conn.execute("SELECT name FROM sqlite_master WHERE type='table'")] == ["a"]


def test_newer_database_is_refused(tmp_path):
    Database(tmp_path / "x.db").close()
    conn = sqlite3.connect(tmp_path / "x.db")
    conn.execute("PRAGMA user_version = 999")
    conn.close()
    with pytest.raises(RuntimeError, match="newer"):
        Database(tmp_path / "x.db")


def test_concurrent_writers_and_rollback(tmp_path):
    db = Database(tmp_path / "x.db")
    errors = []

    def work(n):
        try:
            for i in range(25):
                with db.write() as conn:
                    conn.execute(
                        "INSERT INTO conversations (id, title, created_at, updated_at) VALUES (?, 't', '', '')",
                        (f"{n}-{i}",),
                    )
        except Exception as exc:
            errors.append(exc)

    threads = [threading.Thread(target=work, args=(n,)) for n in range(8)]
    [t.start() for t in threads]
    [t.join() for t in threads]
    assert errors == []
    with pytest.raises(ValueError), db.write() as conn:
        conn.execute("DELETE FROM conversations")
        raise ValueError
    with db.read() as conn:
        assert conn.execute("SELECT count(*) FROM conversations").fetchone()[0] == 200
        assert conn.execute("PRAGMA journal_mode").fetchone()[0] == "wal"
    db.close()
