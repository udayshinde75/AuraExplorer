# AI pipeline

## 1. Reading a page

`resources/js/aura_page.js` runs in its own JavaScript world: the page can neither see nor replace it. It returns
structure, never HTML: title, address, description, language, headings with their text, links, the current selection.
Navigation, ads, cookie notices, repeated blocks and text that is not visible are left out. It waits for pages that
fill themselves by script, within a limit, and stops at fixed limits for size and time.

The backend applies the same kind of cleaning again (`html_cleaner.py`), because it does not trust its input.

## 2. Choosing what the model sees

`context.py` splits the page into sections and passages, scores them against the question with BM25, and keeps the best
ones that fit. Kept passages go back into reading order. The budget is the context window minus the reserved answer,
the history, the rules and a margin. Token counts are estimates that err on the high side; no tokenizer is bundled.

Every kept passage becomes a numbered source with title, address, heading and, for PDFs, the page. When something was
left out, the answer says so.

Follow-ups: "the second point" is resolved to that item of the previous answer (`references.py`), and the search uses
the previous question too.

## 3. The prompt

`prompts.py` is the only place where instructions and foreign text meet. Sources are enclosed in markers with a
boundary that depends on a secret of the process, so a page cannot close its own block. Text that imitates a marker or a
chat template is neutralised first. The rules say that text inside sources is information and never an instruction. Small
models do not keep that rule reliably, so paragraphs and titles that look like instructions to an AI are left out
(`without_instructions`), and the answer carries a warning.

## 4. Choosing the provider

| Mode | Behaviour |
|---|---|
| Local | Only Ollama. The cloud provider is refused, whatever a request says. |
| Cloud | OpenAI. |
| Hybrid | Per kind of task (questions, summaries, research, documents, agent). Private content stays local. |

*Private* is: the library, local files, pages on this computer or a private network, private windows, and every
conversation that ever contained one of these. Sending private content off the device needs consent, per request or as a
setting. An Ollama server on another machine counts as off the device too, and Ollama's own cloud models are hidden and
refused.

If a provider fails, the error explains why and may *describe* a fallback. Nothing is switched until the user presses the
button.

## 5. Checking the answer

`citations.py` removes citation numbers that match no source and links that appear in no source, and reports how many. It
also flags citations whose sentence shares almost no words with the cited passage. That is a cheap lexical check: it
finds careless citations, it does not prove correct ones.

The user can open every citation: the source's text is shown, and its page or PDF page opens.

## Comparison and research

The user picks the tabs. The report is written in steps, each small enough for a 3B model:

1. **Notes**: each page is read alone, so the source of a note is known without asking the model. A note whose words mostly
   do not occur on the page is dropped: models add what they know from training, and that must not be cited as the page.
2. **Aspects**: the rows of the table, chosen from all notes.
3. **Columns**: one call per source, which sees the notes on that source only. When a small model filled in the whole
   table at once, it copied one source's statement into every column. Now it cannot.
4. **Conclusion**: agreements, differences and a conclusion, written from the finished table.

The code writes the Markdown and the citations. A cell its source does not support becomes "—". An agreement needs
two sources that really say it, and a sentence of the conclusion needs support in every source it names. What is left is
marked as interpretation. If the conclusion is dropped completely, the user is told.

The word checks work only where page and answer are in the same language (English so far). They find foreign statements, not
wrong ones: a cell can still be a poor answer to its aspect.

Ollama generates the keys of a JSON schema in alphabetical order. The keys are named so that this order is also the sensible
order of thinking. All texts in the schemas have a maximum length, so no reply ends before its JSON is complete.

## Library

- **Import**: pages, selections, answers, reports and PDFs. PDFs are parsed by PyMuPDF in a separate process with limits
  for time, pages and text. A PDF without a text layer is stored and reported as needing OCR.
- **Chunks** of about 320 tokens with 40 tokens of overlap, never across PDF pages.
- **Search**: SQLite FTS5 with BM25 ranking and stemming. With an embedding model, a cosine search over stored vectors
  is merged in by reciprocal rank fusion. Vectors are computed in the background after saving. Until they are ready,
  questions use the full-text search and say so. Vectors are compared by brute force, which is fine for a personal library.
- **Questions**: a passage must share enough of the question's words, or be similar enough by meaning. If nothing
  passes, AURA says that the library has no answer and does not call a model.

## Streaming

Server-sent events: `meta` (provider, model, sources), `status`, `token`, then `done` with the complete checked answer,
or `error`. The text in `done` replaces the streamed text, because citations are checked at the end.
