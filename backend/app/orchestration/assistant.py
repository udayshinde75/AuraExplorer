"""Everything that answers: page chat, summaries, multi-page research and library questions.

Each public method is an async generator of events, so streaming and non-streaming endpoints share one path.
Closing the generator (client disconnected, user pressed stop) cancels the model call.
"""

from __future__ import annotations

import asyncio
import logging
import re
import time
from collections.abc import AsyncGenerator, AsyncIterator, Sequence
from contextlib import aclosing
from dataclasses import dataclass, field
from typing import Any

from ..api.schemas import (
    AiOptions,
    AnswerResponse,
    ChatRequest,
    CompareRequest,
    DocumentQueryRequest,
    PageContent,
    ResearchRequest,
    SummarizeRequest,
    SummaryStyle,
    TaskKind,
)
from ..documents.library import Library
from ..errors import DocumentError, InvalidRequest, NotFound, PageContextRequired, ProviderError
from ..providers.base import ChatMessage
from ..providers.router import ProviderRouter, Route
from ..rag.chunking import chunk_blocks
from ..rag.lexical import content_terms, same_language
from ..storage.conversations import ConversationStore
from . import prompts
from .citations import check_answer
from .comparison import (
    about_missing_text,
    aspects_schema,
    column_schema,
    parse_object,
    read_aspects,
    read_column,
    render_comparison,
    summary_schema,
    table_as_text,
)
from .context import SOURCE_OVERHEAD, ContextBundle, PageCache, Source, build_page_context
from .events import Event
from .html_cleaner import prepare_page
from .references import resolve_reference, retrieval_query
from .tokens import estimate_tokens, truncate_to_tokens

log = logging.getLogger("aura.assistant")
_CITATION = re.compile(r"[ \t]?\[\d{1,3}(?:\s*,\s*\d{1,3})*\]")
NOTE_SUPPORT = 0.5  # measured with qwen2.5:3b: supported notes reach it, invented ones mostly do not
MAX_SUMMARY_PARTS = 6

Events = AsyncGenerator[Event, None]


@dataclass
class Turn:
    """One answer in the making."""

    route: Route | None
    bundle: ContextBundle = field(default_factory=ContextBundle)
    conversation_id: str | None = None
    warnings: list[str] = field(default_factory=list)
    trusted_text: Sequence[str] = ()
    started: float = field(default_factory=time.perf_counter)
    first_token: float | None = None

    def response(self, text: str = "", **extra) -> AnswerResponse:
        timings = {"total_ms": round((time.perf_counter() - self.started) * 1000, 1)}
        if self.first_token is not None:
            timings["first_token_ms"] = round((self.first_token - self.started) * 1000, 1)
        return AnswerResponse(
            text=text,
            conversation_id=self.conversation_id,
            provider=self.route.provider.name if self.route else "",
            model=self.route.model if self.route else "",
            off_device=self.route.provider.off_device if self.route else False,
            sources=[s.ref() for s in self.bundle.sources],
            warnings=self.warnings,
            context=self.bundle.info(),
            timings=timings,
            **extra,
        )


