"""Local models through Ollama's native API."""

from __future__ import annotations

import json
from collections.abc import AsyncIterator, Sequence
from urllib.parse import urlsplit

import httpx

from ..config import LOOPBACK_HOSTS
from ..errors import ModelNotFound, ProviderError
from .base import EMBEDDING_NAME, GenerationRequest, Provider, ProviderHealth, ThinkFilter


class OllamaProvider(Provider):
    name = "ollama"
    label = "Ollama"
    remedy = "Start Ollama on this computer, then try again."

    def __init__(self, base_url: str, client: httpx.AsyncClient | None = None):
        # trust_env=False: requests to this machine must never go through a configured web proxy.
        super().__init__(client or httpx.AsyncClient(base_url=base_url, trust_env=False))
        self._off_device = (urlsplit(base_url).hostname or "") not in LOOPBACK_HOSTS

    @property
    def off_device(self) -> bool:
        return self._off_device

    async def stream(self, request: GenerationRequest) -> AsyncIterator[str]:
        if is_remote_model(request.model):
            raise ProviderError(
                f"'{request.model}' runs on Ollama's servers, not on this device. Choose a local model.",
                provider=self.name,
            )
        body = {
            "model": request.model,
            "messages": [{"role": m.role, "content": m.content} for m in request.messages],
            "stream": True,
            # Reasoning models would spend the whole answer budget on hidden thoughts and return no text.
            "think": False,
            "options": {
                "temperature": request.temperature,
                "num_predict": request.max_tokens,
                # Without this Ollama silently truncates the prompt to its default window.
                "num_ctx": request.context_window,
            },
        }
        if request.json_schema is not None:
            body["format"] = request.json_schema
        think = ThinkFilter()
        timeout = httpx.Timeout(request.timeout, connect=5.0)
        async with self._errors():
            async with self._client.stream("POST", "/api/chat", json=body, timeout=timeout) as response:
                if response.status_code == 404:
                    raise self._model_missing(request.model)
                if response.status_code >= 400:
                    await response.aread()
                    raise ProviderError(_error_text(response), provider=self.name)
                async for line in response.aiter_lines():
                    if not line.strip():
                        continue
                    event = json.loads(line)
                    if "error" in event:
                        raise ProviderError(f"Ollama: {str(event['error'])[:300]}", provider=self.name)
                    if text := think.feed(event.get("message", {}).get("content", "")):
                        yield text
                    if event.get("done"):
                        break
                else:
                    raise ProviderError("Ollama stopped before finishing the answer.", provider=self.name)
                if text := think.flush():
                    yield text

    async def _models(self) -> tuple[list[str], list[str]]:
        async with self._errors():
            response = await self._client.get("/api/tags", timeout=5.0)
            response.raise_for_status()
            chat, embedding = [], []
            for entry in response.json()["models"]:
                name = entry["name"]
                if is_remote_model(name) or entry.get("remote_host") or entry.get("remote_model"):
                    continue  # would leave the device while looking local
                capabilities = entry.get("capabilities") or []
                is_embedding = "embedding" in capabilities if capabilities else bool(EMBEDDING_NAME.search(name))
                (embedding if is_embedding else chat).append(name)
            return chat, embedding

    async def health(self) -> ProviderHealth:
        try:
            async with self._errors():
                version = (await self._client.get("/api/version", timeout=3.0)).json()["version"]
            chat, embedding = await self._models()
        except ProviderError as exc:
            return ProviderHealth(configured=True, healthy=False, detail=exc.message)
        detail = "" if chat else "Ollama is running but has no chat model. Install one with 'ollama pull'."
        return ProviderHealth(True, bool(chat), detail, version, chat, embedding)

    async def default_model(self) -> str:
        chat, _ = await self._models()
        if not chat:
            raise ModelNotFound("Ollama has no chat model installed.", provider=self.name)
        return chat[0]

    async def embed(self, model: str, texts: Sequence[str], timeout: float = 120.0) -> list[list[float]]:
        async with self._errors():
            response = await self._client.post(
                "/api/embed",
                json={"model": model, "input": list(texts)},
                timeout=httpx.Timeout(timeout, connect=5),
            )
            if response.status_code == 404:
                raise self._model_missing(model)
            if response.status_code >= 400:
                raise ProviderError(_error_text(response), provider=self.name)
            vectors = response.json()["embeddings"]
            if len(vectors) != len(texts):
                raise ValueError("embedding count mismatch")
            return vectors


def is_remote_model(name: str) -> bool:
    """Ollama can proxy models hosted on ollama.com; their tags end in 'cloud'."""
    tag = name.rpartition(":")[2] if ":" in name else name
    return tag == "cloud" or tag.endswith("-cloud")


def _error_text(response: httpx.Response) -> str:
    try:
        return f"Ollama: {str(response.json()['error'])[:300]}"
    except (ValueError, KeyError, TypeError):
        return f"Ollama returned HTTP {response.status_code}."
