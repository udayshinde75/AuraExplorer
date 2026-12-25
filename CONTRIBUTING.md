# Contributing

## Setup

```bash
scripts/setup.sh --dev
```

```bash
scripts/build.sh debug
```

```bash
scripts/test.sh debug
```

In CLion, open the project folder and enable a preset from `CMakePresets.json` (`macos-debug` on a Mac).

## Before a commit

- `scripts/check-format.sh --fix` formats C++ (clang-format) and Python (ruff).
- `clang-tidy -p build/debug app/path/File.cpp` for changed C++ files. The configuration treats findings as errors.
- After a change to the API or a migration: `backend/.venv/bin/python scripts/export_schemas.py`. CI checks that the files are
  current.
- Tests run without a key, a model or the internet. Keep it that way: use `tests/fixtures/fake_llm_server.py`.

## Rules of the code

- C++17, RAII, no owning raw pointers. A bare `new` is only for objects with a Qt parent.
- Nothing may block the GUI thread.
- `aura_core` has no widgets and no web engine; `ui/` contains no logic that a test could not reach otherwise.
- Applied migrations never change. Add a new file.
- Text from pages, documents and models is untrusted wherever it appears. Prompts are built in `prompts.py` only.
- A change to what the agent may do needs a test that shows what is refused.
- A test asserts behaviour. If a real model or page showed a fault, the test says so.
