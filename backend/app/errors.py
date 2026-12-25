"""Structured errors. Every failure the API reports is an AppError or is mapped to one."""

from __future__ import annotations

from typing import Any


class AppError(Exception):
    status = 500
    code = "internal_error"

    def __init__(self, message: str, *, details: dict[str, Any] | None = None):
        super().__init__(message)
        self.message = message
        self.details = details or {}

    def payload(self, request_id: str = "") -> dict[str, Any]:
        return {
            "error": {
                "code": self.code,
                "message": self.message,
                "request_id": request_id,
                "details": self.details,
            }
        }


class InvalidRequest(AppError):
    status, code = 400, "invalid_request"


class NotFound(AppError):
    status, code = 404, "not_found"


class Conflict(AppError):
    status, code = 409, "conflict"


class PageContextRequired(AppError):
    """The client referred to a page by hash that this process no longer has. It must resend it."""

    status, code = 409, "page_context_required"


class PrivacyConsentRequired(AppError):
    """Private content would leave the device and the user has not agreed to that."""

    status, code = 403, "privacy_consent_required"


class CloudDisabled(AppError):
    status, code = 403, "cloud_disabled"


class DocumentError(AppError):
    status, code = 422, "document_error"


class ProviderError(AppError):
    status, code = 502, "provider_error"

    def __init__(self, message: str, *, provider: str, details: dict[str, Any] | None = None):
        super().__init__(message, details={"provider": provider, **(details or {})})
        self.provider = provider


class ProviderUnavailable(ProviderError):
    status, code = 503, "provider_unavailable"


class ProviderAuthError(ProviderError):
    status, code = 502, "provider_auth"


class ProviderRateLimited(ProviderError):
    status, code = 503, "provider_rate_limited"


class ProviderTimeout(ProviderError):
    status, code = 504, "provider_timeout"


class ModelNotFound(ProviderError):
    status, code = 503, "model_not_found"
