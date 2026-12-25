"""The /api/v1 endpoints. Thin: validation here, behaviour in the services."""

from __future__ import annotations

import asyncio
import os
import tempfile
from pathlib import Path
from typing import Annotated, Literal

from fastapi import APIRouter, File, Form, Query, Request, UploadFile
from fastapi import Path as PathParam

from .. import __version__
from ..errors import DocumentError, InvalidRequest, NotFound
from ..rag.embeddings import sentence_transformers_available
from .deps import ServicesDep, answer, cancellable
from .schemas import (
    AgentExecuteRequest,
    AgentPlanRequest,
    AgentTaskDetail,
    AgentTurn,
    AnswerResponse,
    ChatRequest,
    CompareRequest,
    ConversationDetail,
    ConversationInfo,
    Deleted,
    DocumentDetail,
    DocumentInfo,
    DocumentQueryRequest,
    ErrorResponse,
    HealthResponse,
    KnowledgeSaveRequest,
    KnowledgeSearchRequest,
    ProvidersResponse,
    ProviderStatus,
    ResearchRequest,
    SaveResponse,
    SearchResponse,
    SummarizeRequest,
)

ERRORS = {code: {"model": ErrorResponse} for code in (400, 401, 403, 404, 409, 413, 422, 500, 502, 503, 504)}
SSE = {200: {"content": {"text/event-stream": {}}, "description": "Events: meta, status, token, done, error"}}
router = APIRouter(prefix="/api/v1", responses=ERRORS)
Id = Annotated[str, PathParam(pattern=r"^[A-Za-z0-9\-]{1,64}$")]


# ---- status -----------------------------------------------------------------------------------------


@router.get("/health", tags=["status"])
async def health(services: ServicesDep) -> HealthResponse:
    version = await asyncio.to_thread(lambda: services.db.version)
    return HealthResponse(status="ok", version=__version__, schema_version=version)


@router.get("/providers", tags=["status"])
async def providers(services: ServicesDep) -> ProvidersResponse:
    everyone = services.router.all()
    states = await asyncio.gather(*(p.health() for p in everyone))
    return ProvidersResponse(
        providers=[
            ProviderStatus(
                name=p.name,
                configured=h.configured,
                healthy=h.healthy,
                off_device=p.off_device,
                detail=h.detail,
                version=h.version,
                models=h.models,
                embedding_models=h.embedding_models,
            )
            for p, h in zip(everyone, states, strict=True)
        ],
        sentence_transformers_available=sentence_transformers_available(),
    )


# ---- answers ----------------------------------------------------------------------------------------


@router.post("/chat", tags=["assistant"], response_model=AnswerResponse)
async def chat(body: ChatRequest, request: Request, services: ServicesDep):
    return await answer(request, services.assistant.chat(body), stream=False)


@router.post("/chat/stream", tags=["assistant"], responses=SSE, response_model=None)
async def chat_stream(body: ChatRequest, request: Request, services: ServicesDep):
    return await answer(request, services.assistant.chat(body), stream=True)


@router.post("/summarize", tags=["assistant"], response_model=AnswerResponse)
async def summarize(body: SummarizeRequest, request: Request, services: ServicesDep):
    return await answer(request, services.assistant.summarize(body), body.stream)


@router.post("/research", tags=["assistant"], response_model=AnswerResponse)
async def research(body: ResearchRequest, request: Request, services: ServicesDep):
    return await answer(request, services.assistant.research(body), body.stream)


@router.post("/compare", tags=["assistant"], response_model=AnswerResponse)
async def compare(body: CompareRequest, request: Request, services: ServicesDep):
    return await answer(request, services.assistant.compare(body), body.stream)


# ---- documents and library --------------------------------------------------------------------------


@router.post("/documents/import", tags=["library"])
async def import_document(
    services: ServicesDep,
    request: Request,
    file: Annotated[UploadFile, File(description="A PDF file")],
    url: Annotated[str, Form(max_length=4096)] = "",
    embedding_model: Annotated[str, Form(max_length=200)] = "",
) -> SaveResponse:
    incoming = services.settings.data_dir / "incoming"

    def store() -> Path:
        head = file.file.read(1024)
        if b"%PDF-" not in head:
            raise DocumentError("Only PDF files can be imported.")
        incoming.mkdir(parents=True, exist_ok=True, mode=0o700)
        descriptor, name = tempfile.mkstemp(suffix=".pdf", dir=incoming)
        with os.fdopen(descriptor, "wb") as out:
            out.write(head)
            while block := file.file.read(1 << 20):
                out.write(block)
        return Path(name)

    path = await asyncio.to_thread(store)
    try:
        filename = Path((file.filename or "document.pdf").replace("\\", "/")).name[:255]
        return await cancellable(request, services.library.import_pdf(path, filename, url, embedding_model))
    finally:
        await asyncio.to_thread(path.unlink, True)


