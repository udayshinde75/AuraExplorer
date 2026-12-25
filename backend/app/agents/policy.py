"""What the agent may do without asking, may do after asking, and may never do.

The central idea is provenance. Page text can talk the model into almost anything, so the model's word is
worth nothing here. An address or a typed value is harmless only if it demonstrably did not come from the
model combining things it read: it was in the user's instruction, in the plan the user approved, or it is an
unmodified link of a visited page. Everything else needs the user's approval. The browser applies its own,
independent checks to the live element before it acts (see AgentPolicy in the C++ code).
"""

from __future__ import annotations

import ipaddress
import re
from collections.abc import Iterable
from dataclasses import dataclass
from urllib.parse import unquote_plus, urlsplit, urlunsplit

ALLOWED_SCHEMES = frozenset({"http", "https"})
_LOCAL_SUFFIXES = (".localhost", ".local", ".internal", ".lan", ".home", ".home.arpa", ".intranet")
_URL_IN_TEXT = re.compile(r"\bhttps?://[^\s<>\"')\]]+", re.IGNORECASE)
_DOMAIN_IN_TEXT = re.compile(
    r"\b(?:[a-z0-9](?:[a-z0-9-]*[a-z0-9])?\.)+[a-z]{2,24}\b(?:/[^\s<>\"')\]]*)?", re.IGNORECASE
)


class PolicyViolation(ValueError):
    """Never allowed, with or without approval."""


@dataclass(frozen=True)
class Decision:
    requires_approval: bool
    reason: str = ""


def is_private_host(host: str) -> bool:
    host = host.strip("[]").rstrip(".").lower()
    if not host or host == "localhost" or host.endswith(_LOCAL_SUFFIXES):
        return True
    candidate = host
    if re.fullmatch(r"(0x[0-9a-f]+|\d+)", host):  # http://2130706433/ and http://0x7f000001/ are 127.0.0.1
        try:
            candidate = str(ipaddress.IPv4Address(int(host, 0)))
        except ValueError:
            return True
    try:
        address = ipaddress.ip_address(candidate)
    except ValueError:
        # Not a plain address. Names without a dot are intranet names; dotted numbers with unusual parts
        # (127.1, 0177.0.0.1) are alternative spellings of addresses.
        return "." not in host or bool(re.fullmatch(r"[0-9a-fx.]+", host) and host.replace(".", "").isdigit())
    mapped = getattr(address, "ipv4_mapped", None)
    return not (mapped or address).is_global


def validate_url(url: str, allowed_private: Iterable[str] = ()) -> str:
    """The canonical form of an address the agent may open at all, or PolicyViolation."""
    url = url.strip()
    if any(ord(c) < 33 or ord(c) == 127 for c in url) or "\\" in url:
        raise PolicyViolation("The address contains characters that are not allowed.")
    try:
        parts = urlsplit(url)
        port = parts.port
    except ValueError as exc:
        raise PolicyViolation("The address is not valid.") from exc
    if parts.scheme.lower() not in ALLOWED_SCHEMES:
        raise PolicyViolation(f"Addresses of type '{parts.scheme[:20] or 'unknown'}:' are blocked for the agent.")
    if parts.username is not None or parts.password is not None:
        raise PolicyViolation("Addresses that contain credentials are blocked.")
    host = (parts.hostname or "").lower()
    if not host:
        raise PolicyViolation("The address has no host.")
    allowed = set(allowed_private)
    if is_private_host(host) and host not in allowed and f"{host}:{port}" not in allowed:
        raise PolicyViolation("Addresses on this computer or a private network are blocked for the agent.")
    netloc = f"[{host}]" if ":" in host else host
    if port and port != {"http": 80, "https": 443}[parts.scheme.lower()]:
        netloc += f":{port}"
    return urlunsplit((parts.scheme.lower(), netloc, parts.path or "/", parts.query, ""))


def same_page_key(url: str) -> str:
    """Identity for provenance: ignores only what cannot carry information (scheme upgrade, trailing slash)."""
    parts = urlsplit(url)
    return f"{parts.netloc.lower()}{(parts.path or '/').rstrip('/')}?{parts.query}"


def urls_in_text(text: str) -> list[str]:
    """Addresses the user wrote, with or without a scheme."""
    found = [u.rstrip(".,;:!?") for u in _URL_IN_TEXT.findall(text)]
    rest = _URL_IN_TEXT.sub(" ", text)
    found += [f"https://{d.rstrip('.,;:!?')}" for d in _DOMAIN_IN_TEXT.findall(rest)]
    return found


def judge_navigation(url: str, *, known: set[str], user_hosts: set[str], search_url: str) -> Decision:
    parts = urlsplit(url)
    if same_page_key(url) in known:
        return Decision(False)
    search = urlsplit(search_url)
    if search.hostname and parts.hostname == search.hostname and parts.path.rstrip("/") == search.path.rstrip("/"):
        return Decision(False)
    host = parts.hostname or ""
    if host in user_hosts and not parts.query:
        return Decision(False)
    return Decision(
        True, f"This address on {host} is not in your instruction, not in the plan and not a link of a visited page."
    )


def judge_fill(value: str, instruction: str) -> Decision:
    def flat(text: str) -> str:
        return " ".join(unquote_plus(text).lower().split())

    if flat(value) and flat(value) in flat(instruction):
        return Decision(False)
    return Decision(True, "The text to type is not part of your instruction.")


# Controls that only change what is visible. Any other button might send, buy or delete something.
_HARMLESS_KINDS = frozenset({"link", "toggle", "tab"})


def judge_click(kind: str) -> Decision:
    if kind in _HARMLESS_KINDS:
        return Decision(False)
    return Decision(True, "Pressing this control may submit or change something.")
