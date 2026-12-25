"""Decides which provider runs a request, enforces the privacy rules, and describes fallbacks.

Two rules hold everywhere: a request never moves to another provider without the user choosing it, and
private content leaves the device only with recorded consent.
"""

from __future__ import annotations

from dataclasses import dataclass, replace
from typing import Any

from ..api.schemas import AiOptions, ProviderName, TaskKind
from ..errors import CloudDisabled, PrivacyConsentRequired, ProviderError
from .base import ChatMessage, GenerationRequest, Provider
from .ollama_provider import OllamaProvider
from .openai_provider import OpenAIProvider

# Used in hybrid mode for tasks the user has not routed explicitly.
DEFAULT_ROUTING: dict[TaskKind, ProviderName] = {
    TaskKind.CHAT: "ollama",
    TaskKind.SUMMARIZE: "ollama",
    TaskKind.DOCUMENTS: "ollama",
    TaskKind.RESEARCH: "openai",
    TaskKind.AGENT: "openai",
}


@dataclass(frozen=True)
class Route:
    provider: Provider
    model: str
    options: AiOptions

    def request(self, messages: list[ChatMessage], **overrides: Any) -> GenerationRequest:
        base = GenerationRequest(
            model=self.model,
            messages=messages,
            temperature=self.options.temperature,
            max_tokens=self.options.max_output_tokens,
            context_window=self.options.context_window,
            timeout=self.options.timeout_seconds,
        )
        return replace(base, **overrides)

    @property
    def output_tokens(self) -> int:
        # Never let the reserved answer take more than half of the window.
        return min(self.options.max_output_tokens, self.options.context_window // 2)

    @property
    def input_budget(self) -> int:
        return self.options.context_window - self.output_tokens - 128


class ProviderRouter:
    def __init__(self, ollama: OllamaProvider, openai: OpenAIProvider):
        self.ollama = ollama
        self.openai = openai

    def all(self) -> list[Provider]:
        return [self.ollama, self.openai]

    def get(self, name: ProviderName) -> Provider:
        return self.openai if name == "openai" else self.ollama

    def choose(self, task: TaskKind, options: AiOptions, *, private: bool) -> Provider:
        if options.provider is not None:
            name = options.provider
        elif options.mode == "hybrid":
            name = options.routing.get(task, DEFAULT_ROUTING[task])
            if private and not options.allow_private_to_cloud:
                name = "ollama"  # the documented hybrid rule: private content stays local
        else:
            name = "openai" if options.mode == "cloud" else "ollama"

        provider = self.get(name)
        if name == "openai" and options.mode == "local":
            raise CloudDisabled("Cloud providers are turned off in local mode.")
        if private and provider.off_device and not options.allow_private_to_cloud:
            raise PrivacyConsentRequired(
                f"This would send private content to {provider.label}. It needs your approval first.",
                details={"provider": name},
            )
        return provider

    async def resolve(self, task: TaskKind, options: AiOptions, *, private: bool = False) -> Route:
        provider = self.choose(task, options, private=private)
        configured = options.cloud_model if provider.name == "openai" else options.local_model
        return Route(provider, configured or await provider.default_model(), options)

    async def describe_fallback(
        self, error: ProviderError, options: AiOptions, *, private: bool
    ) -> dict[str, Any] | None:
        """What the user could switch to after a failure. Only a description: nothing is switched here."""
        other = self.openai if error.provider == "ollama" else self.ollama
        if other.name == "openai" and options.mode == "local":
            return None
        health = await other.health()
        if not health.healthy:
            return None
        model = (options.cloud_model if other.name == "openai" else options.local_model) or (
            await other.default_model()
        )
        return {
            "provider": other.name,
            "model": model,
            "requires_approval": True,
            "sends_data_off_device": other.off_device,
            "contains_private_content": private,
        }

    async def aclose(self) -> None:
        for provider in self.all():
            await provider.aclose()