@router.post("/documents/query", tags=["library"], response_model=AnswerResponse)
async def query_documents(body: DocumentQueryRequest, request: Request, services: ServicesDep):
    return await answer(request, services.assistant.query_library(body), body.stream)


@router.get("/documents", tags=["library"])
async def list_documents(
    services: ServicesDep,
    kind: Literal["webpage", "pdf", "selection", "ai_response", "research"] | None = None,
    limit: Annotated[int, Query(ge=1, le=1000)] = 200,
    offset: Annotated[int, Query(ge=0)] = 0,
) -> list[DocumentInfo]:
    return await asyncio.to_thread(services.library.list, kind, limit, offset)


@router.get("/documents/{document_id}", tags=["library"])
async def get_document(document_id: Id, services: ServicesDep) -> DocumentDetail:
    return await asyncio.to_thread(services.library.detail, document_id)


@router.delete("/documents/{document_id}", tags=["library"])
async def delete_document(document_id: Id, services: ServicesDep) -> Deleted:
    count = await asyncio.to_thread(services.library.delete, document_id)
    if not count:
        raise NotFound("This document is not in the library.")
    return Deleted(deleted=count)


@router.post("/knowledge/save", tags=["library"])
async def save_knowledge(body: KnowledgeSaveRequest, services: ServicesDep) -> SaveResponse:
    return await services.library.save(body)


@router.post("/knowledge/search", tags=["library"])
async def search_knowledge(body: KnowledgeSearchRequest, services: ServicesDep) -> SearchResponse:
    return await services.library.search(
        body.query,
        field=body.field,
        mode=body.mode,
        kinds=body.kinds,
        limit=body.limit,
        embedding_model=body.embedding_model,
    )


# ---- conversations ----------------------------------------------------------------------------------


@router.get("/conversations", tags=["conversations"])
async def list_conversations(
    services: ServicesDep,
    query: Annotated[str, Query(max_length=500)] = "",
    limit: Annotated[int, Query(ge=1, le=500)] = 100,
) -> list[ConversationInfo]:
    return await asyncio.to_thread(services.conversations.list, query, limit)


@router.get("/conversations/{conversation_id}", tags=["conversations"])
async def get_conversation(conversation_id: Id, services: ServicesDep) -> ConversationDetail:
    return await asyncio.to_thread(services.conversations.get, conversation_id)


@router.delete("/conversations/{conversation_id}", tags=["conversations"])
async def delete_conversation(conversation_id: Id, services: ServicesDep) -> Deleted:
    count = await asyncio.to_thread(services.conversations.delete, conversation_id)
    if not count:
        raise NotFound("This conversation does not exist.")
    return Deleted(deleted=count)


@router.delete("/data", tags=["status"])
async def delete_data(
    services: ServicesDep, what: Annotated[list[Literal["library", "conversations", "agent"]], Query(min_length=1)]
) -> Deleted:
    """Permanently delete whole categories of stored data."""
    count = 0
    if "library" in what:
        count += await asyncio.to_thread(services.library.delete, None)
    if "conversations" in what:
        count += await asyncio.to_thread(services.conversations.clear)
        services.assistant.pages.clear()
    if "agent" in what:
        count += await asyncio.to_thread(services.agent.clear)
    return Deleted(deleted=count)


# ---- agent ------------------------------------------------------------------------------------------


@router.post("/agent/plan", tags=["agent"])
async def agent_plan(body: AgentPlanRequest, request: Request, services: ServicesDep) -> AgentTurn:
    return await cancellable(request, services.agent.plan(body))


@router.post("/agent/execute", tags=["agent"])
async def agent_execute(body: AgentExecuteRequest, request: Request, services: ServicesDep) -> AgentTurn:
    if body.event == "observation" and body.observation is None:
        raise InvalidRequest("An observation is required.")
    return await cancellable(request, services.agent.execute(body))


@router.get("/agent/tasks/{task_id}", tags=["agent"])
async def agent_task(task_id: Id, services: ServicesDep) -> AgentTaskDetail:
    return await services.agent.detail(task_id)
