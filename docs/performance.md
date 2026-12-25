# Performance

Every number here was measured, on the machine named below. None is an estimate, and none comes from a Mac.
Measure your own machine with the commands at the end.

**Machine:** cloud container, x86_64, 4 virtual CPUs, 15 GiB memory, no GPU, Ubuntu 24.04, Qt 6.4.2, Release build,
software rendering on a virtual display. Pages were served from the same machine, so there is no network time in them.
**Models:** Ollama 0.40.25 on the CPU, `qwen2.5:3b` (Q4_K_M), `nomic-embed-text`.

## Browser

| What | Result |
| --- | --- |
| Start until a page has loaded | 0.38 s |
| Start until the AI backend is ready (in the background) | 0.74–0.81 s |
| Load a small local page in an open tab | 11 ms median of 15 |
| Open a tab: time the GUI thread is busy | 1.7 ms median of 8 |
| Open a tab: page finished | 38 ms median of 8 |
| Read a page of 7,199 characters for the assistant | 1.3 ms median of 10, 7.5 ms at most |
| Read a page of 144,989 characters | 2.9 ms median of 10, 35 ms at most |
| Memory with one page open (proportional set size) | 416 MB: browser 232, web engine 113, backend 71 |
| CPU while idle | 0.2–0.5 % of one core |

## Library

| What | Result |
| --- | --- |
| Import a PDF of 10 / 200 pages | 0.18 s / 0.39 s |
| Full-text search (about 210 pages saved) | 5.7 ms median of 12 |
| Search by meaning | 40 ms median of 12 |
| Search by meaning while passages are being embedded | 1.2 s median of 12 |
| Embedding passages in the background | 3.7 per second |

## Local model on this CPU

| What | First words | Complete |
| --- | --- | --- |
| Question about a page (first one, page not seen before) | 1.9 s | 4.3 s |
| Follow-up about the same page | 0.2 s | 3.3 s |
| Question about a long public page (8,704 characters on nodejs.org) | 35 s | 48 s |
| Comparison of two pages with a table | | 91 s |
| Agent, local test pages: open an index, read three articles, compare, save a cited report | | 184 s after approval |
| The same task on nodejs.org, with four much longer pages | | 281 s after approval |

The last four rows were measured once each, in the app. Without a GPU, reading a long page takes the model most of the time, and
every page is read separately, so the time grows with length and number of pages.

## Leaks

- 500 page loads in one tab: the browser process stayed at 227–231 MB. The web engine grew by 0.5 MB per page over the
  first 60 pages and by 0.1 MB per page between 250 and 500, which fits a cache that fills up. The cause was not traced
  further.
- 150 tabs opened and closed: 136.8 MB after 50, 137.1 MB after 150.
- All C++ tests pass with AddressSanitizer and UndefinedBehaviorSanitizer. LeakSanitizer finds nothing in the unit
  tests. It is off for tests with pages, because Chromium itself is not free of reports, and so is one check
  (`new_delete_type_mismatch`) that fails inside Chromium.

## What measuring found

- Every backend request took 44 ms, now 1.7 ms: the listening socket did not name its protocol, so asyncio left Nagle's
  algorithm on.
- Saving a long PDF or asking about it waited until all its passages were embedded, which took minutes on a CPU.
  This now happens in the background, and answers use keyword search until it is done.
- A long answer took about 60 s to draw, now 0.5 s. `QTextDocument::setMarkdown` on a visible widget lays the text out
  again for every block, so the document is built first and then shown.
- The agent needed about 6.5 minutes on the local pages and sometimes failed. Ollama generates the keys of a JSON schema in
  alphabetical order, so the model chose arguments before the tool. Other key names, schemas with only the possible steps, and
  no model call for obvious steps brought it to 3 minutes.
- On a real documentation site the agent first did not finish within 8 minutes. It followed footer links, repeated a failing search,
  and thought until the output limit cut off its JSON. Ranking the links, remembering failures and limiting lengths fixed that.

## Measure it yourself

```bash
scripts/build.sh release
```

```bash
build/release/tests/aura_measure
```

```bash
python3 tests/perf/app.py build/release/aura
```

```bash
backend/.venv/bin/python tests/perf/ai.py qwen2.5:3b nomic-embed-text:latest
```

The first two work on any system, `app.py` only on Linux, and `ai.py` needs a running Ollama with these models.
