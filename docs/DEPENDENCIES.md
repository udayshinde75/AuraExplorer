# Dependencies

## Browser

| | Version | Why | Licence |
|---|---|---|---|
| Qt (Core, Gui, Widgets, Network, Sql, Svg, Concurrent, WebEngine) | 6.4 or newer | Interface, Chromium, HTTP, SQLite | LGPL-3.0; WebEngine includes Chromium |
| libsecret | any, Linux only, optional | Stores the OpenAI key | LGPL-2.1 |
| Security.framework | macOS only | Stores the OpenAI key in the Keychain | system |
| GoogleTest, Qt Test | tests only | | BSD-3, LGPL-3.0 |

Ubuntu packages: `qt6-base-dev qt6-webengine-dev qt6-webengine-dev-tools libqt6svg6-dev libqt6sql6-sqlite libsecret-1-dev
libgtest-dev libgmock-dev cmake ninja-build pkg-config`. Homebrew: `cmake ninja python@3.12 qt qtwebengine googletest`.

## Backend

Exact versions are in `backend/requirements.txt`.

| | Why |
|---|---|
| FastAPI, Pydantic, Uvicorn | API, validation, OpenAPI, server |
| HTTPX | Calls to Ollama and OpenAI, with streaming and cancellation. No vendor SDK is used. |
| PyMuPDF | PDF text with page numbers |
| Beautiful Soup | Cleans HTML when structured extraction was not possible |
| NumPy | Compares embedding vectors |
| python-multipart | PDF upload |
| Sentence Transformers (optional) | Embeddings without Ollama. Large: it brings PyTorch. |

Tools: pytest, pytest-asyncio, pytest-xdist, ruff, openapi-spec-validator.

**Licence note:** PyMuPDF is AGPL-3.0 or commercial. Anyone who distributes AURA has to follow one of the two. It is used in one
file, `backend/app/documents/pdf_worker.py`, and could be replaced there.

## At run time

- **Ollama**, optional, for local models. Not part of AURA.
- **OpenAI API**, optional, with your own key.
- **Lists of dangerous sites**, free, without an account. AURA downloads them while it runs; they are not part of this repository.
  - [phishing-filter](https://gitlab.com/malware-filter/phishing-filter), CC BY-SA 4.0, made from OpenPhish, IPThreat and PhishTank.
  - [urlhaus-filter](https://gitlab.com/malware-filter/urlhaus-filter), CC0 and MIT, made from URLhaus by abuse.ch.

  `AURA_SITE_LISTS_URL` names another folder with the same two files; empty, nothing is downloaded.
