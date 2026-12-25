"""The complete set of tools the agent has, and strict validation of their arguments."""

from __future__ import annotations

from collections.abc import Sequence
from typing import Annotated, Any, Literal

from pydantic import BaseModel, ConfigDict, Field, StringConstraints, ValidationError

# Assigned by the browser when it reports an element. The model can only repeat one, never invent a selector.
ElementRef = Annotated[str, StringConstraints(pattern=r"^e\d{1,6}$")]
TabId = Annotated[int, Field(ge=1, le=1_000_000)]


class _Args(BaseModel):
    model_config = ConfigDict(extra="forbid", str_strip_whitespace=True)


class NoArgs(_Args):
    pass


class UrlArgs(_Args):
    url: str = Field(min_length=1, max_length=2048)


class RefArgs(_Args):
    ref: ElementRef


class FillArgs(_Args):
    ref: ElementRef
    value: str = Field(max_length=2000)


class ScrollArgs(_Args):
    direction: Literal["up", "down", "top", "bottom"] = "down"


class TabArgs(_Args):
    tab_id: TabId


TOOLS: dict[str, tuple[type[_Args], str]] = {
    "navigate": (UrlArgs, "open a URL in the current tab (tool_url)"),
    "create_tab": (UrlArgs, "open a URL in a new tab and switch to it (tool_url)"),
    "get_page_content": (NoArgs, "read the text of the current page"),
    "extract_links": (NoArgs, "list the links of the current page"),
    "click": (RefArgs, "click a link, button or control by its element id (tool_ref)"),
    "fill": (FillArgs, "type text into an input field by its element id (tool_ref, tool_value)"),
    "scroll": (
        ScrollArgs,
        "make a page load more content; reading returns the whole page anyway (tool_direction: up, down, top, bottom)",
    ),
    "switch_tab": (TabArgs, "switch to another tab (tool_tab_id)"),
    "close_tab": (TabArgs, "close a tab that you opened (tool_tab_id)"),
    "get_current_url": (NoArgs, "get the address of the current page"),
    "get_page_title": (NoArgs, "get the title of the current page"),
}
FINISH = "finish"


class ToolError(ValueError):
    """The model asked for something invalid. The message goes back to the model."""


def parse_arguments(tool: str, raw: dict[str, Any]) -> dict[str, Any]:
    if tool not in TOOLS:
        raise ToolError(f"Unknown tool '{str(tool)[:40]}'. Available: {', '.join(TOOLS)}.")
    model, _ = TOOLS[tool]
    raw = {k.removeprefix("tool_"): v for k, v in raw.items()}
    # The decision schema is flat, so empty values of other tools' arguments are normal and dropped.
    relevant = {k: v for k, v in raw.items() if k in model.model_fields and v not in (None, "")}
    if tool == "fill" and "value" in raw:
        relevant["value"] = raw["value"]
    try:
        return model(**relevant).model_dump()
    except ValidationError as exc:
        problems = "; ".join(f"{'.'.join(map(str, e['loc']))}: {e['msg']}" for e in exc.errors())
        raise ToolError(f"Invalid arguments for {tool}: {problems}") from exc


def decision_schema(tools: Sequence[str], refs: Sequence[str]) -> dict[str, Any]:
    """The shape of the next decision, limited to tools and element ids that exist right now.

    Flat on purpose: small local models fill flat objects far more reliably than unions. Ollama generates keys in
    alphabetical order, so the names make the model think first, then choose the tool, then its arguments.
    The lengths are limited because a model that thinks at length reaches the token limit before the tool.
    """
    return {
        "type": "object",
        "additionalProperties": False,
        "properties": {
            "thought": {"type": "string", "maxLength": 240},
            "tool": {"type": "string", "enum": list(tools)},
            "tool_direction": {"type": "string", "enum": ["", "up", "down", "top", "bottom"]},
            "tool_ref": {"type": "string", "enum": ["", *refs]},
            "tool_tab_id": {"type": "integer"},
            "tool_url": {"type": "string", "maxLength": 300},
            "tool_value": {"type": "string", "maxLength": 500},
        },
        "required": ["thought", "tool", "tool_direction", "tool_ref", "tool_tab_id", "tool_url", "tool_value"],
    }


def plan_schema() -> dict[str, Any]:
    text = {"type": "string"}
    return {
        "type": "object",
        "additionalProperties": False,
        "properties": {
            "goal": text,
            "steps": {
                "type": "array",
                "minItems": 1,
                "maxItems": 10,
                "items": {
                    "type": "object",
                    "additionalProperties": False,
                    "properties": {"description": text, "url": text},
                    "required": ["description", "url"],
                },
            },
            "topic": text,
        },
        "required": ["goal", "steps", "topic"],
    }
