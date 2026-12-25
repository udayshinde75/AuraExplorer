# Architecture

AURA is two programs. The browser (C++17, Qt 6) shows pages and owns everything the user sees. The backend
(Python, FastAPI) turns page content, documents and questions into answers. The browser starts the backend, talks
to it over HTTP on the loopback interface, and is fully usable without it.

```mermaid
flowchart LR
    subgraph Browser["Browser process (C++ / Qt)"]
        UI["ui: MainWindow, AiPanel, dialogs"]
        WS["Workspace: tabs, assistant, agent of one window"]
        CTL["BrowserController, AgentPolicy"]
        API["ApiClient, BackendProcess"]
        BDB[("browser.db")]
    end
    subgraph Pages["Chromium processes (Qt WebEngine)"]
        P["Web pages + aura_page.js in its own JavaScript world"]
    end
    subgraph Backend["Backend process (Python / FastAPI)"]
        GW["Gateway: host, origin, token, size"]
        ORC["orchestration: chat, summaries, research"]
        AG["agents: plan, policy, steps"]
        LIB["documents + rag: import, search, retrieval"]
        PR["providers: router, Ollama, OpenAI"]
        KDB[("knowledge.db")]
    end
    UI --> WS --> CTL --> P
    WS --> API -->|"HTTP + SSE, 127.0.0.1, session token"| GW
    GW --> ORC & AG & LIB
    ORC & AG & LIB --> PR
    LIB & ORC & AG --> KDB
    WS --> BDB
    PR -->|local| OL["Ollama"]
    PR -->|"only if allowed"| OA["OpenAI"]
```

## Who owns what

| Data | Owner | Where |
|---|---|---|
| Tabs of the last session, history, bookmarks, downloads, settings | Browser | `browser.db` |
| Library, chunks, embeddings, conversations, agent tasks and actions | Backend | `knowledge.db` |
| Lists of dangerous sites | Browser | `safety/` in the profile folder |
| Cookies, logins, site storage, cache | Qt WebEngine | `web/` and `cache/` in the profile folder |
| OpenAI key | Environment, or the system's credential store | never in a file or database of AURA |

Each database has exactly one writer process, so there is no cross-process locking and no shared schema. Cookies and
logins are not reachable from either database or from the backend.

A **profile** is a folder with its own copy of all of this, and its own process. A lock file prevents two processes
from using one profile.

## The browser

```
app/, include/aura/
  common/      logging, addresses, resources
  storage/     SQLite wrapper with migrations; one store class per table
  settings/    typed settings, credential store (Keychain, libsecret)
  ai/          API types, HTTP client, SSE parser, backend process, AssistantSession
  browser/     pages, extraction, downloads, BrowserController (the agent's tools), Workspace
  tabs/        Tab, TabManager
  navigation/  back, forward, address input
  safety/      SiteGuard: lists of dangerous sites, kept current and compared locally
  agent/       AgentPolicy (what may happen), AgentRunner (the protocol with the backend)
  ui/          widgets only
```

Four libraries enforce the direction of dependencies: `aura_core` (no widgets, no web engine) ← `aura_browser` ← `aura_ui`
← `aura`. `aura_core` is tested in seconds without Chromium.

- **`Workspace`** is the unit behind one window: a `TabManager`, one `AssistantSession`, one `AgentRunner` with its
  `BrowserController`. The UI observes it with signals and holds no state of its own.
- **`Tab`** owns a `WebPage`, its view, a `PageExtractor` and a `NavigationController`. A restored tab is *pending*:
  it has a title and an address but loads only when it is shown, or when research needs it.
- **`BrowserContext`** owns two web profiles: the user's, and one without storage for pages the agent opens.
- **`BackendProcess`** starts `python -m app --parent-pipe`, reads the port from its first line of output, and restarts
  it after a crash, at most a few times. The backend ends when its standard input closes, so it cannot outlive the
  browser, even if the browser is killed.
- Everything that waits (network, page scripts, the backend, PDF import) is asynchronous. The GUI thread runs no
  blocking calls except short SQLite statements.

## The backend

```
backend/app/
  main.py, security.py   application, gateway middleware, error format
  api/                   request and response models, routes
  orchestration/         context selection, prompts, answers, citation check, comparison
  providers/             Ollama and OpenAI behind one interface, router
  rag/                   chunking, lexical scoring, embeddings
  documents/             library, PDF import in a separate process
  agents/                engine, tool definitions, provenance policy
  storage/               SQLite with migrations, conversations
```

The full API is in [docs/openapi.json](docs/openapi.json), generated from the code. A running backend serves the same at
`/openapi.json`, with a token.

### One request, from question to answer

```mermaid
sequenceDiagram
    participant U as User
    participant B as Browser
    participant P as Page
    participant K as Backend
    participant M as Model
    U->>B: question
    B->>P: read (isolated script)
    P-->>B: title, sections, links, selection
    B->>K: POST /chat/stream (question, page or its hash, settings)
    K->>K: choose provider, check privacy
    K->>K: rank sections, fit the token budget, number the sources
    K->>M: rules + sources + short history + question
    M-->>K: tokens
    K-->>B: SSE: meta, token, token, …
    K->>K: remove citations that match no source, save
    K-->>B: SSE: done (checked answer)
    B-->>U: answer with links to its sources
```

A page is sent once. Later questions send its hash; if the backend was restarted it answers `409` and the browser sends
the page again. If the user stops, the browser closes the connection, the backend cancels the model call, and what had
arrived is saved as incomplete.

Details: [docs/ai-pipeline.md](docs/ai-pipeline.md), [docs/browser-integration.md](docs/browser-integration.md),
[docs/agent.md](docs/agent.md), [docs/design-decisions.md](docs/design-decisions.md), [SECURITY.md](SECURITY.md).
