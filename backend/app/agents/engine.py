"""The agent: plan, execute, observe, reason, complete.

The backend decides on one action at a time and the browser carries it out. The model proposes; this module
validates the proposal, applies the policy, records everything, and only then hands an action to the browser.
"""

from __future__ import annotations

import asyncio
import json
import logging
import re
import uuid
from collections.abc import Sequence
from contextlib import aclosing
from typing import Any
from urllib.parse import parse_qsl, quote_plus, urljoin, urlsplit

from pydantic import BaseModel, Field, ValidationError

from ..api.schemas import (
    AgentAction,
    AgentActionRecord,
    AgentExecuteRequest,
    AgentObservation,
    AgentPlanRequest,
    AgentPlanStep,
    AgentTaskDetail,
    AgentTurn,
    AiOptions,
    AnswerResponse,
    KnowledgeSaveRequest,
    PageContent,
    SaveKind,
    SourceRef,
    TaskKind,
)
from ..config import Settings
from ..documents.library import Library
from ..errors import Conflict, InvalidRequest, NotFound, ProviderError
from ..orchestration import prompts
from ..orchestration.assistant import Assistant, Turn, attribute_notes
from ..orchestration.context import ContextBundle, Source, build_page_context
from ..orchestration.html_cleaner import normalise_text, prepare_page
from ..providers.base import ChatMessage
from ..providers.router import ProviderRouter, Route
from ..rag.lexical import bm25_scores
from ..storage.database import Database, utc_now
from . import policy
from .policy import PolicyViolation
from .tools import FINISH, TOOLS, ToolError, decision_schema, parse_arguments, plan_schema

log = logging.getLogger("aura.agent")
MAX_KNOWN_URLS = 3000
MAX_INVALID = 3
MAX_OFFERED_LINKS = 8  # a small model does not reliably pick the best of a long list
_NUMBERS = {"two": 2, "three": 3, "four": 4, "five": 5, "six": 6, "seven": 7, "eight": 8, "nine": 9, "ten": 10}
_WANTED = re.compile(
    rf"\b({'|'.join(_NUMBERS)}|[2-9]|10)\s+(?:[\w+#-]+\s+){{0,3}}?"
    r"(?:sources|articles|pages|papers|posts|sites|websites|documents|documentations|guides|tutorials)\b",
    re.IGNORECASE,
)
_INTERACTS = re.compile(
    r"\b(fill|submit|send|click|press|sign|log ?in|book|buy|order|register|subscribe|enter|type|form)\b", re.IGNORECASE
)
_SAVE = re.compile(r"\b(save|store|remember|keep|add to (my |the )?library)\b", re.IGNORECASE)


class Note(BaseModel):
    url: str
    title: str
    text: str
    excerpt: str = ""
    named: bool = Field(default=False, description="The user or the plan named this address")


class State(BaseModel):
    """What the agent knows. Persisted with the task after every turn."""

    topic: str = Field(default="", description="What the report is about, without the browsing part of the task")
    current_url: str = ""
    current_title: str = ""
    named: bool = Field(default=False, description="The current page was opened because the plan names it")
    tabs: dict[int, str] = Field(default_factory=dict)
    current_tab: int | None = None
    known: list[str] = Field(default_factory=list, description="Provenance keys the policy accepts")
    user_hosts: list[str] = Field(default_factory=list)
    links: list[dict[str, str]] = Field(default_factory=list)
    controls: list[dict[str, str]] = Field(default_factory=list)
    seen_links: dict[str, str] = Field(default_factory=dict, description="Links of all visited pages: url -> text")
    notes: list[Note] = Field(default_factory=list)
    read: list[str] = Field(default_factory=list)
    opened: list[str] = Field(default_factory=list, description="Requested addresses, which may have redirected")
    search_failed: bool = False
    starts: list[str] = Field(default_factory=list, description="Pages the user or the plan named, as they loaded")
    warnings: list[str] = Field(default_factory=list)
    provider: str = ""
    model: str = ""
    result_sources: list[SourceRef] = Field(default_factory=list)
    saved_document_id: str | None = None

    def know(self, url: str) -> None:
        key = policy.same_page_key(url)
        if key not in self.known and len(self.known) < MAX_KNOWN_URLS:
            self.known.append(key)


class Task(BaseModel):
    id: str
    instruction: str
    goal: str
    plan: list[AgentPlanStep]
    status: str
    current_step: int = 0
    options: AgentPlanRequest
    state: State
    result: str = ""
    created_at: str
    updated_at: str


