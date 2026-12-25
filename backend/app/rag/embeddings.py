"""Optional local embeddings: through Ollama, or in-process with Sentence Transformers."""

from __future__ import annotations

import importlib.util
import logging
from collections.abc import Sequence
from typing import Any

import numpy as np

from ..errors import AppError, InvalidRequest
from ..providers.ollama_provider import OllamaProvider, is_remote_model

log = logging.getLogger("aura.embeddings")
_BATCH = 32
# Some models are trained with task prefixes and retrieve poorly without them.
_PREFIXES = {"nomic-embed": ("search_document: ", "search_query: "), "e5-": ("passage: ", "query: ")}


class EmbeddingUnavailable(AppError):
    status, code = 503, "embeddings_unavailable"


def sentence_transformers_available() -> bool:
    return importlib.util.find_spec("sentence_transformers") is not None


class Embedder:
    def __init__(self, ollama: OllamaProvider):
        self._ollama = ollama
        self._loaded: dict[str, Any] = {}

    async def embed(self, spec: str, texts: Sequence[str], *, query: bool = False) -> np.ndarray:
        """Unit-length vectors, one row per text."""
        backend, _, model = spec.partition(":")
        if not model:
            raise InvalidRequest("embedding_model must look like 'ollama:<model>'.")
        for name, prefixes in _PREFIXES.items():
            if name in model:
                texts = [prefixes[1 if query else 0] + t for t in texts]
        rows: list[Any] = []
        if backend == "ollama":
            if self._ollama.off_device or is_remote_model(model):
                raise EmbeddingUnavailable("Embeddings are only computed on this device.")
            for start in range(0, len(texts), _BATCH):
                rows.extend(await self._ollama.embed(model, texts[start : start + _BATCH]))
        elif backend == "sentence-transformers":
            import asyncio

            rows = await asyncio.to_thread(self._sentence_transformers, model, list(texts))
        else:
            raise InvalidRequest(f"Unknown embedding backend '{backend}'.")
        vectors = np.asarray(rows, dtype=np.float32)
        if vectors.ndim != 2:
            raise EmbeddingUnavailable("The embedding model returned an unexpected result.")
        norms = np.linalg.norm(vectors, axis=1, keepdims=True)
        return vectors / np.where(norms == 0, 1, norms)

    def _sentence_transformers(self, model: str, texts: list[str]) -> Any:
        if not sentence_transformers_available():
            raise EmbeddingUnavailable(
                "Sentence Transformers is not installed. Install backend/requirements-embeddings.txt."
            )
        if model not in self._loaded:
            from sentence_transformers import SentenceTransformer

            self._loaded[model] = SentenceTransformer(model, trust_remote_code=False)
        return self._loaded[model].encode(texts, batch_size=_BATCH, show_progress_bar=False)
