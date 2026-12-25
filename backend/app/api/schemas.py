"""Request and response models of the public API."""

from __future__ import annotations

from enum import StrEnum
from typing import Annotated, Any, Literal

from pydantic import BaseModel, ConfigDict, Field, StringConstraints, model_validator

ProviderName = Literal["ollama", "openai"]
Url = Annotated[str, StringConstraints(max_length=4096)]
ShortText = Annotated[str, StringConstraints(strip_whitespace=True, min_length=1, max_length=8000)]
Identifier = Annotated[str, StringConstraints(pattern=r"^[A-Za-z0-9\-]{1,64}$")]


class StrictModel(BaseModel):
    model_config = ConfigDict(extra="forbid")


class TaskKind(StrEnum):
    CHAT = "chat"
    SUMMARIZE = "summarize"
    RESEARCH = "research"
    DOCUMENTS = "documents"
    AGENT = "agent"


class AiOptions(StrictModel):
    """How to run a request. The browser owns these settings and sends them every time."""

    mode: Literal["local", "cloud", "hybrid"] = "local"
    provider: ProviderName | None = Field(
        default=None, description="One-off choice made by the user, e.g. an approved fallback."
    )
    local_model: str = Field(default="", max_length=200)
    cloud_model: str = Field(default="", max_length=200)
    embedding_model: str = Field(
        default="",
        max_length=200,
        description="'' (off), 'ollama:<model>' or 'sentence-transformers:<model>'",
    )
    temperature: float = Field(default=0.2, ge=0, le=2)
    max_output_tokens: int = Field(default=1024, ge=16, le=32768)
    context_window: int = Field(default=8192, ge=2048, le=1_000_000)
    timeout_seconds: float = Field(default=180, ge=1, le=1800)
    routing: dict[TaskKind, ProviderName] = Field(default_factory=dict)
    allow_private_to_cloud: bool = Field(
        default=False, description="User consent for sending private content (documents, library) off-device."
    )


# ---- page content -----------------------------------------------------------------------------------


class Section(StrictModel):
    heading: str = Field(default="", max_length=1000)
    level: int = Field(default=0, ge=0, le=6)
    text: str = Field(default="", max_length=400_000)


class PageContent(StrictModel):
    url: Url = ""
    title: str = Field(default="", max_length=2000)
    description: str = Field(default="", max_length=8000)
    language: str = Field(default="", max_length=64)
    selection: str = Field(default="", max_length=100_000)
    sections: list[Section] = Field(default_factory=list, max_length=2000)
    html: str = Field(
        default="", max_length=6_000_000, description="Used only when structured extraction was impossible."
    )
    truncated: bool = False
    private: bool = Field(default=False, description="Local file, private network or private window.")


class SourceRef(BaseModel):
    id: int
    title: str
    url: str
    heading: str = ""
    page: int | None = None
    document_id: str | None = None
    excerpt: str = ""


# ---- requests ---------------------------------------------------------------------------------------


class ChatRequest(StrictModel):
    message: ShortText
    conversation_id: Identifier | None = None
    page: PageContent | None = None
    page_hash: str | None = Field(
        default=None, max_length=64, description="Hash returned in 'meta' for a page that was already sent."
    )
    ephemeral: bool = Field(default=False, description="Private window: keep nothing on disk.")
    ai: AiOptions = Field(default_factory=AiOptions)


class SummaryStyle(StrEnum):
    SHORT = "short"
    DETAILED = "detailed"
    TECHNICAL = "technical"
    KEY_POINTS = "key_points"
    PROS_CONS = "pros_cons"
    TERMINOLOGY = "terminology"
    EXPLAIN = "explain"


class SummarizeRequest(StrictModel):
    page: PageContent | None = None
    document_id: Identifier | None = None
    style: SummaryStyle = SummaryStyle.SHORT
    use_selection: bool = False
    stream: bool = False
    conversation_id: Identifier | None = None
    ephemeral: bool = False
    ai: AiOptions = Field(default_factory=AiOptions)

    @model_validator(mode="after")
    def _one_target(self) -> SummarizeRequest:
        if (self.page is None) == (self.document_id is None):
            raise ValueError("provide exactly one of 'page' and 'document_id'")
        return self