class Assistant:
    def __init__(self, router: ProviderRouter, conversations: ConversationStore, library: Library):
        self._router = router
        self._conversations = conversations
        self._library = library
        self.pages = PageCache()

    # ---- shared steps -------------------------------------------------------------------------------

    async def _guarded(self, events: Events, options: AiOptions, private: bool) -> Events:
        """Attach a description of the possible fallback to provider failures. It is never taken here."""
        try:
            async for event in events:
                yield event
        except ProviderError as exc:
            exc.details["fallback"] = await self._router.describe_fallback(exc, options, private=private)
            raise
        finally:
            await events.aclose()

    async def _conversation(
        self, conversation_id: str | None, text: str, page: PageContent | None, ephemeral: bool, private: bool
    ) -> str:
        if conversation_id is not None:
            if not await asyncio.to_thread(self._conversations.exists, conversation_id):
                raise NotFound("This conversation does not exist.")
            if private:
                await asyncio.to_thread(self._conversations.mark_private, conversation_id)
        else:
            conversation_id = await asyncio.to_thread(
                self._conversations.start,
                text,
                page_url=page.url if page else "",
                page_title=page.title if page else "",
                ephemeral=ephemeral,
                private=private,
            )
        await asyncio.to_thread(self._conversations.add, conversation_id, "user", text)
        return conversation_id

    async def _pieces(self, turn: Turn, messages: list[ChatMessage], **overrides) -> AsyncIterator[str]:
        assert turn.route is not None
        stream = turn.route.provider.stream(turn.route.request(messages, **overrides))
        try:
            async for piece in stream:
                if turn.first_token is None:
                    turn.first_token = time.perf_counter()
                yield piece
        finally:
            await stream.aclose()

    def _store_answer(self, turn: Turn, answer: AnswerResponse, status: str = "complete") -> None:
        if turn.conversation_id and answer.text:
            cited = [s for s in answer.sources if s.id in answer.citations] or answer.sources[:8]
            self._conversations.add(
                turn.conversation_id,
                "assistant",
                answer.text,
                status=status,
                provider=answer.provider,
                model=answer.model,
                sources=cited,
            )

    async def _finish(self, turn: Turn, text: str, **extra) -> Event:
        checked = check_answer(text, turn.bundle.sources, turn.trusted_text)
        if checked.removed:
            turn.warnings.append(f"{checked.removed} citation(s) or link(s) that match no source were removed.")
        answer = turn.response(checked.text, citations=checked.cited, weak_citations=checked.weak, **extra)
        await asyncio.to_thread(self._store_answer, turn, answer)
        return Event("done", answer)

    async def _answer(self, turn: Turn, messages: list[ChatMessage]) -> Events:
        yield Event("meta", turn.response())
        parts: list[str] = []
        try:
            async for piece in self._pieces(turn, messages):
                parts.append(piece)
                yield Event("token", {"text": piece})
        except (asyncio.CancelledError, GeneratorExit):
            # Stopped by the user. Keep what they already saw, checked like any other answer.
            checked = check_answer("".join(parts), turn.bundle.sources, turn.trusted_text)
            self._store_answer(turn, turn.response(checked.text, citations=checked.cited), "partial")
            raise
        if not "".join(parts).strip():
            raise ProviderError("The model returned an empty answer.", provider=turn.route.provider.name)
        yield await self._finish(turn, "".join(parts))

    @staticmethod
    def _injection_warning(turn: Turn, page: PageContent) -> None:
        if any(prompts.looks_like_injection(f"{s.heading}\n{s.text}") for s in page.sections):
            turn.warnings.append(prompts.INJECTION_WARNING)

    # ---- chat ---------------------------------------------------------------------------------------

    def chat(self, request: ChatRequest) -> Events:
        cached = self.pages.get(request.page_hash) if request.page_hash and request.page is None else None
        if request.page_hash and request.page is None and cached is None:
            raise PageContextRequired("The page content is no longer cached. Send it again.")
        private = bool((request.page or cached) and (request.page or cached).private)
        if request.conversation_id and not private:
            private = self._conversations.is_private(request.conversation_id)  # its history goes along
        return self._guarded(self._chat(request, cached, private), request.ai, private)

    async def _chat(self, request: ChatRequest, cached: PageContent | None, private: bool) -> Events:
        route = await self._router.resolve(TaskKind.CHAT, request.ai, private=private)
        key, page = request.page_hash, cached
        if request.page is not None:
            key, page = await asyncio.to_thread(self.pages.put, request.page)

        history = []
        if request.conversation_id:
            history = (await asyncio.to_thread(self._conversations.get, request.conversation_id)).messages
        last_answer = next((m.content for m in reversed(history) if m.role == "assistant"), "")
        last_question = next((m.content for m in reversed(history) if m.role == "user"), "")
        reference = resolve_reference(request.message, last_answer)

        budget = route.input_budget
        past = _fit_history(history, budget // 4)
        budget -= sum(estimate_tokens(m.content) + 8 for m in past)
        question = request.message
        if reference:
            question += f'\n\n(This refers to this item of your previous answer: "{_CITATION.sub("", reference)}")'

        turn = Turn(route, trusted_text=[request.message])
        if page is not None:
            system = prompts.grounded_system(prompts.CHAT_ROLE)
            budget -= estimate_tokens(system) + estimate_tokens(question) + 100
            query = retrieval_query(request.message, last_question, reference)
            turn.bundle = await asyncio.to_thread(build_page_context, page, query, budget)
            turn.bundle.page_hash = key
            if not turn.bundle.sources:
                raise InvalidRequest("This page has no readable text.")
            # Sources come before the history: the prefix stays the same on follow-ups, so a local model
            # can reuse its prompt cache and answers much sooner.
            system += f"\n\n{prompts.render_sources(turn.bundle.sources)}"
            self._injection_warning(turn, page)
        else:
            system = prompts.PLAIN_CHAT

        turn.conversation_id = await self._conversation(
            request.conversation_id, request.message, page, request.ephemeral, private
        )
        messages = [ChatMessage("system", system), *past, ChatMessage("user", question)]
        async with aclosing(self._answer(turn, messages)) as events:
            async for event in events:
                yield event

    # ---- summaries ----------------------------------------------------------------------------------

    def summarize(self, request: SummarizeRequest) -> Events:
        private = request.document_id is not None or bool(request.page and request.page.private)
        return self._guarded(self._summarize(request, private), request.ai, private)

    async def _summarize(self, request: SummarizeRequest, private: bool) -> Events:
        task = TaskKind.DOCUMENTS if request.document_id else TaskKind.SUMMARIZE
        route = await self._router.resolve(task, request.ai, private=private)
        turn = Turn(route)
        system = prompts.grounded_system("You are AURA, a precise summarizer built into a web browser.")
        budget = route.input_budget - estimate_tokens(system) - 200
        # Without a question, relevance means "what the document says it is about".
        if request.document_id:
            info = await asyncio.to_thread(self._library.info, request.document_id)
            if info.ocr_needed:
                raise DocumentError("This PDF is a scan without a text layer. OCR would be needed to summarize it.")
            blocks = await asyncio.to_thread(self._library.blocks, request.document_id)
            chunks = await asyncio.to_thread(chunk_blocks, blocks, min(420, max(120, budget // 5)), 0)
            title, url, query, page = info.title, info.url, info.title, None

            def sources_of(picked):
                return [
                    Source(i + 1, title, url, c.text, c.heading, c.page, request.document_id)
                    for i, c in enumerate(picked)
                ]
        else:
            key, page = await asyncio.to_thread(self.pages.put, request.page)
            title, query = page.title, f"{page.title} {page.description}"
            if request.use_selection and not page.selection:
                raise InvalidRequest("No text is selected.")
            if request.use_selection:
                turn.bundle = build_page_context(page, query, budget, selection_only=True)
                chunks = []
            else:
                whole = page.model_copy(update={"selection": ""})
                turn.bundle = await asyncio.to_thread(build_page_context, whole, query, 10**9)
                chunks = turn.bundle.sources
            turn.bundle.page_hash = key
            self._injection_warning(turn, page)

            def sources_of(picked):
                return [
                    Source(i + 1, s.title, s.url, s.text, s.heading, s.page, s.document_id)
                    for i, s in enumerate(picked)
                ]

        if not request.use_selection:
            if not chunks:
                raise InvalidRequest("There is no readable text to summarize.")
            sizes = [estimate_tokens(c.text) + SOURCE_OVERHEAD for c in chunks]
            groups = _group(sizes, budget)
            if len(groups) == 1:
                turn.bundle.sources = sources_of(chunks)
            elif request.style is SummaryStyle.SHORT or len(groups) > MAX_SUMMARY_PARTS:
                # Too long to read completely in reasonable time: use the most representative passages, and say so.
                keep = _spread(sizes, budget)
                turn.bundle.sources = sources_of([chunks[i] for i in keep])
                turn.bundle.coverage = sum(sizes[i] for i in keep) / sum(sizes)
                turn.bundle.truncated = True
                turn.warnings.append(
                    f"The content is long: this summary is based on {turn.bundle.coverage:.0%} of it, "
                    "taken evenly from start to end."
                )
                groups = [list(range(len(keep)))]
            else:
                turn.bundle.sources = sources_of(chunks)
        else:
            groups = [list(range(len(turn.bundle.sources)))]

        label = f"{_STYLE_LABELS[request.style]}: {title}"
        turn.conversation_id = await self._conversation(
            request.conversation_id, label, page, request.ephemeral, private
        )
        if len(groups) == 1:
            prompt = prompts.summary_prompt(request.style, turn.bundle.sources)
            async with aclosing(
                self._answer(turn, [ChatMessage("system", system), ChatMessage("user", prompt)])
            ) as events:
                async for event in events:
                    yield event
            return

        yield Event("meta", turn.response())
        notes: list[str] = []
        for number, group in enumerate(groups, 1):
            yield Event("status", {"message": f"Reading part {number} of {len(groups)}"})
            part = [turn.bundle.sources[i] for i in group]
            prompt = (
                f"{prompts.render_sources(part)}\n\nTask: Note the 4 to 8 most important facts of this part of "
                "the content as bullet points. End each with its source number."
            )
            limit = min(route.output_tokens, max(120, budget // len(groups) - 40))
            pieces = self._pieces(turn, [ChatMessage("system", system), ChatMessage("user", prompt)], max_tokens=limit)
            notes.append("".join([p async for p in pieces]).strip())
        yield Event("status", {"message": "Writing the summary"})
        joined = truncate_to_tokens(prompts.neutralise("\n".join(notes)), budget)
        final = (
            "These are notes on all parts of one document, with source numbers in brackets:\n\n"
            f"{joined}\n\nTask: {prompts.SUMMARY_TASKS[request.style]} Keep the source numbers from the notes."
        )
        parts: list[str] = []
        async for piece in self._pieces(turn, [ChatMessage("system", system), ChatMessage("user", final)]):
            parts.append(piece)
            yield Event("token", {"text": piece})
        yield await self._finish(turn, "".join(parts))

    # ---- research -----------------------------------------------------------------------------------

    def research(self, request: ResearchRequest) -> Events:
        return self._multi_page(request.question, request.question, request)

    def compare(self, request: CompareRequest) -> Events:
        question = "Compare these pages"
        question += f" with a focus on: {request.focus}" if request.focus.strip() else ""
        query = request.focus or " ".join(p.title for p in request.pages)
        return self._multi_page(question, query, request, prompts.comparison_notes_question(request.focus))

    def _multi_page(
        self, question: str, query: str, request: ResearchRequest | CompareRequest, notes_question: str = ""
    ) -> Events:
        private = any(p.private for p in request.pages)
        return self._guarded(self._research(question, query, request, private, notes_question), request.ai, private)

    async def _research(
        self,
        question: str,
        query: str,
        request: ResearchRequest | CompareRequest,
        private: bool,
        notes_question: str,
    ) -> Events:
        route = await self._router.resolve(TaskKind.RESEARCH, request.ai, private=private)
        turn = Turn(route, trusted_text=[question])
        pages = [await asyncio.to_thread(prepare_page, p) for p in request.pages]
        # A page is read alone, so it may use most of the window. That also bounds every single call.
        budget = min(route.input_budget - 400, 6000)
        sources, covered = [], []
        for page in pages:
            bundle = await asyncio.to_thread(build_page_context, page, query, budget)
            if not bundle.sources:
                turn.warnings.append(f"'{page.title}' has no readable text and was left out.")
                continue
            text = "\n\n".join(f"{s.heading}\n{s.text}" if s.heading else s.text for s in bundle.sources)
            sources.append(Source(len(sources) + 1, page.title, page.url, text))
            covered.append(bundle.coverage)
            if bundle.coverage < 0.98:
                turn.warnings.append(f"'{page.title}' is long: its most relevant {bundle.coverage:.0%} was read.")
            if any(prompts.looks_like_injection(s.text) for s in page.sections):
                turn.warnings.append(f"'{page.title}': {prompts.INJECTION_WARNING}")
        if not sources:
            raise InvalidRequest("None of the selected pages has readable text.")
        turn.bundle = ContextBundle(sources, any(c < 0.98 for c in covered), sum(covered) / len(covered))
        turn.conversation_id = await self._conversation(
            request.conversation_id, question, pages[0], request.ephemeral, private
        )
        yield Event("meta", turn.response())
        async with aclosing(self.write_report(turn, question, notes_question=notes_question)) as events:
            async for event in events:
                yield event

    async def write_report(
        self, turn: Turn, question: str, ready_notes: dict[int, str] | None = None, notes_question: str = ""
    ) -> Events:
        """Notes per source, then a comparison written only from those notes.

        A note is attributed to the one source the model saw when writing it, so per-source citations are
        correct by construction instead of depending on the model.
        """
        route, sources = turn.route, turn.bundle.sources
        assert route is not None
        report: list[str] = []

        def emit(text: str) -> Event:
            report.append(text)
            return Event("token", {"text": text})

        yield emit("## What each source says\n")
        notes: dict[int, str] = {}
        for number, source in enumerate(sources, 1):
            if ready_notes and source.id in ready_notes:
                notes[source.id] = ready_notes[source.id]
            else:
                yield Event("status", {"message": f"Reading source {number} of {len(sources)}: {source.title[:80]}"})
                notes[source.id] = await self._take_notes(turn, source, question, notes_question)
            body = notes[source.id] or f"- Nothing relevant to the question was found in this source. [{source.id}]"
            yield emit(f"\n### [{source.id}] {_plain(source.title)}\n{body}\n")

        useful = [(s.id, _plain(s.title)) for s in sources if notes[s.id]]
        if len(useful) >= 2:
            yield emit("\n")
            yield Event("status", {"message": "Comparing the sources"})
            data: dict[str, Any] = {}
            async for event in self._compare(turn, question, useful, notes, data):
                yield event
            if comparison := render_comparison(data, [s for s in sources if notes[s.id]], notes):
                yield emit(comparison)
                if data.get("final") and "\n## Conclusion\n" not in comparison:
                    turn.warnings.append("The model's conclusion was not supported by the sources and was left out.")
            else:
                turn.warnings.append(
                    "The model did not produce a usable comparison. The notes per source are complete."
                )
        listing = "\n".join(f"{s.id}. {_plain(s.title)}" + (f" — {s.url}" if s.url else "") for s in sources)
        yield emit(f"\n\n## Sources\n{listing}\n")
        yield await self._finish(turn, "".join(report))

    async def _compare(
        self, turn: Turn, question: str, useful: list[tuple[int, str]], notes: dict[int, str], data: dict[str, Any]
    ) -> Events:
        """Fills `data` for render_comparison(). See comparison.py for why this takes several calls."""
        assert turn.route is not None
        each = (turn.route.input_budget - 500) // len(useful)
        titles, topic = dict(useful), prompts.topic_of(question)

        def noted(i: int, limit: int) -> str:
            return f"Notes on source [{i}] {titles[i]}:\n{truncate_to_tokens(prompts.neutralise(notes[i]), limit)}"

        async def ask(role: str, content: str, schema: dict[str, Any]) -> str:
            system = prompts.grounded_system(role)
            messages = [ChatMessage("system", system), ChatMessage("user", content)]
            return "".join([piece async for piece in self._pieces(turn, messages, json_schema=schema)])

        everything = "\n\n".join(noted(i, each) for i in titles)
        reply = await ask(prompts.SYNTHESIS_ROLE, f"{everything}\n\n{prompts.aspects_prompt(topic)}", aspects_schema())
        aspects = read_aspects(reply)
        if not aspects:
            return
        rows: list[dict[str, Any]] = [{"aspect": name} for name in aspects]
        for n, i in enumerate(titles, 1):
            yield Event("status", {"message": f"Comparing the sources: {n} of {len(titles)}"})
            prompt = f"{noted(i, turn.route.input_budget - 500)}\n\n{prompts.column_prompt(topic, aspects)}"
            column = parse_object(await ask(prompts.COLUMN_ROLE, prompt, column_schema(aspects)))
            for row, cell in zip(rows, read_column(column, aspects), strict=True):
                row[f"source_{i}"] = cell
        data["aspects"] = rows
        yield Event("status", {"message": "Writing the conclusion"})
        prompt = f"{table_as_text(rows, list(titles))}\n\n{prompts.conclusion_prompt(topic)}"
        summary = parse_object(await ask(prompts.SYNTHESIS_ROLE, prompt, summary_schema(list(titles))))
        data.update({k: summary.get(k) for k in ("common", "differences", "final")})

    async def _take_notes(self, turn: Turn, source: Source, question: str, notes_question: str) -> str:
        assert turn.route is not None
        # The user chose the pages of a comparison, so "not relevant" is no answer there.
        role = prompts.NOTES_ROLE + ("" if notes_question else prompts.NOTES_ESCAPE)
        question = notes_question or question
        messages = [
            ChatMessage("system", f"{role}\n\n{prompts.RULES}"),
            ChatMessage(
                "user",
                f"{prompts.render_sources([source])}\n\nQuestion: {question}\n\nWrite the notes now.",
            ),
        ]
        limit = min(400, turn.route.output_tokens)
        reply = "".join([p async for p in self._pieces(turn, messages, max_tokens=limit)])
        return attribute_notes(reply, source.id, f"{source.title}\n{source.text}")

    # ---- library questions --------------------------------------------------------------------------

    def query_library(self, request: DocumentQueryRequest) -> Events:
        return self._guarded(self._query_library(request), request.ai, True)

    async def _query_library(self, request: DocumentQueryRequest) -> Events:
        # Fails before anything is retrieved if private content may not go to the chosen provider.
        self._router.choose(TaskKind.DOCUMENTS, request.ai, private=True)
        for document_id in request.document_ids:
            info = await asyncio.to_thread(self._library.info, document_id)
            if info.ocr_needed and len(request.document_ids) == 1:
                raise DocumentError("This PDF is a scan without a text layer. OCR would be needed to search it.")

        history = []
        if request.conversation_id:
            history = (await asyncio.to_thread(self._conversations.get, request.conversation_id)).messages
        last_answer = next((m.content for m in reversed(history) if m.role == "assistant"), "")
        last_question = next((m.content for m in reversed(history) if m.role == "user"), "")
        reference = resolve_reference(request.question, last_answer)
        query = retrieval_query(request.question, last_question, reference)
        passages, warnings = await self._library.retrieve(
            query, documents=request.document_ids, top_k=request.top_k, embedding_model=request.ai.embedding_model
        )
        if not passages:
            turn = Turn(None, warnings=warnings)
            turn.conversation_id = await self._conversation(
                request.conversation_id, request.question, None, request.ephemeral, True
            )
            where = "the selected documents do" if request.document_ids else "your library does"
            text = f"I could not find anything about this in what you saved: {where} not contain an answer."
            yield Event("meta", turn.response(found=False))
            yield Event("token", {"text": text})
            answer = turn.response(text, found=False)
            await asyncio.to_thread(self._store_answer, turn, answer)
            yield Event("done", answer)
            return

        route = await self._router.resolve(TaskKind.DOCUMENTS, request.ai, private=True)
        turn = Turn(route, warnings=warnings, trusted_text=[request.question])
        system = prompts.grounded_system(prompts.DOCUMENT_ROLE)
        past = _fit_history(history, route.input_budget // 5)
        budget = route.input_budget - estimate_tokens(system) - estimate_tokens(request.question) - 200
        budget -= sum(estimate_tokens(m.content) + 8 for m in past)
        for passage in passages:
            source = passage.source(len(turn.bundle.sources) + 1)
            cost = estimate_tokens(source.text) + SOURCE_OVERHEAD
            if cost > budget:
                turn.bundle.truncated = True
                break
            turn.bundle.sources.append(source)
            budget -= cost
        if any(prompts.looks_like_injection(s.text) for s in turn.bundle.sources):
            turn.warnings.append(prompts.INJECTION_WARNING)
        turn.conversation_id = await self._conversation(
            request.conversation_id, request.question, None, request.ephemeral, True
        )
        question = request.question
        if reference:
            question += f'\n\n(This refers to this item of your previous answer: "{_CITATION.sub("", reference)}")'
        messages = [
            ChatMessage("system", system),
            *past,
            ChatMessage("user", f"{prompts.render_sources(turn.bundle.sources)}\n\nQuestion: {question}"),
        ]
        async with aclosing(self._answer(turn, messages)) as events:
            async for event in events:
                yield event


_STYLE_LABELS = {
    SummaryStyle.SHORT: "Short summary",
    SummaryStyle.DETAILED: "Detailed summary",
    SummaryStyle.TECHNICAL: "Technical summary",
    SummaryStyle.KEY_POINTS: "Key points",
    SummaryStyle.PROS_CONS: "Pros and cons",
    SummaryStyle.TERMINOLOGY: "Technical terms",
    SummaryStyle.EXPLAIN: "Explain",
}


def _plain(title: str) -> str:
    title = re.sub(r"\s*\|\s*", " – ", prompts.one_line(title))  # a bar would end a table cell
    return re.sub(r"[\[\]\r\n#]+", " ", title).strip(" –")


def attribute_notes(text: str, source_id: int, source_text: str = "") -> str:
    """Give every note exactly one citation, the source it was written from. '' if nothing was relevant.

    With `source_text`, notes that use mostly other words than the source are dropped. Models add what they know
    from training, which may be true but must not be cited as a statement of this page.
    """
    if re.match(r"\W*not relevant\b", text.strip(), re.IGNORECASE):
        return ""
    vocabulary = set(content_terms(source_text)) if same_language(text, source_text) else None
    lines: list[str] = []
    seen: list[set[str]] = []
    for line in text.strip().split("\n"):
        line = _CITATION.sub("", line).rstrip()
        content = re.sub(r"^\s*(?:[-*•]|\d+[.)])\s*", "", line).strip()
        if not content or content.startswith("#") or about_missing_text(content):
            continue
        words = set(content_terms(content))
        if vocabulary is not None and len(words & vocabulary) < NOTE_SUPPORT * len(words):
            continue
        if any(len(words & other) >= 0.7 * max(len(words | other), 1) for other in seen):
            continue  # small models repeat themselves with one or two other words
        seen.append(words)
        lines.append(f"- {content} [{source_id}]")
    return "\n".join(lines)


def _fit_history(messages, budget: int) -> list[ChatMessage]:
    """The most recent turns that fit. Old source numbers are removed: they mean something else now."""
    kept: list[ChatMessage] = []
    for message in reversed(messages[-12:]):
        text = prompts.neutralise(_CITATION.sub("", message.content))
        text = truncate_to_tokens(text, 500)
        cost = estimate_tokens(text) + 8
        if cost > budget:
            break
        budget -= cost
        kept.append(ChatMessage(message.role, text))
    kept.reverse()
    while kept and kept[0].role == "assistant":
        kept.pop(0)
    return kept


def _group(sizes: Sequence[int], budget: int) -> list[list[int]]:
    groups: list[list[int]] = [[]]
    used = 0
    for i, size in enumerate(sizes):
        if groups[-1] and used + size > budget:
            groups.append([])
            used = 0
        groups[-1].append(i)
        used += size
    return groups


def _spread(sizes: Sequence[int], budget: int) -> list[int]:
    """Indices taken evenly across the document until the budget is used."""
    average = sum(sizes) / len(sizes)
    count = max(1, int(budget / average))
    while count > 0:
        picked = sorted({round(i * (len(sizes) - 1) / max(count - 1, 1)) for i in range(count)})
        if sum(sizes[i] for i in picked) <= budget:
            return picked
        count -= 1
    return [0]
