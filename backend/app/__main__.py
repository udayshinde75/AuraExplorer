"""Entry point: python -m app [--parent-pipe]

Prints one line, AURA_READY {"port": N}, when the socket is listening. With --parent-pipe the process ends
when its standard input closes, so it can never outlive the browser that started it.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import os
import socket
import sys
import threading

import uvicorn

from .config import Settings
from .logging_setup import configure_logging
from .main import create_app


def _listen(host: str, port: int) -> socket.socket:
    family = socket.AF_INET6 if ":" in host else socket.AF_INET
    # asyncio turns Nagle's algorithm off only for sockets that name the protocol. Without this, every answer
    # waits 40 ms for a delayed acknowledgement.
    sock = socket.socket(family, socket.SOCK_STREAM, socket.IPPROTO_TCP)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((host, port))
    sock.listen(128)
    return sock


def _write_token_file(settings: Settings) -> None:
    """For a backend started by hand: leave the generated token where only this user can read it."""
    settings.data_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
    path = settings.data_dir / "session-token"
    path.unlink(missing_ok=True)
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "w") as file:
        file.write(settings.session_token.get_secret_value())
    print(f"Session token written to {path}", file=sys.stderr)


def main() -> int:
    parser = argparse.ArgumentParser(prog="aura-backend")
    parser.add_argument("--parent-pipe", action="store_true", help="exit when standard input closes")
    args = parser.parse_args()

    try:
        settings = Settings.from_env()
    except ValueError as exc:
        print(f"Configuration error: {exc}", file=sys.stderr)
        return 2
    secrets = [settings.session_token.get_secret_value()]
    if settings.openai_api_key:
        secrets.append(settings.openai_api_key.get_secret_value())
    configure_logging(settings.log_level, secrets)
    # Child processes and crash reports must not inherit them.
    os.environ.pop("OPENAI_API_KEY", None)
    os.environ.pop("AURA_SESSION_TOKEN", None)
    if settings.token_was_generated:
        _write_token_file(settings)

    server = uvicorn.Server(
        uvicorn.Config(
            create_app(settings),
            log_config=None,
            access_log=False,
            server_header=False,
            timeout_graceful_shutdown=2,
        )
    )
    sock = _listen(settings.bind_host, settings.port)

    if args.parent_pipe:

        def watch_parent() -> None:
            sys.stdin.buffer.read()
            server.should_exit = True

        threading.Thread(target=watch_parent, daemon=True).start()

    print(f"AURA_READY {json.dumps({'port': sock.getsockname()[1]})}", flush=True)
    asyncio.run(server.serve(sockets=[sock]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
