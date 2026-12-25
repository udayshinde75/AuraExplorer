# Design decisions

Each entry: what was decided, and why the obvious alternative was not taken.

1. **Two processes, two databases.** The backend can crash, hang on a model or be missing without affecting browsing. One
   writer per database removes a class of locking and migration problems. The price is that history and library cannot be
   joined in SQL, which nothing needs.
2. **The browser starts the backend** and passes a new token each time, instead of a service that is always running. No
   installed daemon, no fixed port, nothing left behind.
3. **Settings travel with each request.** The browser owns them; the backend has no copy that could disagree. It still
   enforces the rules that matter, such as the refusal of the cloud in local mode.
4. **Widgets, not QML**, for the interface: native text input, accessibility and shortcuts, and no second rendering stack next
   to Chromium.
5. **Structure, not DOM.** The page script returns headings and text. That is smaller by orders of magnitude, and gives
   citations a place to point to.
6. **Lexical ranking first, embeddings optional.** BM25 works without a model, download or start-up time. Embeddings are added
   by rank fusion when available, so the two scores never have to be compared.
7. **Vectors in SQLite, compared by brute force.** A personal library has thousands of passages, not millions. A vector database
   would be a dependency without a benefit.
8. **Citations by construction where possible, checked elsewhere.** Notes are taken from one source at a time and tables are
   written by code from structured output. This came from testing with a real 3B model, which garbled free-form tables and
   claimed agreements that no source supported. For the same reason each column of a table is filled in by a call that sees one
   source only: it costs more calls, and makes copying between sources impossible.
9. **Provenance instead of judging intent** for the agent. Whether a text is malicious cannot be decided reliably. Where an
   address came from can.
10. **Two policies, in two languages.** Duplicated on purpose: the backend knows the origin of a value, the browser knows the
    real element. Neither has to trust the other.
11. **One agent step per request**, with the state in the database. The user can stop at any point, a provider failure can be
    retried, and the log is complete.
12. **An installed app does not contain Python.** A signed macOS bundle must not change, and a relocatable Python would double
    its size. `setup.sh --app` creates the environment in the user's folder.
13. **Qt 6.4 as the minimum**, the version of Ubuntu 24.04, so that anyone can build it from packages. Newer interfaces are
    used behind version checks.
14. **Long answers are built outside the widget.** `QTextDocument::setMarkdown` on a visible document is quadratic: a test
    with 3000 list items went from a minute to half a second.
