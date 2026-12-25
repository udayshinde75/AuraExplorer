# Browser integration

## Pages

`WebPage` applies AURA's rules to Qt WebEngine: which schemes may be opened, new windows, permissions (asked per site,
in the notice bar), certificate errors (never ignored), and what an agent page may not do at all.

A site on one of the lists of dangerous sites is not opened. `WebPage` asks `SiteGuard` for every navigation, redirects and frames
included, and shows `resources/html/warning.html` instead. See [SECURITY.md](../SECURITY.md#dangerous-sites).

Pop-ups open as tabs only after a click. `file:` can be opened by the user, not by a web page.

## The page script

`aura_page.js` is installed in the *application world*. It offers four things to the browser: `extract`, `elements`,
`describe` and the actions `click`, `fill`, `scroll`. Elements get stable ids such as `e12`, valid until the page is left.
The browser never builds script text from foreign strings: arguments are passed as JSON.

- Reading happens on demand, never by itself. The result is cached until the page changes.
- Extraction works on pages that load late: it waits until the text stops growing, within a limit.
- PDFs in a tab have no DOM to read. AURA offers to import the file, fetched with the tab's cookies, and then answers from
  the library copy.
- Password fields are not reported as controls at all.

## Threads

Qt WebEngine's callbacks arrive on the GUI thread. Work that could block (reading files for upload, computing hashes of
large pages) runs in a thread pool through Qt Concurrent. Streaming text is redrawn at an interval that grows with the
cost of drawing it.

## Profiles and private windows

A private window has its own web profile without storage, writes no history and marks its requests as `ephemeral`: the
backend keeps that conversation in memory only. Downloads made there are real files and stay.

## macOS

Written for macOS, but only compiled and tested on Linux so far; see PROJECT_STATUS.md.

- Shortcuts are declared once with Qt's `Ctrl`, which is Command on macOS. History is ⌘Y there, because ⌘H hides the app.
- Data: `~/Library/Application Support/AURA`. Key: login Keychain, through the Security framework.
- `Info.plist` has the usage texts for camera, microphone and location, without which macOS ends the app when a site asks.
- `scripts/package-macos.sh` runs `macdeployqt`, signs from the inside out and gives the web engine's helper the JIT
  entitlement. The bundle contains the backend's source, but no Python: `setup.sh --app` creates its environment in the
  user's data folder, because a signed bundle must not change.
