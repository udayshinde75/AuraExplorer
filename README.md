# AURA

**Browse. Understand. Remember. Act.**

AURA is a desktop browser with an assistant that reads the page you are on. It answers with sources, compares the tabs you
choose, remembers what you save, and can carry out a task in the browser while you keep control. The language model runs on
your computer (Ollama) or in the cloud (OpenAI). Without either, AURA is an ordinary browser.

C++17 and Qt 6 WebEngine for the browser, Python and FastAPI for the AI, SQLite for storage.

![A page and its summary, with the cited source](docs/images/assistant.png)

*All pictures here show the real application on Linux, with `qwen2.5:3b` answering on the CPU. The pages are test pages from
this repository.*

> **Status: 0.1.0, first version.** Built and tested on Linux x86_64 and on macOS with Apple Silicon. The macOS packaging and
> Keychain code are written but not yet verified, and OpenAI was only tested against a mock server.
> [PROJECT_STATUS.md](PROJECT_STATUS.md) says exactly what is verified.

## What it does

- **Browser.** Tabs with session restore, address and search bar, bookmarks, history, downloads, profiles, private windows,
  PDF viewing, find in page, zoom, and a command palette for every action.
- **Assistant.** Questions about the page, six kinds of summaries, explanations of a selection, follow-up questions,
  streaming. Every citation is checked against the text that was sent, and citations that do not exist are removed.
- **Tabs together.** Compare or research across the tabs *you* tick. No other tab is read.
- **Library.** Save pages, PDFs, selections, answers and reports. Search by words or by meaning. Ask questions and get
  answers with page numbers, or be told that the library does not cover it.
- **Agent.** Give it a task, approve its plan, watch every step. It asks before it submits a form, sends, buys, uploads or
  changes an account.
- **Warnings.** Known phishing and malware sites are stopped before they open. The check runs on your computer, so nobody learns
  which pages you visit. Try it with `https://dangerous.invalid`.
- **Privacy.** You choose device, cloud or hybrid. AURA never switches provider by itself, and private content goes to the
  cloud only after you agree.

