"""Cloud models through the OpenAI Chat Completions API."""

from __future__ import annotations

import json
from collections.abc import AsyncIterator

import httpx
from pydantic import SecretStr

from ..errors import (
    ProviderAuthError,
    ProviderError,
    ProviderRateLimited,
    ProviderUnavailable,
)
from .base import EMBEDDING_NAME, GenerationRequest, Provider, ProviderHealth

DEFAULT_MODEL = "gpt-4.1-mini"
_NOT_CHAT = (
    "audio", "realtime", "transcribe", "tts", "image", "search", "moderation", "instruct", "dall-e", "whisper",
)  # fmt: skip


class OpenAIProvider(Provider):
    name = "openai"
    label = "OpenAI"
    remedy = "Check the internet connection, then try again."

    def __init__(self, base_url: str, api_key: SecretStr | None, client: httpx.AsyncClient | None = None):
        super().__init__(client or httpx.AsyncClient())
        self._base_url = base_url
        self._key = api_key

    @property
    def off_device(self) -> bool:
        return True

    def _headers(self) -> dict[str, str]:
        if self._key is None:
            raise ProviderAuthError("No OpenAI API key is configured.", provider=self.name)
        return {"Authorization": f"Bearer {self._key.get_secret_value()}"}

    async def _raise_for(self, response: httpx.Response, model: str = "") -> None:
        if response.status_code < 400:
            return
        await response.aread()
        # OpenAI echoes part of the key in 401 messages, so its text is never passed on for auth errors.
        if response.status_code in (401, 403):
            raise ProviderAuthError("OpenAI rejected the API key.", provider=self.name)
        if response.status_code == 429:
            raise ProviderRateLimited("OpenAI rate limit or quota reached.", provider=self.name)
        code, message = _error_fields(response)
        if response.status_code == 404 or code == "model_not_found":
            raise self._model_missing(model)
        if response.status_code >= 500:
            raise ProviderUnavailable(f"OpenAI returned HTTP {response.status_code}.", provider=self.name)
        raise ProviderError(f"OpenAI: {message[:300]}", provider=self.name)

    async def stream(self, request: GenerationRequest) -> AsyncIterator[str]:
        body = {
            "model": request.model,
            "messages": [{"role": m.role, "content": m.content} for m in request.messages],
            "stream": True,
            "max_completion_tokens": request.max_tokens,
            "temperature": request.temperature,
        }
        if request.json_schema is not None:
            body["response_format"] = {
                "type": "json_schema",
                "json_schema": {"name": "result", "schema": request.json_schema},
            }
        headers = self._headers()
        timeout = httpx.Timeout(request.timeout, connect=10.0)
        async with self._errors():
            for attempt in range(2):
                async with self._client.stream(
                    "POST", f"{self._base_url}/chat/completions", json=body, headers=headers, timeout=timeout
                ) as response:
                    if response.status_code == 400 and attempt == 0 and "temperature" in body:
                        await response.aread()
                        if "temperature" in _error_fields(response)[1]:
                            del body["temperature"]  # reasoning models accept only their default
                            continue
                    await self._raise_for(response, request.model)
                    finished = False
                    async for line in response.aiter_lines():
                        if not line.startswith("data:"):
                            continue
                        data = line[5:].strip()
                        if data == "[DONE]":
                            finished = True
                            break
                        event = json.loads(data)
                        if "error" in event:
                            raise ProviderError("OpenAI reported an error mid-stream.", provider=self.name)
                        for choice in event.get("choices", []):
                            if text := choice.get("delta", {}).get("content"):
                                yield text
                            finished = finished or choice.get("finish_reason") is not None
                    if not finished:
                        raise ProviderError("OpenAI stopped before finishing the answer.", provider=self.name)
                    return

    async def health(self) -> ProviderHealth:
        if self._key is None:
            return ProviderHealth(configured=False, healthy=False, detail="No API key configured.")
        try:
            async with self._errors():
                response = await self._client.get(f"{self._base_url}/models", headers=self._headers(), timeout=10.0)
                await self._raise_for(response)
                names = sorted(entry["id"] for entry in response.json()["data"])
        except ProviderError as exc:
            return ProviderHealth(configured=True, healthy=False, detail=exc.message)
        chat = [
            n
            for n in names
            if n.startswith(("gpt-", "o1", "o3", "o4", "chatgpt-")) and not any(x in n for x in _NOT_CHAT)
        ]
        return ProviderHealth(True, True, "", "", chat, [n for n in names if EMBEDDING_NAME.search(n)])

    async def default_model(self) -> str:
        return DEFAULT_MODEL


def _error_fields(response: httpx.Response) -> tuple[str, str]:
    try:
        error = response.json()["error"]
        return str(error.get("code") or ""), str(error.get("message") or "")
    except (ValueError, KeyError, TypeError, AttributeError):
        return "", f"HTTP {response.status_code}"
