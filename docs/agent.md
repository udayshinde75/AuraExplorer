# The agent

```mermaid
stateDiagram-v2
    [*] --> Plan: instruction
    Plan --> AwaitingPlan: steps shown
    AwaitingPlan --> Execute: user approves
    Execute --> AwaitingAction: consequential
    AwaitingAction --> Execute: user allows
    AwaitingAction --> Reason: user refuses
    Execute --> Observe: browser acts and reports
    Observe --> Reason: notes taken
    Reason --> Execute: next step
    Reason --> Complete: finished, step limit, or no valid step
    Complete --> [*]: cited report
```

The backend decides on one step at a time. The browser carries it out and reports what happened. Everything is recorded:
task, plan, each action with its arguments, reason, approval and result.

## Tools

`navigate`, `create_tab`, `switch_tab`, `close_tab`, `get_current_url`, `get_page_title`, `get_page_content`,
`extract_links`, `click`, `fill`, `scroll`. There is no tool for files, the shell, passwords, cookies or downloads, and
a request for one is rejected before it reaches the browser.

## Who decides

The model only proposes. Two independent checks follow, and the stricter one wins.

1. **Backend: where does it come from?** An address is opened without asking only if it is in the instruction, in the
   approved plan, an unmodified link of a visited page, or a search on the configured search engine. An address with
   anything added, such as a query with text from a page, needs approval. So does typed text that is not in the instruction.
2. **Browser: what is it really?** It looks at the live element, not at what the model or the page called it. Links to
   other places, form submission, buttons, file inputs, password and payment fields are judged there. Before a click it
   checks that the element is still the one that was approved.

| Always blocked | Asks each time | Allowed after the plan |
|---|---|---|
| `javascript:`, `file:`, `data:` and all but `http(s)` | Submitting a form | Opening pages, as defined above |
| This computer and private networks, unless listed in the settings | Any other button | Reading, listing links, scrolling |
| Password, payment and file fields | Typing text that is not in the instruction | Links of visited pages |
| Downloads, permissions, dialogs | Addresses of unclear origin | Tabs that show or hide content |

Pages the agent opens use a web profile without the user's logins. The user can hand over the current tab, logins included,
for one task with a checkbox.

## Choosing a step

Obvious steps need no model: reading a page that was just opened, opening the addresses of the approved plan, and, for "open
this index and find three articles", the links below the index that fit the topic. When the requested number of sources has
been read, the agent stops and writes the report. A start page the user named does not count as one of them.

For everything else the model answers with JSON for a schema that is built anew for every step. It contains only the tools
that make sense at that moment and the ids of at most eight links, ranked by topic and by closeness to the start page. If the
choice is still not usable, the best ranked link is opened. When every link found has been read, the first rejected proposal
ends the search. Addresses that failed are not tried again, and an unreachable search engine is not offered any more.

## Reports

Reading a page produces notes, taken from that page alone. The report is written from the notes with the pipeline that
also compares tabs, so its citations work the same way. The plan contains the topic of the task, and the report is about that
topic, not about the browsing.

## What to expect from small models

The checks do not depend on the model; the quality does. With a 3B model on a CPU, expect a step to take 10 to 60
seconds, detours, and a report with an occasional wrong statement. The step limit and the rejection of repeated or
made-up steps keep such a run finite.
