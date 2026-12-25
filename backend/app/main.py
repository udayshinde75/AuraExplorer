"""Application factory."""

from __future__ import annotations

import logging
from collections.abc import AsyncIterator
from contextlib import asynccontextmanager

from fastapi import FastAPI, Request
from fastapi.exceptions import RequestValidationError
from fastapi.responses import JSONResponse, Response
from starlette.exceptions import HTTPException

from . import __version__
from .api.deps import ClientClosed, Services
from .api.routes import router
from .config import Settings
from .errors import AppError, InvalidRequest
from .providers.ollama_provider import OllamaProvider
from .providers.openai_provider import OpenAIProvider
from .providers.router import ProviderRouter
from .security import GatewayMiddleware

log = logging.getLogger("aura.api")


def create_app(settings: Settings, provider_router: ProviderRouter | None = None) -> FastAPI:
    providers = provider_router or ProviderRouter(
        OllamaProvider(settings.ollama_url), OpenAIProvider(settings.openai_url, settings.openai_api_key)
    )

    @asynccontextmanager
    async def lifespan(app: FastAPI) -> AsyncIterator[None]:
        app.state.services = Services.build(settings, providers)
        try:
            yield
        finally:
            await app.state.services.aclose()

    app = FastAPI(
        title="AURA backend",
        version=__version__,
        lifespan=lifespan,
        docs_url="/api/v1/docs",
        redoc_url=None,
        openapi_url="/api/v1/openapi.json",
        description="Local AI services for the AURA browser. Every request needs the session token as a bearer token.",
    )
    app.include_router(router)
    app.add_middleware(GatewayMiddleware, settings=settings)

    def request_id(request: Request) -> str:
        return getattr(request.state, "request_id", "")

    @app.exception_handler(AppError)
    async def app_error(request: Request, exc: AppError) -> JSONResponse:
        return JSONResponse(exc.payload(request_id(request)), status_code=exc.status)

    @app.exception_handler(RequestValidationError)
    async def validation_error(request: Request, exc: RequestValidationError) -> JSONResponse:
        # The rejected input itself is left out: it can be page content.
        problems = [{"field": ".".join(map(str, e["loc"][1:])), "problem": e["msg"]} for e in exc.errors()]
        error = InvalidRequest("The request is not valid.", details={"problems": problems[:20]})
        return JSONResponse(error.payload(request_id(request)), status_code=422)

    @app.exception_handler(HTTPException)
    async def http_error(request: Request, exc: HTTPException) -> JSONResponse:
        error = AppError(str(exc.detail))
        error.code = {404: "not_found", 405: "method_not_allowed", 413: "payload_too_large"}.get(
            exc.status_code, "http_error"
        )
        return JSONResponse(error.payload(request_id(request)), status_code=exc.status_code)

    @app.exception_handler(ClientClosed)
    async def client_closed(request: Request, exc: ClientClosed) -> Response:
        return Response(status_code=499)

    @app.exception_handler(Exception)
    async def unexpected(request: Request, exc: Exception) -> JSONResponse:
        log.error("unexpected error [%s]", request_id(request), exc_info=exc)
        return JSONResponse(
            AppError("Something went wrong in the AI backend.").payload(request_id(request)), status_code=500
        )

    return app