class ResearchRequest(StrictModel):
    question: ShortText
    pages: list[PageContent] = Field(
        min_length=1, max_length=12, description="Only the pages the user explicitly selected."
    )
    stream: bool = False
    conversation_id: Identifier | None = None
    ephemeral: bool = False
    ai: AiOptions = Field(default_factory=AiOptions)


class CompareRequest(StrictModel):
    pages: list[PageContent] = Field(min_length=2, max_length=12)
    focus: str = Field(default="", max_length=2000)
    stream: bool = False
    conversation_id: Identifier | None = None
    ephemeral: bool = False
    ai: AiOptions = Field(default_factory=AiOptions)


class DocumentQueryRequest(StrictModel):
    question: ShortText
    document_ids: list[Identifier] = Field(
        default_factory=list, max_length=50, description="Empty means the whole library."
    )
    conversation_id: Identifier | None = None
    stream: bool = False
    top_k: int = Field(default=6, ge=1, le=20)
    ephemeral: bool = False
    ai: AiOptions = Field(default_factory=AiOptions)


class SaveKind(StrEnum):
    WEBPAGE = "webpage"
    SELECTION = "selection"
    AI_RESPONSE = "ai_response"
    RESEARCH = "research"


class KnowledgeSaveRequest(StrictModel):
    kind: SaveKind
    title: str = Field(default="", max_length=2000)
    url: Url = ""
    page: PageContent | None = None
    text: str = Field(default="", max_length=2_000_000)
    sources: list[SourceRef] = Field(default_factory=list, max_length=200)
    embedding_model: str = Field(default="", max_length=200)

    @model_validator(mode="after")
    def _content(self) -> KnowledgeSaveRequest:
        if self.kind is SaveKind.WEBPAGE and self.page is None:
            raise ValueError("'page' is required for kind 'webpage'")
        if self.kind is not SaveKind.WEBPAGE and not self.text.strip():
            raise ValueError("'text' is required for this kind")
        return self


class KnowledgeSearchRequest(StrictModel):
    query: ShortText
    field: Literal["all", "title", "url", "content"] = "all"
    mode: Literal["keyword", "passage"] = Field(
        default="keyword", description="'passage' also uses embeddings when they are enabled."
    )
    kinds: list[Literal["webpage", "pdf", "selection", "ai_response", "research"]] = Field(default_factory=list)
    limit: int = Field(default=20, ge=1, le=100)
    embedding_model: str = Field(default="", max_length=200)


class AgentPlanRequest(StrictModel):
    instruction: ShortText
    current_url: Url = ""
    search_url: str = Field(
        default="https://duckduckgo.com/html/?q=",
        max_length=500,
        description="Query is appended, URL-encoded.",
    )
    max_steps: int = Field(default=25, ge=1, le=60)
    ai: AiOptions = Field(default_factory=AiOptions)


class AgentObservation(StrictModel):
    action_id: int
    ok: bool
    approval: Literal["not_required", "approved", "denied"] = "not_required"
    approval_reason: str = Field(default="", max_length=500)
    error: str = Field(default="", max_length=2000)
    data: dict[str, Any] = Field(default_factory=dict)


class AgentExecuteRequest(StrictModel):
    task_id: Identifier
    event: Literal["approve_plan", "observation", "resume", "cancel"] = Field(
        description="'resume' retries the next decision after a provider failure."
    )
    observation: AgentObservation | None = None
    ai: AiOptions | None = Field(default=None, description="Replaces the task's options, e.g. after a fallback.")

    @model_validator(mode="after")
    def _observation(self) -> AgentExecuteRequest:
        if (self.event == "observation") != (self.observation is not None):
            raise ValueError("'observation' is required for, and only allowed with, event 'observation'")
        return self


# ---- responses --------------------------------------------------------------------------------------


class ContextInfo(BaseModel):
    page_hash: str | None = None
    tokens: int = 0
    truncated: bool = False
    coverage: float = 1.0


