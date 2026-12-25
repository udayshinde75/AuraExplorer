"""Everything the routes need, built once per application."""

from __future__ import annotations

import asyncio
import logging
from collections.abc import AsyncGenerator, Awaitable
from contextlib import aclosing
from dataclasses import dataclass
from typing import Annotated, TypeVar

from fastapi import Depends, Request
from fastapi.responses import StreamingResponse

from ..agents.engine import AgentEngine
from ..config import Settings
from ..documents.library import Library
from ..errors import AppError
from ..orchestration.assistant import Assistant
from ..orchestration.events import Event, collect
from ..providers.router import ProviderRouter
from ..rag.embeddings import Embedder
from ..storage.conversations import ConversationStore
from ..storage.database import Database
from .schemas import AnswerResponse

T = TypeVar("T")
log = logging.getLogger("aura.api")


class ClientClosed(Exception):
    """The caller went away. There is nobody to answer."""


@dataclass
class Services:
    settings: Settings
    db: Database
    router: ProviderRouter
    conversations: ConversationStore
    library: Library
    assistant: Assistant
    agent: AgentEngine

    @classmethod
    def build(cls, settings: Settings, router: ProviderRouter) -> Services:
        db = Database(settings.database_path)
        conversations = ConversationStore(db)
        library = Library(db, Embedder(router.ollama), settings)
        assistant = Assistant(router, conversations, library)
        agent = AgentEngine(db, router, assistant, library, settings)
        return cls(settings, db, router, conversations, library, assistant, agent)

    async def aclose(self) -> None:
        await self.library.aclose()
        await self.router.aclose()
        self.db.close()


def get_services(request: Request) -> Services:
    return request.app.state.services


ServicesDep = Annotated[Services, Depends(get_services)]


async def cancellable(request: Request, work: Awaitable[T]) -> T:
    """Run work, but cancel it when the client disconnects. FastAPI does that only for streams."""
    task = asyncio.ensure_future(work)

    async def watch() -> None:
        while not await request.is_disconnected():  # noqa: ASYNC110 - ASGI offers no event for this
            await asyncio.sleep(0.25)

    watcher = asyncio.create_task(watch())
    try:
        await asyncio.wait({task, watcher}, return_when=asyncio.FIRST_COMPLETED)
        if not task.done():
            raise ClientClosed
        return await task
    finally:
        for pending in (task, watcher):
            if not pending.done():
                pending.cancel()
        await asyncio.gather(task, watcher, return_exceptions=True)


async def answer(
    request: Request, events: AsyncGenerator[Event, None], stream: bool
) -> AnswerResponse | StreamingResponse:
    if not stream:
        return await cancellable(request, collect(events))
    # Take the first event before responding, so that early failures get a proper HTTP status.
    first = await anext(events)
    request_id = request.state.request_id

    async def body():
        async with aclosing(events):
            yield first.encode()
            try:
                async for event in events:
                    yield event.encode()
            except AppError as exc:
                yield Event("error", exc.payload(request_id)["error"]).encode()
            except Exception:
                log.exception("unexpected error during stream [%s]", request_id)
                error = AppError("Something went wrong in the AI backend.")
                yield Event("error", error.payload(request_id)["error"]).encode()

    return StreamingResponse(body(), media_type="text/event-stream", headers={"x-accel-buffering": "no"})