class AgentEngine:
    def __init__(
        self, db: Database, router: ProviderRouter, assistant: Assistant, library: Library, settings: Settings
    ):
        self._db = db
        self._router = router
        self._assistant = assistant
        self._library = library
        self._private_hosts = settings.agent_private_hosts
        self._locks: dict[str, asyncio.Lock] = {}

    # ---- plan ---------------------------------------------------------------------------------------

    async def plan(self, request: AgentPlanRequest) -> AgentTurn:
        try:
            policy.validate_url(request.search_url, self._private_hosts)
        except PolicyViolation as exc:
            raise InvalidRequest(f"search_url: {exc}") from exc
        route = await self._route(request.ai)
        # Only the user's own words are in this prompt, never page content. That is what makes the plan, and
        # the addresses in it, trustworthy once the user has approved it.
        tools = "\n".join(f"- {name}: {text}" for name, (_, text) in TOOLS.items())
        system = (
            "You plan tasks for a web browsing agent. Break the user's instruction into 2 to 6 short, concrete steps. "
            "Give a url for a step only if the user named that address or you are certain it exists; otherwise use an "
            f"empty string and plan a web search. The agent has only these tools:\n{tools}\n"
            "It writes the final report itself, so the last step is always to compare the findings and report. "
            "'topic' names the subject matter in a few words, such as 'solar panel prices', without words about "
            "searching, articles, comparing or saving."
        )
        reply = await self._json(route, system, request.instruction, plan_schema(), 700)
        state = State(
            current_url=request.current_url,
            topic=_topic(str(reply.get("topic", ""))),
            provider=route.provider.name,
            model=route.model,
        )
        for url in policy.urls_in_text(request.instruction):
            try:
                state.know(policy.validate_url(url, self._private_hosts))
                state.user_hosts.append(urlsplit(url).hostname or "")
            except PolicyViolation:
                continue
        steps = []
        for raw in reply.get("steps", [])[:10]:
            description = normalise_text(str(raw.get("description", "")))[:300]
            url = str(raw.get("url", "")).strip()
            try:
                url = policy.validate_url(url, self._private_hosts) if url else ""
            except PolicyViolation:
                url = ""
            if state.user_hosts and policy.same_page_key(url) not in state.known:
                # The user named where to start, so the model adds nothing. Seen: "article1.html" next to the named
                # page, and "library.com/save" for "save it to the library". Links lead to the real pages.
                url = ""
            if description:
                steps.append(AgentPlanStep(description=description, url=url))
        if not steps:
            raise ProviderError("The model did not produce a usable plan.", provider=route.provider.name)
        now = utc_now()
        task = Task(
            id=uuid.uuid4().hex,
            instruction=request.instruction,
            goal=normalise_text(str(reply.get("goal", "")))[:500] or request.instruction[:500],
            plan=steps,
            status="awaiting_plan_approval",
            options=request,
            state=state,
            created_at=now,
            updated_at=now,
        )
        await asyncio.to_thread(self._insert, task)
        return self._turn(task, "plan", message="Review the plan. Nothing happens until you approve it.")

    # ---- execute ------------------------------------------------------------------------------------

    async def execute(self, request: AgentExecuteRequest) -> AgentTurn:
        lock = self._locks.setdefault(request.task_id, asyncio.Lock())
        if lock.locked() and request.event != "cancel":
            raise Conflict("This task is already working on a step.")
        if request.event == "cancel":
            return await self._cancel(request.task_id)
        async with lock:
            task = await asyncio.to_thread(self._load, request.task_id)
            if request.ai is not None:
                task.options = task.options.model_copy(update={"ai": request.ai})
            if request.event == "approve_plan":
                if task.status != "awaiting_plan_approval":
                    raise Conflict(f"The plan cannot be approved: the task is {task.status}.")
                for step in task.plan:
                    if step.url:
                        task.state.know(step.url)
                task.status = "running"
            elif request.event == "resume":
                # After a provider failure: the last result is recorded, only the next decision is missing.
                if task.status != "running" or await asyncio.to_thread(self._open_action, task.id):
                    raise Conflict("There is nothing to resume.")
            else:
                assert request.observation is not None
                if task.status not in ("running", "awaiting_action_approval"):
                    raise Conflict(f"The task is {task.status}.")
                await self._observe(task, request.observation)
            return await self._reason(task)

    async def _cancel(self, task_id: str) -> AgentTurn:
        task = await asyncio.to_thread(self._load, task_id)
        if task.status not in ("completed", "failed", "cancelled"):
            task.status = "cancelled"
            await asyncio.to_thread(self._save, task)
        return self._turn(task, "complete", message="The task was stopped.")

    async def _route(self, ai: AiOptions) -> Route:
        return await self._router.resolve(TaskKind.AGENT, ai)

    # ---- observe ------------------------------------------------------------------------------------

    async def _observe(self, task: Task, observation: AgentObservation) -> None:
        action = await asyncio.to_thread(self._open_action, task.id)
        if action is None or action["id"] != observation.action_id:
            raise Conflict("This result does not belong to the pending action.")
        if action["approval_state"] == "pending" and observation.approval == "not_required" and observation.ok:
            # The browser must not have run this. Do not accept the result as if it had been approved.
            raise Conflict("This action needs the user's approval before it runs.")
        denied = observation.approval == "denied"
        status = "denied" if denied else ("succeeded" if observation.ok else "failed")
        summary = "The user did not allow this." if denied else ""
        if not denied and observation.ok:
            summary = await self._absorb(task, action["tool"], json.loads(action["arguments"]), observation.data)
        elif not denied:
            summary = f"Failed: {normalise_text(observation.error)[:300] or 'unknown error'}"
            self._absorb_failure(task, action["tool"], json.loads(action["arguments"]), observation.data)
        await asyncio.to_thread(self._close_action, action["id"], observation, status, summary)
        task.status = "running"

    def _absorb_failure(self, task: Task, tool: str, arguments: dict[str, Any], data: dict[str, Any]) -> None:
        state = task.state
        if tool in ("navigate", "create_tab", "click") and data.get("url"):
            # The tab shows an error now, not the page whose links and controls are known.
            state.current_url, state.current_title, state.links, state.controls = "", "", [], []
            state.search_failed |= _same_endpoint(str(arguments.get("url", "")), task.options.search_url)

    async def _absorb(self, task: Task, tool: str, arguments: dict[str, Any], data: dict[str, Any]) -> str:
        """Update the agent's knowledge from a tool result. Everything in `data` is untrusted."""
        state = task.state
        if isinstance(data.get("tab_id"), int):
            state.current_tab = data["tab_id"]
        url, title = str(data.get("url", ""))[:2048], prompts.one_line(normalise_text(str(data.get("title", ""))))
        if url and tool != "close_tab":
            if url != state.current_url:
                state.links, state.controls = [], []
            state.current_url, state.current_title = url, title
        if state.current_tab is not None and tool != "close_tab":
            state.tabs[state.current_tab] = title or url
        if tool == "close_tab":
            state.tabs.pop(int(arguments["tab_id"]), None)
            return "Closed the tab."
        if "links" in data or "controls" in data:
            self._absorb_elements(state, data)
        if tool == "get_page_content":
            return await self._read_page(task, data)
        if tool == "extract_links":
            return f"Found {len(state.links)} links on this page."
        if tool in ("navigate", "create_tab", "click", "switch_tab"):
            return f"Now at '{title}' ({url})."
        if tool in ("get_current_url", "get_page_title"):
            return f"The page is '{title}' ({url})."
        return "Done."

    def _absorb_elements(self, state: State, data: dict[str, Any]) -> None:
        links = []
        for raw in data.get("links") or []:
            if not isinstance(raw, dict) or not re.fullmatch(r"e\d{1,6}", str(raw.get("ref", ""))):
                continue
            try:
                url = policy.validate_url(urljoin(state.current_url, str(raw.get("url", ""))), self._private_hosts)
            except (PolicyViolation, ValueError):
                continue
            links.append({"ref": raw["ref"], "text": normalise_text(str(raw.get("text", "")))[:120], "url": url})
            state.know(url)
            if len(state.seen_links) < 1000:
                state.seen_links.setdefault(url, links[-1]["text"])
        state.links = links[:400] or state.links
        controls = []
        for raw in (data.get("controls") or [])[:80]:
            if isinstance(raw, dict) and re.fullmatch(r"e\d{1,6}", str(raw.get("ref", ""))):
                kind = re.sub(r"[^a-z -]", "", str(raw.get("kind", "")).lower())[:30]
                label = normalise_text(str(raw.get("label", "")))[:100]
                controls.append({"ref": raw["ref"], "kind": kind, "label": label})
        state.controls = controls or state.controls

    async def _read_page(self, task: Task, data: dict[str, Any]) -> str:
        """Take notes on the page right away, so raw page text never has to stay in the agent's context."""
        state = task.state
        try:
            page = PageContent(**{k: v for k, v in data.items() if k in PageContent.model_fields})
        except ValidationError:
            return "The page content could not be read."
        page = await asyncio.to_thread(prepare_page, page)
        page = page.model_copy(update={"title": prompts.one_line(page.title)})
        if any(prompts.looks_like_injection(f"{s.heading}\n{s.text}") for s in page.sections):
            warning = f"{page.url}: {prompts.INJECTION_WARNING}"
            if warning not in state.warnings:
                state.warnings.append(warning)
        state.read.append(policy.same_page_key(page.url))
        if state.named:
            state.starts.append(page.url)
        route = await self._route(task.options.ai)
        budget = min(route.input_budget - 400, 3500)
        bundle = await asyncio.to_thread(build_page_context, page, task.instruction, budget)
        if not bundle.sources:
            return f"'{page.title}' has no readable text."
        if _same_endpoint(page.url, task.options.search_url):
            return f"This is a page of search results with {len(state.links)} links."
        text = "\n\n".join(f"{s.heading}\n{s.text}" if s.heading else s.text for s in bundle.sources)
        if _is_link_list(text, [link["text"] for link in state.links]):
            return f"'{page.title}' mainly lists links. Open the ones that matter."
        source = Source(1, page.title, page.url, text)
        question = prompts.report_question(task.instruction, task.state.topic)
        prompt = f"{prompts.render_sources([source])}\n\nQuestion: {question}\n\nWrite the notes now."
        reply = await route.provider.generate(
            route.request(
                [ChatMessage("system", f"{prompts.NOTES_ROLE}\n\n{prompts.RULES}"), ChatMessage("user", prompt)],
                max_tokens=min(350, route.output_tokens),
            )
        )
        notes = attribute_notes(reply, 1, f"{page.title}\n{text}")
        if not notes:
            return f"Read '{page.title}': nothing relevant to the task."
        state.notes = [n for n in state.notes if n.url != page.url]
        # The page text is kept with the notes so the final report can be checked against it.
        state.notes.append(Note(url=page.url, title=page.title, text=text[:12000], excerpt=notes, named=state.named))
        return f"Read '{page.title}' and took notes."

    # ---- reason -------------------------------------------------------------------------------------

    async def _reason(self, task: Task) -> AgentTurn:
        await asyncio.to_thread(self._save, task)
        history = await asyncio.to_thread(self._history, task.id)
        if len(history) >= task.options.max_steps:
            return await self._complete(task, "The step limit was reached. This is what was found until then.")

        automatic = self._obvious_next(task, history)
        if automatic is None and _has_enough(task):
            return await self._complete(task, "")
        if automatic is not None:
            tool, arguments, reason = automatic
            return await self._issue(task, len(history) + 1, tool, arguments, reason)

        route = await self._route(task.options.ai)
        task.state.provider, task.state.model = route.provider.name, route.model
        feedback, offered = "", _offered(task)
        for _ in range(MAX_INVALID):
            reply = await self._json(
                route,
                self._system(),
                self._situation(task, history, feedback),
                decision_schema(*_choices(task.state, history, [url for url, _ in offered])),
                400,
            )
            tool, reason = str(reply.get("tool", "")), normalise_text(str(reply.get("thought", "")))[:300]
            if tool == FINISH:
                if task.state.notes or len(history) >= 3:
                    return await self._complete(task, "")
                feedback = "You have not read any page yet, so you cannot finish. Open and read one first."
                continue
            try:
                tool, reply = _click_by_address(task.state, tool, reply)
                arguments = parse_arguments(tool, reply)
                self._check_state(task.state, tool, arguments, history, task.options.search_url)
                return await self._issue(task, len(history) + 1, tool, arguments, reason)
            except (ToolError, PolicyViolation) as exc:
                feedback = str(exc)
                log.info("rejected proposal for %s: %s: %s", task.id, tool[:40], feedback[:120])
                if task.state.notes and not task.state.controls and not _unread(task.state):
                    # Everything there is has been read. Asking again would only cost minutes on a slow machine.
                    return await self._complete(task, "")
        if task.state.notes:
            return await self._complete(task, "The agent found no further valid step and reports what it has.")
        if links := _ranked_unread(task):
            # Better than giving up: the link that fits the task best. It was found on a page, so the usual rules hold.
            return await self._issue(
                task, len(history) + 1, "navigate", {"url": links[0][0]}, "The best matching link."
            )
        task.status = "failed"
        task.result = f"The model could not choose a valid next step. Last problem: {feedback}"
        await asyncio.to_thread(self._save, task)
        return self._turn(task, "complete", message=task.result)

    def _obvious_next(self, task: Task, history: list[AgentActionRecord]) -> tuple[str, dict, str] | None:
        """Steps that need no model call: read what was just opened, open the addresses of the approved plan."""
        state = task.state
        if history and history[-1].status == "succeeded" and history[-1].tool in ("navigate", "create_tab", "click"):
            if policy.same_page_key(state.current_url) not in state.read and state.current_url.startswith("http"):
                return "get_page_content", {}, "Read the page that was just opened."
        tried = {policy.same_page_key(h.arguments["url"]) for h in history if "url" in h.arguments}
        for step in task.plan:
            if step.url and policy.same_page_key(step.url) not in tried:
                return "create_tab", {"url": step.url}, f"Plan: {step.description}"
        # "Open this index and find three articles": what lies below the index and fits the topic is what was meant.
        if _wanted_sources(task) and not _has_enough(task) and (ranked := _ranked_unread(task)):
            url, text, score = ranked[0]
            if score > 1.0 and _nearness(url, state.starts) == 1.0:
                return "navigate", {"url": url}, f"'{text}' is listed below the page to start from and fits the topic."
        return None

    def _check_state(
        self, state: State, tool: str, arguments: dict, history: list[AgentActionRecord], search_url: str
    ) -> None:
        if tool in ("click", "fill"):
            refs = {e["ref"] for e in (state.controls if tool == "fill" else state.controls + state.links)}
            if arguments["ref"] not in refs:
                raise ToolError(f"There is no element '{arguments['ref']}' for {tool} on the current page.")
        if tool in ("switch_tab", "close_tab") and arguments["tab_id"] not in state.tabs:
            raise ToolError(f"There is no tab {arguments['tab_id']}. Open tabs: {sorted(state.tabs)}.")
        if tool in ("navigate", "create_tab"):
            url = policy.validate_url(arguments["url"], self._private_hosts)
            if _same_endpoint(url, search_url):
                url = _plain_search(url, search_url)
            arguments["url"] = url
            if policy.same_page_key(url) in state.read:
                raise ToolError("You have already read that page. Choose another one, or finish.")
            if policy.same_page_key(url) in state.opened:
                raise ToolError("You have already opened that address. Choose another one, or finish.")
            if _same_endpoint(url, search_url):
                if state.search_failed:
                    raise ToolError("The search engine cannot be reached. Open a listed link, or finish.")
                if not any(value.strip() for _, value in parse_qsl(urlsplit(url).query)):
                    raise ToolError("The search has no words. Add them to the address, or finish.")
            elif policy.same_page_key(url) not in state.known and urlsplit(url).netloc in {
                key.split("/")[0] for key in state.read
            }:
                # Models make up addresses that look like the ones they saw.
                raise ToolError("No page links to that address. Use an address that is listed, or finish.")
        if tool == "get_page_content" and policy.same_page_key(state.current_url) in state.read:
            raise ToolError("You have already read this page. Open another one, or finish.")
        if tool == "scroll" and policy.same_page_key(state.current_url) in state.read:
            raise ToolError("You have read this whole page, scrolling shows nothing new. Open another one, or finish.")
        same = [h for h in history[-6:] if h.tool == tool and h.arguments == arguments]
        if len(same) >= 2 or (same and same[-1].status in ("failed", "denied")):
            raise ToolError("You already tried exactly this. Choose something different, or finish.")

    async def _issue(self, task: Task, step: int, tool: str, arguments: dict[str, Any], reason: str) -> AgentTurn:
        decision = policy.Decision(False)
        if tool in ("navigate", "create_tab"):
            decision = policy.judge_navigation(
                arguments["url"],
                known=set(task.state.known),
                user_hosts=set(task.state.user_hosts),
                search_url=task.options.search_url,
            )
        elif tool == "fill":
            decision = policy.judge_fill(arguments["value"], task.instruction)
        elif tool == "click":
            kind = next((c["kind"] for c in task.state.controls if c["ref"] == arguments["ref"]), "link")
            decision = policy.judge_click(kind)
        task.status = "awaiting_action_approval" if decision.requires_approval else "running"
        task.current_step = step
        if tool in ("navigate", "create_tab", "click"):
            links = {x["ref"]: x["url"] for x in task.state.links}
            address = arguments.get("url") or links.get(arguments.get("ref", ""), "")
            task.state.named = any(address == s.url for s in task.plan)
            if address:
                task.state.opened.append(policy.same_page_key(address))

        def store() -> int:
            with self._db.write() as conn:
                # Cancelled while the model was thinking: do not hand out another action.
                row = conn.execute("SELECT status FROM agent_tasks WHERE id = ?", (task.id,)).fetchone()
                if row is None or row["status"] == "cancelled":
                    return 0
                self._save(task)
                cursor = conn.execute(
                    "INSERT INTO agent_actions (task_id, step, tool, arguments, reason, approval_state,"
                    " approval_reason, status, created_at) VALUES (?,?,?,?,?,?,?,'issued',?)",
                    (
                        task.id,
                        step,
                        tool,
                        json.dumps(arguments, ensure_ascii=False),
                        reason,
                        "pending" if decision.requires_approval else "not_required",
                        decision.reason,
                        utc_now(),
                    ),
                )
                return int(cursor.lastrowid or 0)

        action_id = await asyncio.to_thread(store)
        if not action_id:
            task.status = "cancelled"
            return self._turn(task, "complete", message="The task was stopped.")
        action = AgentAction(
            id=action_id,
            step=step,
            tool=tool,
            arguments=arguments,
            label=_label(task.state, arguments.get("ref", "")),
            reason=reason,
            requires_approval=decision.requires_approval,
            approval_reason=decision.reason,
        )
        return self._turn(task, "execute", action=action, message=reason)

    def _system(self) -> str:
        tools = "\n".join(f"- {name}: {text}" for name, (_, text) in TOOLS.items())
        return (
            "You control a web browser to complete the user's task, one tool call at a time. Reply with one JSON "
            f"object.\nTools:\n{tools}\n- {FINISH}: stop browsing; the report is then written from your notes\n\n"
            "Choose finish as soon as the notes are enough for the task. Use only element ids and addresses that are "
            "listed. Leave unused fields empty (tool_tab_id 0).\n\n"
            f"{prompts.RULES}"
        )

    def _situation(self, task: Task, history: list[AgentActionRecord], feedback: str) -> str:
        state = task.state
        lines = [f"TASK: {task.instruction}", "", "PLAN:"]
        lines += [f"{i}. {s.description}" for i, s in enumerate(task.plan, 1)]
        lines += ["", "DONE SO FAR:"]
        lines += [f"{h.step}. {h.tool} {_short(h.arguments)} -> {h.observation[:160]}" for h in history[-10:]] or ["-"]
        lines += ["", f"NOTES TAKEN FROM {len(state.notes)} PAGE(S):"]
        lines += [f"- {n.title} ({n.url})" for n in state.notes] or ["- none yet"]
        if not state.search_failed:
            lines += ["", f"SEARCH THE WEB: navigate to {task.options.search_url} followed by the search words"]
        if len(state.tabs) > 1:
            lines.append(f"OPEN TABS: {', '.join(map(str, state.tabs))} (current: {state.current_tab})")

        # Links stay usable after leaving the page they were found on, but only by address: an element id
        # belongs to the page that is open now.
        refs = {x["url"]: x["ref"] for x in state.links}
        unread = _offered(task)
        listing = []
        for url, text in unread:
            listing.append(f"{refs[url] + ' ' if url in refs else ''}link '{text[:80]}' -> {url[:300]}")
        listing += [f"{c['ref']} {c['kind']} '{c['label'][:80]}'" for c in state.controls[:20]]
        if listing:
            page = Source(1, state.current_title, state.current_url, "\n".join(listing), "Links and controls")
            lines += ["", "LINKS FOUND SO FAR AND CONTROLS OF THE CURRENT PAGE:", prompts.render_sources([page])]
        if state.notes and not unread:
            lines += ["", "You have read every link found. If the notes cover the task, choose finish."]
        if feedback:
            lines += ["", f"YOUR LAST REPLY WAS REJECTED: {feedback}"]
        lines += ["", "Next tool call as JSON:"]
        return "\n".join(lines)

    async def _json(self, route: Route, system: str, user: str, schema: dict[str, Any], limit: int) -> dict[str, Any]:
        reply = await route.provider.generate(
            route.request(
                [ChatMessage("system", system), ChatMessage("user", user)],
                json_schema=schema,
                max_tokens=limit,
                temperature=min(route.options.temperature, 0.2),
            )
        )
        match = re.search(r"\{.*\}", reply, re.DOTALL)
        try:
            value = json.loads(match.group()) if match else {}
        except json.JSONDecodeError:
            value = {}
        return value if isinstance(value, dict) else {}

    # ---- complete -----------------------------------------------------------------------------------

    async def _complete(self, task: Task, message: str) -> AgentTurn:
        state = task.state
        if not state.notes:
            task.status = "completed" if not message else "failed"
            task.result = "The task ended without any relevant page content, so there is nothing to report."
            await asyncio.to_thread(self._save, task)
            return self._turn(task, "complete", message=message or task.result)

        route = await self._route(task.options.ai)
        sources = [Source(i, n.title, n.url, n.text) for i, n in enumerate(state.notes, 1)]
        turn = Turn(route, ContextBundle(sources), trusted_text=[task.instruction], warnings=list(state.warnings))
        notes = {i: re.sub(r"\[\d+\]", f"[{i}]", n.excerpt) for i, n in enumerate(state.notes, 1)}
        answer: AnswerResponse | None = None
        async with aclosing(
            self._assistant.write_report(turn, prompts.report_question(task.instruction, task.state.topic), notes)
        ) as events:
            async for event in events:
                if event.name == "done" and isinstance(event.data, AnswerResponse):
                    answer = event.data
        assert answer is not None
        task.result = answer.text
        state.result_sources = answer.sources
        state.warnings = answer.warnings
        if _SAVE.search(task.instruction):
            saved = await self._library.save(
                KnowledgeSaveRequest(
                    kind=SaveKind.RESEARCH,
                    title=f"Research: {task.goal}"[:300],
                    text=answer.text,
                    sources=answer.sources,
                    embedding_model=task.options.ai.embedding_model,
                )
            )
            state.saved_document_id = saved.document.id
        current = await asyncio.to_thread(self._load, task.id)
        task.status = "cancelled" if current.status == "cancelled" else "completed"
        await asyncio.to_thread(self._save, task)
        return self._turn(task, "complete", message=message)

    # ---- storage ------------------------------------------------------------------------------------

    def _turn(self, task: Task, stage: str, **extra: Any) -> AgentTurn:
        return AgentTurn(**self._common(task), stage=stage, **extra)

    @staticmethod
    def _common(task: Task) -> dict[str, Any]:
        return {
            "task_id": task.id,
            "status": task.status,
            "goal": task.goal,
            "plan": task.plan,
            "current_step": task.current_step,
            "result": task.result,
            "sources": task.state.result_sources,
            "warnings": task.state.warnings,
            "saved_document_id": task.state.saved_document_id,
            "provider": task.state.provider,
            "model": task.state.model,
        }

    def _insert(self, task: Task) -> None:
        with self._db.write() as conn:
            conn.execute(
                "INSERT INTO agent_tasks (id, instruction, goal, plan, status, created_at, updated_at)"
                " VALUES (?,?,?,'[]',?,?,?)",
                (task.id, task.instruction, task.goal, task.status, task.created_at, task.updated_at),
            )
            self._save(task)

    def _save(self, task: Task) -> None:
        with self._db.write() as conn:
            conn.execute(
                "UPDATE agent_tasks SET plan = ?, status = ?, current_step = ?, options = ?, state = ?, result = ?,"
                " updated_at = ? WHERE id = ? AND status != 'cancelled'",
                (
                    json.dumps([s.model_dump() for s in task.plan]),
                    task.status,
                    task.current_step,
                    task.options.model_dump_json(),
                    task.state.model_dump_json(),
                    task.result,
                    utc_now(),
                    task.id,
                ),
            )

    def _load(self, task_id: str) -> Task:
        with self._db.read() as conn:
            row = conn.execute("SELECT * FROM agent_tasks WHERE id = ?", (task_id,)).fetchone()
        if row is None:
            raise NotFound("This agent task does not exist.")
        data = dict(row)
        for name in ("plan", "options", "state"):
            data[name] = json.loads(data[name])
        return Task(**data)

    def _open_action(self, task_id: str) -> dict[str, Any] | None:
        with self._db.read() as conn:
            row = conn.execute(
                "SELECT * FROM agent_actions WHERE task_id = ? AND status = 'issued' ORDER BY id DESC LIMIT 1",
                (task_id,),
            ).fetchone()
        return dict(row) if row else None

    def _close_action(self, action_id: int, observation: AgentObservation, status: str, summary: str) -> None:
        with self._db.write() as conn:
            conn.execute(
                "UPDATE agent_actions SET status = :status, observation = :summary, completed_at = :now,"
                " approval_state = CASE WHEN :approval = 'not_required' THEN approval_state ELSE :approval END,"
                " approval_reason = CASE WHEN :reason = '' THEN approval_reason ELSE :reason END WHERE id = :id",
                {
                    "approval": observation.approval,
                    "reason": observation.approval_reason,
                    "id": action_id,
                    "status": status,
                    "summary": summary,
                    "now": utc_now(),
                },
            )

    def _history(self, task_id: str) -> list[AgentActionRecord]:
        with self._db.read() as conn:
            rows = conn.execute(
                "SELECT * FROM agent_actions WHERE task_id = ? AND status != 'issued' ORDER BY id", (task_id,)
            ).fetchall()
        return [AgentActionRecord(**{**dict(r), "arguments": json.loads(r["arguments"])}) for r in rows]

    async def detail(self, task_id: str) -> AgentTaskDetail:
        task = await asyncio.to_thread(self._load, task_id)
        history = await asyncio.to_thread(self._history, task_id)
        stage = "complete" if task.status in ("completed", "failed", "cancelled") else "execute"
        return AgentTaskDetail(
            **self._common(task),
            stage="plan" if task.status == "awaiting_plan_approval" else stage,
            instruction=task.instruction,
            history=history,
            created_at=task.created_at,
            updated_at=task.updated_at,
        )

    def clear(self) -> int:
        with self._db.write() as conn:
            return conn.execute("DELETE FROM agent_tasks").rowcount


