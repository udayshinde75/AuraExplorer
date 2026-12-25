"""The provider interface and what is common to all of them."""

from __future__ import annotations

import re
from abc import ABC, abstractmethod
from collections.abc import AsyncIterator
from contextlib import asynccontextmanager
from dataclasses import dataclass, field
from typing import Any, Literal

import httpx

from ..errors import ModelNotFound, ProviderError, ProviderTimeout, ProviderUnavailable


@dataclass(frozen=True)
class ChatMessage:
    role: Literal["system", "user", "assistant"]
    content: str


@dataclass(frozen=True)
class GenerationRequest:
    model: str
    messages: list[ChatMessage]
    temperature: float = 0.2
    max_tokens: int = 1024
    context_window: int = 8192
    timeout: float = 180.0
    json_schema: dict[str, Any] | None = None


@dataclass
class ProviderHealth:
    configured: bool
    healthy: bool
    detail: str = ""
    version: str = ""
    models: list[str] = field(default_factory=list)
    embedding_models: list[str] = field(default_factory=list)


class Provider(ABC):
    name: Literal["ollama", "openai"]
    label: str
    remedy: str

    def __init__(self, client: httpx.AsyncClient):
        self._client = client

    @property
    @abstractmethod
    def off_device(self) -> bool:
        """True if using this provider sends content away from this machine."""

    @abstractmethod
    def stream(self, request: GenerationRequest) -> AsyncIterator[str]:
        """Yield text as it is generated. Closing the iterator cancels the generation upstream."""

    @abstractmethod
    async def health(self) -> ProviderHealth: ...

    @abstractmethod
    async def default_model(self) -> str: ...

    async def generate(self, request: GenerationRequest) -> str:
        return "".join([piece async for piece in self.stream(request)])

    async def aclose(self) -> None:
        await self._client.aclose()

    @asynccontextmanager
    async def _errors(self):
        """Translate transport failures into structured errors. Never includes headers or bodies."""
        try:
            yield
        except (httpx.ConnectError, httpx.ConnectTimeout) as exc:
            raise ProviderUnavailable(f"{self.label} is not reachable. {self.remedy}", provider=self.name) from exc
        except httpx.TimeoutException as exc:
            raise ProviderTimeout(f"{self.label} did not respond in time.", provider=self.name) from exc
        except httpx.HTTPError as exc:
            raise ProviderUnavailable(
                f"The connection to {self.label} was lost ({type(exc).__name__}).", provider=self.name
            ) from exc
        except (ValueError, KeyError, TypeError, IndexError) as exc:
            raise ProviderError(f"{self.label} sent an unexpected response.", provider=self.name) from exc

    def _model_missing(self, model: str) -> ModelNotFound:
        return ModelNotFound(
            f"The model '{model}' is not available from {self.label}.",
            provider=self.name,
            details={"model": model},
        )


class ThinkFilter:
    """Drops <think>…</think> blocks that some local reasoning models put in their visible output."""

    _OPEN, _CLOSE = "<think>", "</think>"

    def __init__(self) -> None:
        self._buffer = ""
        self._thinking = False

    def feed(self, text: str) -> str:
        self._buffer += text
        out: list[str] = []
        while self._buffer:
            tag = self._CLOSE if self._thinking else self._OPEN
            index = self._buffer.find(tag)
            if index >= 0:
                if not self._thinking:
                    out.append(self._buffer[:index])
                self._buffer = self._buffer[index + len(tag) :]
                self._thinking = not self._thinking
                continue
            # Hold back a tail that could be the start of a tag split across chunks.
            keep = next((n for n in range(len(tag) - 1, 0, -1) if self._buffer.endswith(tag[:n])), 0)
            ready = self._buffer[: len(self._buffer) - keep]
            if not self._thinking:
                out.append(ready)
            self._buffer = self._buffer[len(self._buffer) - keep :]
            break
        return "".join(out)

    def flush(self) -> str:
        rest, self._buffer = self._buffer, ""
        return "" if self._thinking else rest


EMBEDDING_NAME = re.compile(r"embed|bge-|e5-|gte-|minilm", re.IGNORECASE)
