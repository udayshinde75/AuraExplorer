"""Process configuration, read once from the environment."""

from __future__ import annotations

import os
import secrets
import sys
from dataclasses import dataclass, field
from pathlib import Path
from urllib.parse import urlsplit

from pydantic import SecretStr

LOOPBACK_HOSTS = frozenset({"127.0.0.1", "localhost", "::1"})


def default_data_dir() -> Path:
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "AURA" / "backend"
    base = os.environ.get("XDG_DATA_HOME")
    return (Path(base) if base else Path.home() / ".local" / "share") / "AURA" / "backend"


def normalise_ollama_url(raw: str) -> str:
    """Accept what OLLAMA_HOST accepts: a bare host, host:port or a URL."""
    raw = raw.strip()
    if "://" not in raw:
        raw = "http://" + raw
    parts = urlsplit(raw)
    host = parts.hostname or "127.0.0.1"
    if host == "0.0.0.0":  # noqa: S104 - a listen address, never a destination
        host = "127.0.0.1"
    if ":" in host:
        host = f"[{host}]"
    return f"{parts.scheme}://{host}:{parts.port or 11434}"


def _csv(value: str) -> frozenset[str]:
    return frozenset(item.strip().lower() for item in value.split(",") if item.strip())


@dataclass(frozen=True)
class Settings:
    session_token: SecretStr
    token_was_generated: bool = False
    data_dir: Path = field(default_factory=default_data_dir)
    bind_host: str = "127.0.0.1"
    port: int = 0
    ollama_url: str = "http://127.0.0.1:11434"
    openai_url: str = "https://api.openai.com/v1"
    openai_api_key: SecretStr | None = None
    allowed_origins: frozenset[str] = frozenset()
    allowed_hosts: frozenset[str] = LOOPBACK_HOSTS
    agent_private_hosts: frozenset[str] = frozenset()
    max_body_bytes: int = 8 * 1024 * 1024
    max_upload_bytes: int = 100 * 1024 * 1024
    pdf_timeout_seconds: float = 120.0
    log_level: str = "INFO"

    @property
    def database_path(self) -> Path:
        return self.data_dir / "knowledge.db"

    @classmethod
    def from_env(cls) -> Settings:
        env = os.environ
        token = env.get("AURA_SESSION_TOKEN", "").strip()
        if token and len(token) < 32:
            raise ValueError("AURA_SESSION_TOKEN must be at least 32 characters")
        bind_host = env.get("AURA_BIND_HOST", "127.0.0.1")
        if bind_host not in LOOPBACK_HOSTS and env.get("AURA_CONTAINER") != "1":
            raise ValueError(
                "Refusing to bind to a non-loopback address. Only the container image (AURA_CONTAINER=1) may."
            )
        key = env.get("OPENAI_API_KEY", "").strip()
        return cls(
            session_token=SecretStr(token or secrets.token_urlsafe(32)),
            token_was_generated=not token,
            data_dir=Path(env["AURA_DATA_DIR"]) if env.get("AURA_DATA_DIR") else default_data_dir(),
            bind_host=bind_host,
            port=int(env.get("AURA_PORT", "0")),
            ollama_url=normalise_ollama_url(env.get("AURA_OLLAMA_URL") or env.get("OLLAMA_HOST") or "127.0.0.1:11434"),
            openai_url=(env.get("AURA_OPENAI_BASE_URL") or cls.openai_url).rstrip("/"),
            openai_api_key=SecretStr(key) if key else None,
            allowed_origins=_csv(env.get("AURA_ALLOWED_ORIGINS", "")),
            agent_private_hosts=_csv(env.get("AURA_AGENT_ALLOW_PRIVATE_HOSTS", "")),
            log_level=env.get("AURA_LOG_LEVEL", "INFO").upper(),
        )
