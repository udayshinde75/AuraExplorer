from __future__ import annotations

import importlib.util
import json
from pathlib import Path

import httpx
import pymupdf
import pytest
from pydantic import SecretStr

from app.config import Settings
from app.main import create_app

FIXTURES = Path(__file__).resolve().parents[2] / "tests" / "fixtures"
TOKEN = "t" * 40
AUTH = {"Authorization": f"Bearer {TOKEN}"}

_spec = importlib.util.spec_from_file_location("fake_llm_server", FIXTURES / "fake_llm_server.py")
fake_llm_server = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(fake_llm_server)


@pytest.fixture
def llm():
    server, recorder = fake_llm_server.start()
    recorder.url = f"http://127.0.0.1:{server.server_address[1]}"
    yield recorder
    server.shutdown()
    server.server_close()


@pytest.fixture
def settings(tmp_path, llm):
    return Settings(
        session_token=SecretStr(TOKEN),
        data_dir=tmp_path / "data",
        ollama_url=llm.url,
        openai_url=f"{llm.url}/v1",
        openai_api_key=SecretStr(fake_llm_server.API_KEY),
        agent_private_hosts=frozenset({"docs.test.local"}),
    )


class Api:
    """HTTP client bound to an app instance through ASGI, with its lifespan running."""

    def __init__(self, app, client):
        self.app, self.client = app, client

    @property
    def services(self):
        return self.app.state.services

    async def post(self, path, body, **kwargs):
        return await self.client.post(f"/api/v1/{path}", json=body, **kwargs)

    async def ok(self, path, body):
        response = await self.post(path, body)
        assert response.status_code == 200, response.text
        return response.json()

    async def get(self, path, **kwargs):
        return await self.client.get(f"/api/v1/{path}", **kwargs)

    async def events(self, path, body):
        response = await self.post(path, body)
        assert response.status_code == 200, response.text
        assert response.headers["content-type"].startswith("text/event-stream")
        result = []
        for block in response.text.strip().split("\n\n"):
            name, data = block.split("\n", 1)
            result.append((name.removeprefix("event: "), json.loads(data.removeprefix("data: "))))
        return result


@pytest.fixture
async def make_api():
    contexts = []

    async def factory(settings, **client_options):
        app = create_app(settings)
        lifespan = app.router.lifespan_context(app)
        await lifespan.__aenter__()
        options = {"headers": AUTH, "base_url": "http://127.0.0.1", **client_options}
        client = httpx.AsyncClient(
            transport=httpx.ASGITransport(app=app, raise_app_exceptions=False), timeout=30, **options
        )
        contexts.append((lifespan, client))
        return Api(app, client)

    yield factory
    for lifespan, client in contexts:
        await client.aclose()
        await lifespan.__aexit__(None, None, None)


@pytest.fixture
async def api(settings, make_api):
    return await make_api(settings)


def page(title="Smart pointers", url="https://docs.example.com/ptr", sections=None, **extra):
    if sections is None:
        sections = [
            (
                "unique_ptr",
                "A unique_ptr owns its object exclusively. It deletes the object at the end of its scope.",
            ),
            ("shared_ptr", "A shared_ptr counts references. The object is deleted when the last owner is destroyed."),
            ("weak_ptr", "A weak_ptr observes an object without owning it. It breaks reference cycles."),
        ]
    return {
        "url": url,
        "title": title,
        "sections": [{"heading": h, "level": 2, "text": t} for h, t in sections],
        **extra,
    }


def ai(**options):
    return {"local_model": "test-model", "cloud_model": "gpt-test", **options}


@pytest.fixture
def make_pdf(tmp_path):
    def build(pages, name="paper.pdf", title="", image_only=False, password=None):
        doc = pymupdf.open()
        for text in pages:
            sheet = doc.new_page()
            if image_only:
                pixmap = pymupdf.Pixmap(pymupdf.csRGB, pymupdf.IRect(0, 0, 50, 50))
                pixmap.clear_with(120)
                sheet.insert_image(pymupdf.Rect(50, 50, 500, 700), pixmap=pixmap)
            else:
                sheet.insert_textbox(pymupdf.Rect(50, 50, 550, 800), text, fontsize=11)
        if title:
            doc.set_metadata({"title": title})
        path = tmp_path / name
        protect = {"encryption": pymupdf.PDF_ENCRYPT_AES_256, "user_pw": password} if password else {}
        doc.save(path, **protect)
        doc.close()
        return path

    return build
