"""Events produced while an answer is being made. The API sends them as server-sent events."""

from __future__ import annotations

import json
from collections.abc import AsyncIterator
from dataclasses import dataclass
from typing import Any, Literal

from pydantic import BaseModel

from ..api.schemas import AnswerResponse


@dataclass(frozen=True)
class Event:
    """meta: sources and routing, before any text. status: progress. token: text. done: the checked answer."""

    name: Literal["meta", "status", "token", "done", "error"]
    data: dict[str, Any] | BaseModel

    def encode(self) -> bytes:
        body = (
            self.data.model_dump_json()
            if isinstance(self.data, BaseModel)
            else json.dumps(self.data, ensure_ascii=False)
        )
        return f"event: {self.name}\ndata: {body}\n\n".encode()


async def collect(events: AsyncIterator[Event]) -> AnswerResponse:
    result: AnswerResponse | None = None
    async for event in events:
        if event.name == "done" and isinstance(event.data, AnswerResponse):
            result = event.data
    if result is None:
        raise RuntimeError("the answer ended without a result")
    return result
