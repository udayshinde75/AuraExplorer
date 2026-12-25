# Project status

**Version 0.1.0, first complete version.** Last update: 25 December 2026.

Read this first when continuing the work. Do not regenerate components that work.

## Where things stand

| Area | State | Verified by |
|---|---|---|
| Browser: tabs, navigation, bookmarks, history, downloads, session, profiles, private windows, PDF viewing | done | tests with real pages in Qt WebEngine, and use of the running app |
| Warnings about dangerous sites | done | 20 tests with real pages and a test server; the real lists were downloaded by the running app |
| AI panel, streaming, page reading, summaries, follow-ups, saved conversations | done | tests, and `qwen2.5:3b` through the app |
| Comparison and research across chosen tabs | done | tests, and `qwen2.5:3b` through the app |
| Library: pages, PDFs, selections, answers; full-text search and search by meaning | done | tests; embeddings with `nomic-embed-text` |
| Agent: plan, approval, tools, report, log | done | tests, and whole tasks with `qwen2.5:3b` through the app, one of them on nodejs.org |
| Ollama | done | real server 0.40.25 on the CPU |
| OpenAI | done, **not verified live** | mock HTTP server only, no key was available |
| Linux build, install, run | done | Ubuntu 24.04, x86_64, Qt 6.4.2, new clone in an empty folder |
| macOS build, tests, start, browsing | done | MacBook Air M2, macOS 27.0.1, Homebrew Qt 6.12.1, Apple clang 21: 236 Python and 171 C++ tests |
| macOS Keychain, Command shortcuts, `.dmg` | written, **not verified** | not tried yet |
| CI workflow | Linux and backend jobs pass; macOS job **not passed yet** | 25 December 2026: on `macos-26` it installs and builds, 170 of 171 C++ tests pass, see below |
| Backend container | done | built, started, answers with a token, refuses without |
| Sentence Transformers as embedding source | written, **not verified** | only the "not installed" path is tested |

## Tests

Last full run, all passed:

| Suite | Tests | Time |
|---|---|---|
| Backend (`pytest`), Python 3.11, 3.12 and 3.13 | 236 | 6 s |
| C++ unit | 77 | together 25 s |
| C++ browser (real web engine) | 55 | |
| C++ interface | 14 | |
| C++ integration (real backend process, models played by a test server) | 25 | |

- AddressSanitizer and UndefinedBehaviorSanitizer: all C++ tests pass. Details in [docs/performance.md](docs/performance.md).
  After the warnings about dangerous sites were added, the unit tests and the tab and warning tests were repeated with them on
  macOS and pass. The `ci` preset builds on Ubuntu 24.04 (ARM64) without a warning, and all 170 C++ tests pass there.
  `clang-tidy` was not repeated for that change.
- `-Wall -Wextra -Wpedantic -Werror` builds without a warning. `clang-tidy`, `clang-format` and `ruff` report nothing.
- A new clone was set up, built, tested and installed. The installed app ran while the source folder was moved away.

## Not verified, in detail

1. **macOS, in part.** The preset `macos-release`, the tests and the app itself work. Not tried: the Keychain, Command shortcuts,
   `scripts/package-macos.sh` and the Homebrew part of `scripts/setup.sh` (the packages were already there or installed by hand).
2. **OpenAI live.** Request and response formats follow the documentation and are tested against a mock.
3. **The macOS job on GitHub.** No `macos-15` machine was free, so it uses `macos-26`. There 22 of 170 C++ tests
   failed twice. 21 of them waited for the stand-in model server, whose start looked up a host name, which takes too long there.
   One showed a real bug: a tab that was still opening its first page was missing after a restart. Both were reproduced on a
   real Mac and fixed. In the next run those passed, and one other test failed: a page did not answer for 15 s, which is also
   how long Chromium waits for a page process that does not connect. The same failure appears here when such a process is made
   to hang, but why it happened there is not known. The tests now wait longer than Chromium does, two run at a time instead of
   four, and failed tests show Chromium's log. The job has not run with these changes yet.
4. **Most public websites.** The build machine reaches few hosts. Browsing, questions and an agent task were tried on nodejs.org.
   No search engine was reachable, so agent tasks that start with a web search were not tried.

## Known problems

- Small local models make mistakes: cells that miss their aspect, generic conclusions. Citations show the origin of a statement,
  not that it is true.
- The filter against instructions hidden in pages knows usual wordings, mainly English ones (SECURITY.md).
- The agent recognises private addresses by name and literal address. A public name that resolves to a private address is not
  caught (SECURITY.md).
- Dangerous sites are recognised by host name and only if a free list has them. New ones are missed (SECURITY.md).
- Downloads started in a private window are not listed.
- Ubuntu's Qt 6.4 contains an old Chromium. Build with a current Qt before using AURA for everyday browsing.
- Starting AURA again with an address does not open it in the running window; it only says that AURA is already running.
- No known crash.

## Next steps

1. Look at the first real run of the macOS job in `.github/workflows/ci.yml`. If no Mac is free, use "Re-run failed jobs".
2. On the Mac: `scripts/package-macos.sh`.
3. Check with a Mac: Command shortcuts, `--store-openai-key` with the Keychain, full screen, opening links from other apps.
4. Try OpenAI with a real key: a question, a comparison, a cancelled answer.
5. Give the agent a task that starts with a web search.
6. Later: OCR for scanned PDFs, resolved-address check for the agent, translations.

## Build machine

| | |
|---|---|
| System | Ubuntu 24.04.5 LTS, x86_64, cloud container, 4 virtual CPUs, 15 GiB memory, 60 GB free disk, no GPU |
| Compiler | GCC 13.3; clang-format and clang-tidy 18.1.3 |
| Build | CMake 3.28.3, Ninja 1.11.1 |
| Qt | 6.4.2 with WebEngine (Chromium 102) |
| Python | 3.12 for the app; the backend tests also run with 3.11 and 3.13 |
| SQLite | with FTS5 |
| Tools | git 2.43, Docker 29.10.2, apt, uv |
| Display | Xvfb with openbox |
| Models | Ollama 0.40.25 (conda-forge build): `qwen2.5:3b`, `llama3.2:1b`, `nomic-embed-text` |

Installed for the work: the packages in [docs/DEPENDENCIES.md](docs/DEPENDENCIES.md), and `xvfb`, `openbox`, `xdotool`,
`imagemagick`, `valgrind`, `ccache`, fonts and `sqlite3` for testing.

## Files

[ARCHITECTURE.md](ARCHITECTURE.md) lists the folders and what belongs where.