def _short(arguments: dict[str, Any]) -> str:
    return " ".join(str(v) for v in arguments.values())[:120]


def _is_link_list(text: str, links: list[str]) -> bool:
    """An index or menu page: worth following, but not a source."""
    if len(links) < 3:
        return False
    for link in links:
        text = text.replace(link, " ") if link else text
    return len(re.findall(r"\w+", text)) < 40


def _topic(text: str) -> str:
    topic = normalise_text(text).strip(" .'\"")
    topic = re.sub(r"\s+(?:articles?|sources?|pages?|reports?|websites?)$", "", topic, flags=re.IGNORECASE)
    return "" if "://" in topic else topic[:120]


def _unread(state: State) -> list[tuple[str, str]]:
    done = {*state.read, *state.opened}
    return [(u, t) for u, t in state.seen_links.items() if policy.same_page_key(u) not in done]


def _wanted_sources(task: Task) -> int:
    """How many sources the user asked for. 0 if no number was given, or if the task is more than reading."""
    match = _WANTED.search(task.instruction)
    if not match or _INTERACTS.search(task.instruction):
        return 0
    return _NUMBERS.get(match[1].lower()) or int(match[1])


def _has_enough(task: Task) -> bool:
    """The user asked for a number of sources and that many were read. Small models do not stop by themselves.

    A page the user named to start from, such as an index, does not count, unless the user named that many pages.
    """
    wanted = _wanted_sources(task)
    if not wanted:
        return False
    named = sum(1 for n in task.state.notes if n.named)
    return named >= wanted or len(task.state.notes) - named >= wanted