| | |
|---|---|
| ![Comparison of two tabs](docs/images/comparison.png) | ![The agent's plan, waiting for approval](docs/images/agent-plan.png) |
| Comparison of three chosen tabs | The agent's plan, waiting for approval |
| ![The library](docs/images/library.png) | ![The command palette](docs/images/palette.png) |
| Library with full-text search | Command palette |

## Install and run

### macOS (Apple Silicon)

You need a macOS version that Homebrew supports, [Homebrew](https://brew.sh) and the command line tools (`xcode-select --install`). Everything is
built for ARM64, without Rosetta. Tested on macOS 27 with an M2.

In the project folder:

```bash
scripts/setup.sh
```

```bash
scripts/build.sh
```

```bash
scripts/run.sh
```

`setup.sh` installs CMake, Ninja, Python 3.12, Qt with WebEngine and GoogleTest through Homebrew, and the backend's Python
packages into `backend/.venv`. Qt is large: expect a few gigabytes.

**CLion:** open the project folder, enable the CMake preset `macos-debug` or `macos-release`, and run the target `aura`.

**A real app:** `scripts/package-macos.sh` makes `dist/AURA.app` and `dist/AURA.dmg` with Qt inside. The backend's Python
environment is not in the package. Install it once with `AURA.app/Contents/Resources/setup.sh --app`.

### Ubuntu 24.04

The same four commands. `setup.sh` uses `apt`. To install the program: `cmake --install build/release --prefix ~/.local`,
then once `~/.local/share/aura/setup.sh --app`.

## Choose a model

AURA works without a model as a browser. For the AI features use one of these, or both.

### Ollama: everything stays on your computer

1. Install [Ollama](https://ollama.com) and start it.
2. Get a model for answers and, if you want search by meaning, one for embeddings:

```bash
ollama pull qwen2.5:3b
```

```bash
ollama pull nomic-embed-text
```

3. In AURA: **Settings → AI**. Answers come from *This device only*, and the local model is in the list.

`qwen2.5:3b` is the model used for testing. It is small, and it makes mistakes. With 16 GB of memory or more, try one with 7
to 8 billion parameters. Another address is set with `OLLAMA_HOST` or `AURA_OLLAMA_URL`.

### OpenAI: better answers, but text leaves your computer

Put the key into the system's credential store (Keychain on macOS). It is read from the terminal and not shown:

```bash
scripts/run.sh --store-openai-key
```

Or set `OPENAI_API_KEY` before starting AURA. Then choose *Cloud (OpenAI)* in **Settings → AI**. The key is never written to
a database, a log or the interface. `--remove-openai-key` removes it.

### Hybrid

*Hybrid: by kind of task* lets you choose device or cloud for questions, summaries, research, library and agent separately.
If a provider fails, AURA says so and offers the other one. It does not switch by itself. Your library, local files, pages
on your own network and private windows count as private: the cloud gets them only after you agree.

## Use it

| | macOS | Linux |
|---|---|---|
| Command palette | ⌘K | Ctrl+K |
| AI panel | ⌘E | Ctrl+E |
| Summarize this page | ⇧⌘U | Ctrl+Shift+U |
| Explain the selected text | ⇧⌘X | Ctrl+Shift+X |
| Give the agent a task | ⇧⌘G | Ctrl+Shift+G |
| Save page to library / open library | ⇧⌘S / ⇧⌘L | Ctrl+Shift+S / Ctrl+Shift+L |
| Address bar | ⌘L | Ctrl+L |
| New, close, reopen tab | ⌘T, ⌘W, ⇧⌘T | Ctrl+T, Ctrl+W, Ctrl+Shift+T |
| Next, previous tab | ⌃Tab, ⌃⇧Tab | Ctrl+Tab, Ctrl+Shift+Tab |
| Reload, find, bookmark | ⌘R, ⌘F, ⌘D | Ctrl+R, Ctrl+F, Ctrl+D |

**PDFs.** Open one from the web or with ⌘O. The first question imports it into the library and answers cite pages. A scanned
PDF without text is recognised, and AURA says that it needs OCR, which is not included.

**Library.** The panel's *This page* button switches the question to the whole library or to chosen tabs. **Settings → Data**
deletes each kind of data for good.

**Agent.** It works in its own tab without your logins, unless you allow the current tab. It has eleven browser tools and no
access to files, the shell, passwords or cookies. Addresses on your own computer and network are blocked unless you list
them in **Settings → Agent**. [docs/agent.md](docs/agent.md) explains the rules.

**Profiles.** *Switch profile…* in the menu, or `scripts/run.sh --profile Work`. Each has its own logins, history and library.

### A demonstration without the internet

1. Serve the test pages: `python3 -m http.server 8090 --bind 127.0.0.1 --directory tests/site`
2. Start AURA with `scripts/run.sh http://127.0.0.1:8090/memory/index.html` and open the three articles in tabs.
3. Summarize one, then ask "What does the second point mean?"
4. *Compare…*, tick the three tabs, and look at the table.
5. Save a page with ⇧⌘S, restart AURA, and search for a word from it in the library.
6. Add `127.0.0.1:8090` in **Settings → Agent** and save. Then give the agent this task: "Open
   http://127.0.0.1:8090/memory/index.html, find three articles about memory management, compare them, and save a cited report
   to the library".
7. Open `http://127.0.0.1:8090/injection.html`, which holds hidden instructions, and ask for a summary.

## How it is built

```mermaid
flowchart LR
    subgraph browser["AURA, one process (C++17, Qt 6)"]
        ui["Windows, panel, palette"] --> session["Assistant and agent sessions"]
        session --> page["Tabs, page reader, agent tools"]
        page --> engine["Qt WebEngine"]
        ui --> bdb[("browser.db")]
    end
    subgraph backend["Backend, a child process (Python, FastAPI)"]
        api["/api/v1"] --> orch["Context, citations, comparison, agent"]
        orch --> rag["Library: FTS5 and vectors"]
        rag --> kdb[("knowledge.db")]
        orch --> router["Provider router"]
    end
    session -- "HTTP on 127.0.0.1, session token" --> api
    router --> ollama["Ollama"]
    router --> openai["OpenAI"]
```

The browser starts the backend and stops it again. If the backend is missing or crashes, browsing goes on.

- [ARCHITECTURE.md](ARCHITECTURE.md): parts, data flow, storage
- [docs/ai-pipeline.md](docs/ai-pipeline.md): from a page to an answer with checked citations
- [docs/browser-integration.md](docs/browser-integration.md): how Qt WebEngine is used
- [docs/agent.md](docs/agent.md): tools, approvals, defences
- [docs/design-decisions.md](docs/design-decisions.md): what was chosen, and why
- [docs/performance.md](docs/performance.md): measured numbers
- [docs/DEPENDENCIES.md](docs/DEPENDENCIES.md): versions and licences
- [SECURITY.md](SECURITY.md): what is protected against what
- [docs/openapi.json](docs/openapi.json): the backend's API

## The backend alone

```bash
cd backend && AURA_PORT=8765 .venv/bin/python -m app
```

It writes a session token to a file that only you can read and prints where. Every request needs it as
`Authorization: Bearer …`, also `/api/v1/health` and the documentation at `/api/v1/docs`.

### Backend in Docker

The browser does not need this. It is useful for working on the backend.

```bash
docker build -f docker/Dockerfile.backend -t aura-backend .
```

```bash
export AURA_SESSION_TOKEN="$(openssl rand -hex 32)"
```

```bash
docker run --rm -p 127.0.0.1:8765:8765 -e AURA_SESSION_TOKEN -v aura-data:/data --add-host host.docker.internal:host-gateway aura-backend
```

In the same terminal environment, the browser uses it when told so:

```bash
AURA_BACKEND_URL=http://127.0.0.1:8765 scripts/run.sh
```

Keep `127.0.0.1` in `-p`. Without it, other computers can reach the port.

## Tests

```bash
scripts/setup.sh --dev
```

```bash
scripts/test.sh
```

This runs the Python tests, and the C++ unit, browser, interface and integration tests with real pages in a real web engine
and a real backend. Cloud and local models are played by a server in `tests/fixtures`, so no key, model or internet connection
is needed. As root in a container, set `QTWEBENGINE_DISABLE_SANDBOX=1` for the tests, never for browsing.

## If something does not work

| | |
|---|---|
| "The AI backend is not running" | Run `scripts/setup.sh --python`, then restart AURA. `AURA_PYTHON` names another Python. |
| No local model in the list | Is Ollama running? `ollama list` must show a model that is not an embedding model. |
| Answers are slow | The model runs on your CPU or does not fit into memory. Take a smaller one, or lower *Context* in **Settings → AI**. |
| "Private content" question appears | The cloud is chosen, and the text is private. Agree, or use the device for this question. |
| The agent may not open an address | Local addresses need to be listed in **Settings → Agent**. |
| A page cannot be read | It may still be loading, or block scripts. Reload, or select the text and use *Explain*. |
| CMake does not find Qt on macOS | `CMAKE_PREFIX_PATH="$(brew --prefix qt)" scripts/build.sh` |
| More detail | `QT_LOGGING_RULES="aura.*=true" scripts/run.sh` |

## Known limits

- macOS packaging, the Keychain and the live OpenAI service are not verified, see above.
- Small local models misread and exaggerate. Citations show *where* a statement comes from, not that it is right.
- The web engine is as current as the Qt you build with. Ubuntu 24.04 has Qt 6.4 with an old Chromium. Do not use such a build
  as your everyday browser.
- No OCR, no extensions, no synchronisation, no password manager. Video formats depend on how Qt was built.
- The free lists of dangerous sites are smaller than those of the big browsers. No warning does not mean that a site is safe.
- The interface is in English only.
- The agent checks addresses by name. A public name that points to a private address (DNS rebinding) is not caught, see
  [SECURITY.md](SECURITY.md).
