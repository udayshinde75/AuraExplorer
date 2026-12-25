"""Provider adapters against a real HTTP server that imitates Ollama and OpenAI, and the routing rules."""

import asyncio
import json

import httpx
import pytest
from conftest import fake_llm_server
from pydantic import SecretStr

from app.api.schemas import AiOptions, TaskKind
from app.errors import (
    CloudDisabled,
    ModelNotFound,
    PrivacyConsentRequired,
    ProviderAuthError,
    ProviderError,
    ProviderRateLimited,
    ProviderTimeout,
    ProviderUnavailable,
)
from app.providers.base import ChatMessage, GenerationRequest, ThinkFilter
from app.providers.ollama_provider import OllamaProvider, is_remote_model
from app.providers.openai_provider import OpenAIProvider
from app.providers.router import ProviderRouter

KEY = SecretStr(fake_llm_server.API_KEY)


def ask(model="test-model", **options):
    return GenerationRequest(model=model, messages=[ChatMessage("user", "hello")], **options)


@pytest.fixture
async def ollama(llm):
    provider = OllamaProvider(llm.url)
    yield provider
    await provider.aclose()


@pytest.fixture
async def openai(llm):
    provider = OpenAIProvider(f"{llm.url}/v1", KEY)
    yield provider
    await provider.aclose()


async def test_ollama_request_and_stream(ollama, llm):
    pieces = [p async for p in ollama.stream(ask(temperature=0.5, max_tokens=99, context_window=4096))]
    assert "".join(pieces) == "General answer to: hello" and len(pieces) > 2
    sent = llm.requests[-1]["body"]
    assert sent["options"] == {"temperature": 0.5, "num_predict": 99, "num_ctx": 4096}
    assert sent["messages"] == [{"role": "user", "content": "hello"}]
    assert sent["think"] is False  # or reasoning models use up max_tokens before they answer


async def test_ollama_discovery_hides_models_that_run_elsewhere(ollama):
    health = await ollama.health()
    assert health.healthy and health.embedding_models == ["test-embed"]
    assert health.models == fake_llm_server.MODELS
    assert is_remote_model("gpt-oss:120b-cloud") and not is_remote_model("llama3.2:1b")
    with pytest.raises(ProviderError, match="not on this device"):
        await ollama.generate(ask("big-model:cloud"))


@pytest.mark.parametrize(
    ("model", "error"), [("absent", ModelNotFound), ("test-fail", ProviderError), ("test-drop", ProviderError)]
)
async def test_ollama_failures(ollama, model, error):
    with pytest.raises(error):
        await ollama.generate(ask(model))


async def test_timeout_is_reported(ollama):
    with pytest.raises(ProviderTimeout):
        await ollama.generate(ask("test-hang", timeout=0.3))


async def test_unreachable_ollama():
    provider = OllamaProvider("http://127.0.0.1:9")
    with pytest.raises(ProviderUnavailable, match="not reachable"):
        await provider.generate(ask())
    health = await provider.health()
    assert not health.healthy and "not reachable" in health.detail


async def test_closing_the_stream_stops_the_generation(ollama, llm):
    stream = ollama.stream(ask("test-slow"))
    await anext(stream)
    await stream.aclose()
    for _ in range(40):
        if llm.aborted:
            break
        await asyncio.sleep(0.05)
    assert llm.aborted == 1


async def test_openai_request_and_stream(openai, llm):
    schema = {"type": "object", "properties": {}}
    assert await openai.generate(ask("gpt-test", json_schema=schema)) == "General answer to: hello"
    sent = llm.requests[-1]["body"]
    assert sent["stream"] is True and sent["max_completion_tokens"] == 1024
    assert sent["response_format"]["json_schema"]["schema"] == schema
    assert (await openai.health()).models == ["gpt-test"]


async def test_openai_retries_once_without_unsupported_temperature(openai, llm):
    assert await openai.generate(ask("gpt-test-reasoning"))
    assert ["temperature" in r["body"] for r in llm.requests] == [True, False]


async def test_openai_errors_never_contain_the_key(llm):
    wrong = OpenAIProvider(f"{llm.url}/v1", SecretStr("sk-wrong-key-1234567890"))
    with pytest.raises(ProviderAuthError) as caught:
        await wrong.generate(ask("gpt-test"))
    assert "sk-wrong" not in json.dumps(caught.value.payload())
    with pytest.raises(ProviderAuthError, match="No OpenAI API key"):
        await OpenAIProvider(f"{llm.url}/v1", None).generate(ask("gpt-test"))