def _ranked_unread(task: Task) -> list[tuple[str, str, float]]:
    """Links that were not followed yet, the ones that fit the topic best first.

    The words count up to 1, being close to a page the user named ("open this index and find…") up to 1 as well.
    """
    state = task.state
    here = {x["url"] for x in state.links}
    unique: dict[str, tuple[str, str]] = {}
    for url, text in _unread(state):
        # Of two spellings the one on the current page counts, because only that one can be clicked.
        if policy.same_page_key(url) not in unique or url in here:
            unique[policy.same_page_key(url)] = (url, text)
    unread = list(unique.values())
    topic = state.topic or re.sub(r"https?://\S+", " ", task.instruction)
    scores = bm25_scores(topic, [f"{text} {re.sub(r'[^A-Za-z0-9]+', ' ', urlsplit(url).path)}" for url, text in unread])
    best = max(scores, default=0.0) or 1.0
    scores = [s / best + _nearness(url, state.starts) for s, (url, _) in zip(scores, unread, strict=True)]
    order = sorted(range(len(unread)), key=lambda i: (-scores[i], unread[i][0] not in here, i))
    return [(*unread[i], scores[i]) for i in order]


def _nearness(url: str, starts: Sequence[str]) -> float:
    """How much of a start page's address `url` shares, from 0 (another site) to 1 (the same folder or below)."""

    def parts(address: str) -> list[str]:
        split = urlsplit(address)
        return [split.netloc.lower(), *filter(None, split.path.split("/"))]

    best, own = 0.0, parts(url)
    for start in map(parts, starts):
        shared = 0
        while shared < min(len(start), len(own)) and start[shared] == own[shared]:
            shared += 1
        best = max(best, shared / len(start))
    return best