class AnswerResponse(BaseModel):
    text: str
    conversation_id: str | None = None
    provider: str = ""
    model: str = ""
    off_device: bool = False
    found: bool = True
    sources: list[SourceRef] = Field(default_factory=list, description="Passages given to the model.")
    citations: list[int] = Field(default_factory=list, description="Source ids the answer cites.")
    weak_citations: list[int] = Field(
        default_factory=list, description="Cited, but the wording has little overlap with the passage."
    )
    warnings: list[str] = Field(default_factory=list)
    context: ContextInfo = Field(default_factory=ContextInfo)
    timings: dict[str, float] = Field(default_factory=dict)


class ProviderStatus(BaseModel):
    name: ProviderName
    configured: bool
    healthy: bool
    off_device: bool
    detail: str = ""
    version: str = ""
    models: list[str] = Field(default_factory=list)
    embedding_models: list[str] = Field(default_factory=list)


class ProvidersResponse(BaseModel):
    providers: list[ProviderStatus]
    sentence_transformers_available: bool


class HealthResponse(BaseModel):
    status: Literal["ok"]
    version: str
    schema_version: int


class DocumentInfo(BaseModel):
    id: str
    kind: str
    title: str
    url: str = ""
    file_path: str = ""
    page_count: int = 0
    chunk_count: int = 0
    ocr_needed: bool = False
    created_at: str
    updated_at: str
    metadata: dict[str, Any] = Field(default_factory=dict)


class DocumentDetail(DocumentInfo):
    content: str


class SaveResponse(BaseModel):
    document: DocumentInfo
    created: bool = Field(description="False if identical content was already saved.")
    warnings: list[str] = Field(default_factory=list)


class SearchHit(BaseModel):
    document_id: str
    chunk_id: int
    kind: str
    title: str
    url: str
    heading: str = ""
    page: int | None = None
    snippet: str
    score: float


class SearchResponse(BaseModel):
    hits: list[SearchHit]
    semantic: bool = False
    warnings: list[str] = Field(default_factory=list)


class ConversationInfo(BaseModel):
    id: str
    title: str
    page_url: str = ""
    page_title: str = ""
    created_at: str
    updated_at: str


class MessageInfo(BaseModel):
    role: Literal["user", "assistant"]
    content: str
    status: str = "complete"
    provider: str = ""
    model: str = ""
    sources: list[SourceRef] = Field(default_factory=list)
    created_at: str


class ConversationDetail(ConversationInfo):
    messages: list[MessageInfo]


class AgentPlanStep(BaseModel):
    description: str
    url: str = ""


class AgentAction(BaseModel):
    id: int
    step: int
    tool: str
    arguments: dict[str, Any]
    label: str = Field(default="", description="For click and fill: what the page calls the element. Untrusted.")
    reason: str = ""
    requires_approval: bool = False
    approval_reason: str = ""


class AgentTurn(BaseModel):
    task_id: str
    status: Literal["awaiting_plan_approval", "running", "awaiting_action_approval", "completed", "failed", "cancelled"]
    stage: Literal["plan", "execute", "observe", "reason", "complete"]
    goal: str = ""
    plan: list[AgentPlanStep] = Field(default_factory=list)
    current_step: int = 0
    action: AgentAction | None = None
    message: str = ""
    result: str = ""
    sources: list[SourceRef] = Field(default_factory=list)
    warnings: list[str] = Field(default_factory=list)
    saved_document_id: str | None = None
    provider: str = ""
    model: str = ""


class AgentActionRecord(BaseModel):
    id: int
    step: int
    tool: str
    arguments: dict[str, Any]
    reason: str
    approval_state: str
    approval_reason: str
    status: str
    observation: str
    created_at: str
    completed_at: str | None = None


class AgentTaskDetail(AgentTurn):
    instruction: str
    history: list[AgentActionRecord]
    created_at: str
    updated_at: str


class Deleted(BaseModel):
    deleted: int


class ErrorBody(BaseModel):
    code: str
    message: str
    request_id: str = ""
    details: dict[str, Any] = Field(default_factory=dict)


class ErrorResponse(BaseModel):
    error: ErrorBody
