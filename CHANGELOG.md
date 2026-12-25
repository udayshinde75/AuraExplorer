# Changelog

## 0.1.0 (unreleased)

First version.

- Browser: tabs, session restore, address and search bar, bookmarks, history, downloads, profiles, private windows, PDF viewing,
  find in page, zoom, full screen, command palette.
- Assistant: questions about the page with streaming and checked citations, six kinds of summaries, explanations of a
  selection, comparison and research across chosen tabs, saved conversations.
- Library: pages, PDFs, selections, answers and reports; full-text search and optional search by meaning; questions with page
  citations.
- Agent: plan, approval, eleven browser tools, cited report, complete log.
- Dangerous sites: a warning replaces known phishing and malware sites, their downloads are refused, and the agent cannot open them.
  The lists are compared on the computer, so no visited address is sent anywhere.
- Defences against instructions in pages: such passages are left out, unlisted links need a confirmation.
- Providers: Ollama and OpenAI; local, cloud and hybrid mode; consent for private content.
- Linux and macOS (Apple Silicon) builds tested; macOS packaging written, not yet verified.
- Fixed: reasoning models in Ollama, such as `qwen3.5`, returned an empty answer because hidden thoughts used up its length.
- Fixed: a tab that was still opening its first page when AURA was closed was missing at the next start.
- Fixed: addresses of the backend are built correctly with newer Qt versions when the base address ends in a slash.