@pytest.mark.parametrize(
    ("model", "error"),
    [("gpt-test-limited", ProviderRateLimited), ("gpt-test-fail", ProviderUnavailable), ("other", ModelNotFound)],
)
async def test_openai_failures(openai, model, error):
    with pytest.raises(error):
        await openai.generate(ask(model))


async def test_malformed_stream_is_a_provider_error():
    transport = httpx.MockTransport(lambda r: httpx.Response(200, text="this is not json\n"))
    provider = OllamaProvider("http://127.0.0.1", httpx.AsyncClient(transport=transport, base_url="http://x"))
    with pytest.raises(ProviderError, match="unexpected response"):
        await provider.generate(ask())


@pytest.mark.parametrize("size", [1, 2, 3, 7, 100])
def test_think_filter_across_chunk_boundaries(size):
    text = "<think>secret plan</think>Hello <b>x</b> a<b"
    f = ThinkFilter()
    out = "".join(f.feed(text[i : i + size]) for i in range(0, len(text), size)) + f.flush()
    assert out == "Hello <b>x</b> a<b"


# ---- routing ----------------------------------------------------------------------------------------


@pytest.fixture
def router(llm):
    return ProviderRouter(OllamaProvider(llm.url), OpenAIProvider(f"{llm.url}/v1", KEY))


@pytest.mark.parametrize(
    ("options", "task", "private", "expected"),
    [
        ({"mode": "local"}, TaskKind.RESEARCH, False, "ollama"),
        ({"mode": "cloud"}, TaskKind.CHAT, False, "openai"),
        ({"mode": "hybrid"}, TaskKind.SUMMARIZE, False, "ollama"),
        ({"mode": "hybrid"}, TaskKind.RESEARCH, False, "openai"),
        ({"mode": "hybrid"}, TaskKind.RESEARCH, True, "ollama"),
        ({"mode": "hybrid", "routing": {"research": "ollama"}}, TaskKind.RESEARCH, False, "ollama"),
        ({"mode": "hybrid", "routing": {"documents": "openai"}}, TaskKind.DOCUMENTS, True, "ollama"),
        (
            {"mode": "hybrid", "routing": {"documents": "openai"}, "allow_private_to_cloud": True},
            TaskKind.DOCUMENTS,
            True,
            "openai",
        ),
        ({"mode": "cloud", "provider": "ollama"}, TaskKind.CHAT, True, "ollama"),
    ],
)
def test_routing(router, options, task, private, expected):
    assert router.choose(task, AiOptions(**options), private=private).name == expected


def test_local_mode_can_never_reach_the_cloud(router):
    with pytest.raises(CloudDisabled):
        router.choose(TaskKind.CHAT, AiOptions(mode="local", provider="openai"), private=False)


def test_private_content_needs_consent(router):
    for options in ({"mode": "cloud"}, {"mode": "hybrid", "provider": "openai"}):
        with pytest.raises(PrivacyConsentRequired):
            router.choose(TaskKind.CHAT, AiOptions(**options), private=True)


def test_an_ollama_on_another_machine_counts_as_off_device(llm):
    router = ProviderRouter(OllamaProvider("http://10.0.0.5:11434"), OpenAIProvider(llm.url, None))
    with pytest.raises(PrivacyConsentRequired):
        router.choose(TaskKind.DOCUMENTS, AiOptions(), private=True)


async def test_fallback_is_only_offered_when_usable(router, llm):
    down = ProviderUnavailable("x", provider="ollama")
    offer = await router.describe_fallback(down, AiOptions(mode="hybrid", cloud_model="gpt-test"), private=True)
    assert offer == {
        "provider": "openai",
        "model": "gpt-test",
        "requires_approval": True,
        "sends_data_off_device": True,
        "contains_private_content": True,
    }
    assert await router.describe_fallback(down, AiOptions(mode="local"), private=False) is None
    no_key = ProviderRouter(OllamaProvider(llm.url), OpenAIProvider(f"{llm.url}/v1", None))
    assert await no_key.describe_fallback(down, AiOptions(mode="hybrid"), private=False) is None
