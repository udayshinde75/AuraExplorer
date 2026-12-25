# Security

## What AURA defends against

1. **Hostile web pages and documents** that try to give the model instructions, make the agent act, or read private data.
2. **Other web pages and programs** that try to use the backend.
3. **Known phishing and malware sites** that the user is led to.
4. **Accidental disclosure**: private content or keys that reach a cloud service, a log or a database unnoticed.

It does not defend against malware that already runs as the same user, or against bugs in Chromium: keep Qt up to date.

## Foreign text is data

No defence that relies on a model following rules is complete. AURA uses such rules, and does not depend on them:

- Page and document text appears in prompts only as numbered sources, between markers a page cannot predict or close. Hidden
  text is not read.
- Paragraphs that look like instructions to an AI are left out before the model sees them, titles included, and the user is
  told. This was added after a test in which `qwen2.5:3b` obeyed such a paragraph although its rules forbid it.
- A model's output has no power of its own. In answers, invented citations and links are removed, images and HTML are not
  loaded, and links open only when clicked. An address that is not one of the sources is shown in full first and needs a
  confirmation. In agent tasks, output is only a *proposal* for one of eleven tools.

## Dangerous sites

`app/safety/SiteGuard.cpp` compares every address a tab or a frame is about to open with two lists of host names, one of phishing
and one of malware sites. An entry covers its subdomains.

- **No visited address leaves the computer.** AURA downloads the complete lists, about every 12 hours, and compares them here. The
  publisher sees only that a copy of AURA at this IP address fetched a list.
- A listed site is not contacted. A warning page takes its place, with the site's name and two choices: go back, or open it anyway.
  The second one applies to that site until AURA ends. A web page can neither open nor imitate its way past the warning.
- Frames with a listed address stay empty, and files from one are not saved.
- The agent cannot open a listed site at all, even one that the user allowed.
- A list that cannot be fetched, is cut short or is something else, such as a Wi-Fi login page, never replaces the last good one.
  **Settings > Browser** shows how many sites are known and since when, and can turn the warnings off.

To see the warning without a dangerous site, open `https://dangerous.invalid`. That name cannot exist.

This is a net with holes. New phishing sites are often online for hours before anyone lists them, and these free lists are much
smaller than the ones in Chrome or Safari. No warning does not mean that a site is safe.

## The agent

Every proposal is validated against the tool's schema, then judged twice; the stricter judgement wins.

- **Backend** (`backend/app/agents/policy.py`): provenance. An address or typed text is accepted without asking only if it
  demonstrably comes from the user's instruction, the approved plan or an unmodified link. That stops the usual way to
  leak data, an address with stolen text in it.
- **Browser** (`app/agent/AgentPolicy.cpp`): the live element. Submitting, sending, buying, uploading or changing anything
  needs approval each time. Password, payment and file fields are refused. The element is checked again right before the
  action, so a page cannot swap it after the approval.
- Only `http` and `https`; this computer and private networks are blocked, in all their spellings, unless the user lists an
  address. The address after a redirect is checked as well.
- The agent browses in a web profile without the user's logins and cookies, unless the user hands over the current tab for
  that task. It has no tool for files, the shell, passwords, cookies or downloads.

An observation for an action that needed approval is accepted by the backend only together with the approval.

## The backend

- Listens on `127.0.0.1` only, on a port chosen at start. Other addresses are refused outside the container image.
- **Being local is not enough.** Every request, `/health` included, needs a random token created for that start. The browser
  passes it through the environment of the child process.
- The `Host` header must be a loopback name (against DNS rebinding), and requests with an `Origin` are refused, as browsers
  send one for every web page. There is no CORS.
- Bodies are limited in size, inputs are validated, SQL is parameterized. PDFs are parsed in a separate, limited process.
- Errors carry a code, a message and a request id, never a stack trace or a secret.

## Keys and private data

- The OpenAI key comes from `OPENAI_API_KEY` or the system's credential store (Keychain, or the Secret Service on Linux). It is
  never written to a database, setting, log or error, and never shown. A filter removes it and the token from every log line.
- Private content goes to the cloud only with consent: see [docs/ai-pipeline.md](docs/ai-pipeline.md#4-choosing-the-provider).
  A failing provider is never replaced silently.
- Profile folders are readable by the user only. The databases are not encrypted; use the disk encryption of the system.
- Settings > Data deletes history, cookies, conversations, agent logs and the library.

## Known limits

- **DNS**: the agent's check of private addresses looks at names, not at what they resolve to. A public name that points to a
  private address is not detected before the request.
- **Dangerous sites**: only whole hosts are listed, so a bad page on an otherwise good site is not recognised. Images and scripts
  that a page loads from a listed host are not stopped. A download is refused after its request was sent, not before.
- The filter for instructions is a pattern check, mainly for English. It misses unusual wordings, and it can leave out harmless
  text *about* such attacks. What gets through can still distort an answer, but cannot act: see the agent's checks above.
- The citation check finds careless citations, not wrong conclusions.
- A program running as the same user can read the child's environment and the databases.
- The agent's isolation is that of a private browser window: sites can still see the user's IP address.
- Private windows: files the user downloads stay on the disk, and are not listed.

## How this is tested

`backend/tests/test_security.py` and `test_agent.py`; `tests/unit/test_agent_policy.cpp`; `tests/browser/test_controller.cpp`
with real pages; `tests/unit/test_site_guard.cpp` and `tests/browser/test_warning.cpp` for dangerous sites;
`tests/integration` for the whole chain, including a page with hidden and visible instructions, a refused form submission, and
a forbidden address.

## Reporting a problem

Please report security problems privately to the owner of the repository, not in a public issue.