def _offered(task: Task) -> list[tuple[str, str]]:
    """The links the model may choose from. It is not shown much worse ones, because small models take them."""
    ranked = _ranked_unread(task)[:MAX_OFFERED_LINKS]
    return [(url, text) for url, text, score in ranked if score >= 0.75 * ranked[0][2]]


def _plain_search(url: str, search_url: str) -> str:
    """The search words alone. Models append made-up parameters, sometimes without end."""
    name = search_url.rstrip("=").rpartition("?")[2].rpartition("&")[2]
    words = " ".join(value for key, value in parse_qsl(urlsplit(url).query) if key == name)
    return search_url + quote_plus(words[:200]) if name and search_url.endswith("=") else url


def _label(state: State, ref: str) -> str:
    names = {x["ref"]: x["text"] for x in state.links} | {c["ref"]: c["label"] for c in state.controls}
    return names.get(ref, "")


def _choices(state: State, history: Sequence[AgentActionRecord], offered: Sequence[str]) -> tuple[list[str], list[str]]:
    """Tools that make sense now, and the element ids that the model is shown, `offered` being addresses of links."""
    refs = [x["ref"] for x in state.links if x["url"] in offered] + [c["ref"] for c in state.controls[:20]]
    impossible = set()
    if not refs:
        impossible.add("click")
    if not state.controls:
        impossible.add("fill")
    if len(state.tabs) < 2:
        impossible |= {"switch_tab", "close_tab"}
    if not state.current_url or policy.same_page_key(state.current_url) in state.read:
        impossible |= {"get_page_content", "scroll", "extract_links"}  # reading a page lists its links as well
    if not state.notes and len(history) < 3:
        impossible.add(FINISH)
    return [t for t in (*TOOLS, FINISH) if t not in impossible], refs


def _click_by_address(state: State, tool: str, reply: dict[str, Any]) -> tuple[str, dict[str, Any]]:
    """Small models like to "click" an address. That means the link with this address, or opening it."""
    url = str(reply.get("tool_url", "")).strip()
    if tool != "click" or reply.get("tool_ref") or not url:
        return tool, reply
    ref = next((x["ref"] for x in state.links if x["url"] == url), "")
    return ("click", {**reply, "tool_ref": ref}) if ref else ("navigate", reply)


def _same_endpoint(a: str, b: str) -> bool:
    x, y = urlsplit(a), urlsplit(b)
    return x.hostname == y.hostname and x.path.rstrip("/") == y.path.rstrip("/")
