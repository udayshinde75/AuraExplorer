"""The gateway every request passes: authentication, origin and host checks, size limits, request ids.

Written as plain ASGI so that streaming responses and client disconnects pass through untouched.
"""

from __future__ import annotations

import hmac
import json
import logging
import re
import time
import uuid
from contextvars import ContextVar
from urllib.parse import urlsplit

from starlette.exceptions import HTTPException

from .config import Settings

log = logging.getLogger("aura.gateway")
request_id_var: ContextVar[str] = ContextVar("request_id", default="")
_REQUEST_ID = re.compile(r"^[A-Za-z0-9\-_]{1,64}$")
TOO_LARGE = "The request body is too large."
UPLOAD_PATH = "/api/v1/documents/import"


class GatewayMiddleware:
    def __init__(self, app, settings: Settings):
        self.app = app
        self.settings = settings
        self._token = settings.session_token.get_secret_value().encode()

    def _reject_reason(self, headers: dict[bytes, bytes]) -> tuple[int, str, str] | None:
        # A hostile page can reach a loopback port. It cannot know the token, always sends Origin on
        # cross-origin POSTs, and with DNS rebinding sends its own name as Host.
        host = urlsplit("//" + headers.get(b"host", b"").decode("latin-1")).hostname or ""
        if host not in self.settings.allowed_hosts:
            return 403, "forbidden_host", "This host name is not allowed."
        origin = headers.get(b"origin")
        if origin is not None and origin.decode("latin-1").lower() not in self.settings.allowed_origins:
            return 403, "forbidden_origin", "Requests from web origins are not allowed."
        scheme, _, token = headers.get(b"authorization", b"").partition(b" ")
        if scheme.lower() != b"bearer" or not hmac.compare_digest(token.strip(), self._token):
            return 401, "unauthorized", "A valid session token is required."
        return None

    async def __call__(self, scope, receive, send):
        if scope["type"] == "websocket":
            await send({"type": "websocket.close", "code": 1008})
            return
        if scope["type"] != "http":
            await self.app(scope, receive, send)
            return

        headers = dict(scope["headers"])
        supplied = headers.get(b"x-request-id", b"").decode("latin-1")
        request_id = supplied if _REQUEST_ID.match(supplied) else uuid.uuid4().hex
        request_id_var.set(request_id)
        scope.setdefault("state", {})["request_id"] = request_id
        started = time.perf_counter()
        status = 0

        async def send_wrapped(message):
            nonlocal status
            if message["type"] == "http.response.start":
                status = message["status"]
                message["headers"] = [
                    *message.get("headers", []),
                    (b"x-request-id", request_id.encode()),
                    (b"x-content-type-options", b"nosniff"),
                    (b"cache-control", b"no-store"),
                ]
            await send(message)

        async def respond(code: int, error: str, text: str):
            body = json.dumps(
                {"error": {"code": error, "message": text, "request_id": request_id, "details": {}}}
            ).encode()
            await send_wrapped(
                {
                    "type": "http.response.start",
                    "status": code,
                    "headers": [
                        (b"content-type", b"application/json"),
                        (b"content-length", str(len(body)).encode()),
                    ],
                }
            )
            await send_wrapped({"type": "http.response.body", "body": body})

        limit = self.settings.max_upload_bytes if scope["path"] == UPLOAD_PATH else self.settings.max_body_bytes
        received = 0

        async def receive_limited():
            nonlocal received
            message = await receive()
            if message["type"] == "http.request":
                received += len(message.get("body", b""))
                if received > limit:
                    raise HTTPException(413, TOO_LARGE)  # turned into a structured error by the app
            return message

        try:
            rejection = self._reject_reason(headers)
            declared = headers.get(b"content-length", b"0")
            if rejection:
                await respond(*rejection)
            elif declared.isdigit() and int(declared) > limit:
                await respond(413, "payload_too_large", TOO_LARGE)
            else:
                await self.app(scope, receive_limited, send_wrapped)
        finally:
            # The path carries no query string, page address or content.
            log.info(
                "%s %s -> %s in %.0f ms [%s]",
                scope["method"],
                scope["path"],
                status,
                (time.perf_counter() - started) * 1000,
                request_id,
            )
