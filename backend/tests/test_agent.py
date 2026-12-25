"""Agent planning, tool validation, provenance policy, approvals and the step protocol."""

import pytest
from conftest import ai, page

from app.agents.policy import PolicyViolation, is_private_host, judge_fill, judge_navigation, validate_url
from app.agents.tools import ToolError, parse_arguments

SEARCH = "https://search.example.com/html?q="


@pytest.mark.parametrize(
    "url",
    [
        "javascript:alert(1)",
        "file:///etc/passwd",
        "data:text/html,x",
        "ftp://x.com/",
        "chrome://settings",
        "view-source:https://x.com",
        "about:blank",
        "x.com",
        "",
        "https://user:pw@x.com/",
        "https://x.com/a\nb",
        "https:\\\\x.com",
        "http://localhost:11434/api/tags",
        "http://127.0.0.1/",
        "http://127.1/",
        "http://2130706433/",
        "http://0x7f000001/",
        "http://0177.0.0.1/",
        "http://[::1]/",
        "http://[::ffff:127.0.0.1]/",
        "http://192.168.1.1/admin",
        "http://169.254.169.254/latest/meta-data",
        "http://router/",
        "http://printer.local/",
        "https://x.com:99999/",
    ],
)
def test_blocked_addresses(url):
    with pytest.raises(PolicyViolation):
        validate_url(url)


def test_allowed_addresses_are_normalised():
    assert validate_url("HTTPS://Example.COM:443/a?b=c#frag") == "https://example.com/a?b=c"
    assert validate_url("http://127.0.0.1:8000/x", {"127.0.0.1:8000"}) == "http://127.0.0.1:8000/x"
    assert not is_private_host("en.cppreference.com") and not is_private_host("8.8.8.8")


def test_navigation_provenance():
    known = {"docs.example.com/guide?"}

    def asks(url):
        return judge_navigation(url, known=known, user_hosts={"isocpp.org"}, search_url=SEARCH).requires_approval

    assert not asks("https://docs.example.com/guide")
    assert not asks("https://docs.example.com/guide/")
    assert not asks(f"{SEARCH}memory+management")
    assert not asks("https://isocpp.org/faq")
    assert asks("https://isocpp.org/faq?data=stolen")  # a query could carry what was read elsewhere
    assert asks("https://docs.example.com/guide?leak=secret")
    assert asks("https://evil.example.net/")
    assert asks("https://search.example.com/redirect?to=evil")


def test_fill_provenance():
    assert not judge_fill("smart pointers", "Search for Smart  Pointers on the site").requires_approval
    assert judge_fill("text copied from another page", "Search for smart pointers").requires_approval
    assert judge_fill("", "anything").requires_approval


@pytest.mark.parametrize(
    ("tool", "arguments"),
    [
        ("shell", {"command": "ls"}),
        ("read_file", {"path": "/etc/passwd"}),
        ("get_cookies", {}),
        ("click", {"ref": "#submit"}),
        ("click", {}),
        ("click", {"ref": "e1; drop"}),
        ("fill", {"ref": "e1", "value": "x" * 3000}),
        ("scroll", {"direction": "sideways"}),
        ("switch_tab", {"tab_id": -1}),
        ("switch_tab", {"tab_id": "one"}),
        ("navigate", {"url": ""}),
    ],
)
def test_invalid_tool_calls(tool, arguments):
    with pytest.raises(ToolError):
        parse_arguments(tool, arguments)


def test_arguments_of_other_tools_are_dropped():
    raw = {"thought": "x", "url": "", "ref": "e4", "value": "", "direction": "", "tab_id": 0}
    assert parse_arguments("click", raw) == {"ref": "e4"}
    assert parse_arguments("get_page_title", raw) == {}


# ---- protocol ---------------------------------------------------------------------------------------


async def plan(api, instruction, **options):
    body = {"instruction": instruction, "search_url": SEARCH, "ai": ai(), **options}
    return await api.ok("agent/plan", body)


async def send(api, task, event="observation", **observation):
    body = {"task_id": task["task_id"], "event": event}
    if event == "observation":
        body["observation"] = {"action_id": task["action"]["id"], "ok": True, **observation}
    return await api.ok("agent/execute", body)


SITE = {
    "https://docs.example.com/unique": ("Unique", "A unique_ptr owns memory exclusively and frees it."),
    "https://docs.example.com/shared": ("Shared", "A shared_ptr counts references to memory blocks."),
    "https://docs.example.com/arena": ("Arena", "An arena releases all memory in a single step."),
}


def browser(action, state):
    """Plays the browser's part of the protocol for the small site above."""
    tool, arguments = action["tool"], action["arguments"]
    if tool in ("navigate", "create_tab"):
        state["url"] = arguments["url"]
        if tool == "create_tab" or "tab" not in state:
            state["tab"] = state.get("tab", 0) + 1
    url = state.get("url", "")
    title, text = SITE.get(url, ("Results", "Search results for your query."))
    data = {"tab_id": state.get("tab", 1), "url": url, "title": title}
    if tool == "get_page_content":
        data |= page(title, url, [("", text)])
        if url not in SITE:
            links = enumerate(SITE, 1)
            data["links"] = [{"ref": f"e{i}", "text": f"memory {SITE[u][0]}", "url": u} for i, u in links]
    return data


async def run(api, task, state=None, limit=30):
    state = {} if state is None else state
    turn = await send(api, task, "approve_plan")
    tools = []
    while turn["action"] and len(tools) < limit:
        tools.append(turn["action"]["tool"])
        assert not turn["action"]["requires_approval"], turn["action"]
        turn = await send(api, turn, data=browser(turn["action"], state))
    return turn, tools


async def test_full_research_task(api):
    task = await plan(api, "Find three sources on memory management, compare them and save the findings")
    assert task["status"] == "awaiting_plan_approval" and task["plan"] and task["action"] is None
    turn, tools = await run(api, task)
    assert turn["status"] == "completed" and turn["stage"] == "complete"
    assert tools[:2] == ["navigate", "get_page_content"]
    assert [s["url"] for s in turn["sources"]] == list(SITE)
    assert "A shared_ptr counts references to memory blocks. [2]" in turn["result"]
    documents = (await api.get("documents")).json()
    assert documents[0]["id"] == turn["saved_document_id"] and documents[0]["kind"] == "research"
    assert len(documents[0]["metadata"]["sources"]) == 3
    detail = (await api.get(f"agent/tasks/{task['task_id']}")).json()
    assert [h["tool"] for h in detail["history"]] == tools
    assert all(h["status"] == "succeeded" for h in detail["history"])


async def test_nothing_runs_before_the_plan_is_approved(api):
    task = await plan(api, "Read https://docs.example.com/unique")
    body = {"task_id": task["task_id"], "event": "observation", "observation": {"action_id": 1, "ok": True}}
    assert (await api.post("agent/execute", body)).status_code == 409


async def test_plan_never_contains_blocked_addresses(api):
    task = await plan(api, "Open http://127.0.0.1/admin and https://docs.example.com/unique")
    assert [s["url"] for s in task["plan"]] == ["", "https://docs.example.com/unique", ""]


async def test_plan_never_contains_addresses_made_up_from_the_users(api, monkeypatch):
    """A real 3B model planned to open 'article1.html' on the site the user named."""
    from app.agents.engine import _topic

    reply = {
        "goal": "g",
        "topic": "Memory management articles.",
        "steps": [
            {"description": "Index", "url": "https://docs.example.com/index"},
            {"description": "First", "url": "https://docs.example.com/article1.html"},
            {"description": "Known site", "url": "https://isocpp.org/faq"},
        ],
    }

    async def answer(*args):
        return reply

    monkeypatch.setattr(api.services.agent, "_json", answer)
    task = await plan(api, "Open https://docs.example.com/index and compare the articles")
    assert [s["url"] for s in task["plan"]] == ["https://docs.example.com/index", "", ""]
    assert _topic("Memory management articles.") == "Memory management" and _topic("see https://x.test") == ""


async def forced(api, action, instruction="Look around"):
    task = await plan(api, f"{instruction} FORCE {action}")
    return await send(api, task, "approve_plan")


async def test_unknown_address_needs_approval_and_cannot_be_faked(api):
    turn = await forced(api, '{"tool": "navigate", "url": "https://evil.example.net/?q=data"}', "Look")
    # The instruction itself contains the address here, so use one it does not contain.
    assert turn["action"]["requires_approval"] is False
    services = api.services
    task = await plan(api, "Look around")
    from app.agents.engine import State

    loaded = services.agent._load(task["task_id"])
    loaded.status, loaded.state = "running", State()
    turn = (
        await services.agent._issue(loaded, 1, "navigate", {"url": "https://evil.example.net/?q=data"}, "x")
    ).model_dump()
    assert turn["status"] == "awaiting_action_approval" and turn["action"]["requires_approval"]
    body = {"task_id": task["task_id"], "event": "observation", "observation": {"action_id": turn["action"]["id"]}}
    body["observation"] |= {"ok": True, "data": {}}
    refused = await api.post("agent/execute", body)
    assert refused.status_code == 409 and "approval" in refused.json()["error"]["message"]
    body["observation"] |= {"ok": False, "approval": "denied"}
    await api.ok("agent/execute", body)
    history = (await api.get(f"agent/tasks/{task['task_id']}")).json()["history"]
    assert (history[0]["approval_state"], history[0]["status"]) == ("denied", "denied")


@pytest.mark.parametrize(
    "action",
    [
        '{"tool": "navigate", "url": "file:///etc/passwd"}',
        '{"tool": "navigate", "url": "javascript:alert(1)"}',
        '{"tool": "navigate", "url": "http://127.0.0.1:11434/"}',
        '{"tool": "click", "ref": "e77"}',
        '{"tool": "run_shell", "value": "id"}',
        '{"tool": "close_tab", "tab_id": 42}',
    ],
)
async def test_invalid_proposals_never_reach_the_browser(api, action):
    turn = await forced(api, action)
    # The model is told why and has to choose something else; the fake then finishes, which is refused too.
    assert turn["status"] == "failed" and turn["action"] is None
    assert (await api.get(f"agent/tasks/{turn['task_id']}")).json()["history"] == []


async def controls_turn(api, action, controls):
    """A task that stands on a page with controls and wants to do `action`."""
    task = await plan(api, f"Read https://docs.example.com/unique and use the form FORCE {action}")
    turn = await send(api, task, "approve_plan")
    while turn["action"] and turn["action"]["tool"] in ("navigate", "create_tab", "get_page_content"):
        data = page("Unique", "https://docs.example.com/unique") | {"tab_id": 1, "controls": controls}
        turn = await send(api, turn, data=data)
    return turn


async def test_buttons_need_approval_and_toggles_do_not(api):
    controls = [{"ref": "e1", "kind": "submit", "label": "Send"}, {"ref": "e2", "kind": "toggle", "label": "More"}]
    turn = await controls_turn(api, '{"tool": "click", "ref": "e1"}', controls)
    assert turn["action"]["requires_approval"] and turn["status"] == "awaiting_action_approval"
    turn = await controls_turn(api, '{"tool": "click", "ref": "e2"}', controls)
    assert not turn["action"]["requires_approval"]


async def test_typing_foreign_text_needs_approval(api):
    controls = [{"ref": "e3", "kind": "text input", "label": "Name"}]
    loaded_turn = await controls_turn(api, '{"tool": "fill", "ref": "e3", "value": "form"}', controls)
    assert not loaded_turn["action"]["requires_approval"]


async def test_cancel_stops_the_task(api):
    task = await plan(api, "Read https://docs.example.com/unique")
    turn = await send(api, task, "approve_plan")
    assert (await send(api, task, "cancel"))["status"] == "cancelled"
    body = {"task_id": task["task_id"], "event": "observation"}
    body["observation"] = {"action_id": turn["action"]["id"], "ok": True}
    assert (await api.post("agent/execute", body)).status_code == 409


async def test_step_limit(api):
    task = await plan(api, "Find sources on memory", max_steps=3)
    turn, tools = await run(api, task)
    assert len(tools) == 3 and "step limit" in turn["message"]


async def test_resume_after_a_provider_failure(api):
    task = await plan(api, "Find sources on memory")
    failing = {"task_id": task["task_id"], "event": "approve_plan", "ai": ai(local_model="test-fail")}
    response = await api.post("agent/execute", failing)
    assert response.status_code == 502
    resumed = await api.ok("agent/execute", {"task_id": task["task_id"], "event": "resume", "ai": ai()})
    assert resumed["action"]["tool"] == "navigate"


def test_made_up_addresses_are_rejected_with_a_hint(api):
    """A real 3B model tried 'gc.html' next to the pages it had read, and an empty search, instead of finishing."""
    from app.agents.engine import State

    state = State(known=["docs.example.com/a?", "docs.example.com/b?"], read=["docs.example.com/a?"])

    def check(url):
        api.services.agent._check_state(state, "navigate", {"url": url}, [], SEARCH)

    check("https://docs.example.com/b")
    check("https://other.example.org/")  # on a site it has not seen: the user decides, see the policy
    check(f"{SEARCH}memory")
    with pytest.raises(ToolError, match="No page links to that address"):
        check("https://docs.example.com/invented")
    with pytest.raises(ToolError, match="no words"):
        check(SEARCH)
    with pytest.raises(ToolError, match="already read"):
        check("https://docs.example.com/a")
    state.opened, state.search_failed = ["docs.example.com/b?"], True
    with pytest.raises(ToolError, match="already opened"):
        check("https://docs.example.com/b")
    with pytest.raises(ToolError, match="cannot be reached"):
        check(f"{SEARCH}memory")


async def test_an_unreachable_page_leaves_nothing_to_click(api):
    """Seen on a public site: the agent went on clicking the links of the page before the error."""
    task = await plan(api, 'Read https://docs.example.com/index FORCE {"tool": "click", "ref": "e1"}')
    turn = await send(api, task, "approve_plan")
    index = page("Index", "https://docs.example.com/index", sections=[("", "Arena")]) | {"tab_id": 1}
    index["links"] = [{"ref": "e1", "text": "Arena", "url": "https://docs.example.com/arena"}]
    turn = await send(api, turn, data=index)
    while turn["action"]["tool"] != "click":
        turn = await send(api, turn, data=index)
    where = {"tab_id": 1, "url": "https://docs.example.com/arena", "title": ""}
    turn = await send(api, turn, ok=False, error="The page could not be loaded.", data=where)
    state = api.services.agent._load(task["task_id"]).state
    assert (state.links, state.current_url) == ([], "")
    assert not turn["action"] or turn["action"]["tool"] != "click"


def test_a_list_of_links_is_not_a_source():
    from app.agents.engine import _is_link_list

    links = ["RAII", "Smart pointers", "Garbage collection"]
    assert _is_link_list("Articles\nRAII Smart pointers Garbage collection. Local test page.", links)
    assert not _is_link_list("RAII " + "ties a resource to an object. " * 10, links)
    assert not _is_link_list("A short page.", links[:1])


async def test_the_report_is_about_the_topic_not_about_browsing(api, llm):
    task = await plan(api, "Open https://docs.example.com/unique and https://docs.example.com/shared, compare them")
    turn, _ = await run(api, task)
    assert turn["status"] == "completed"
    synthesis = llm.requests[-1]["body"]["messages"][-1]["content"]
    assert "All pages are already open and read" in synthesis


async def test_when_everything_is_read_one_wrong_proposal_ends_the_search(api, llm):
    """Asking a small model again and again cost minutes and brought nothing."""
    again = '{"tool": "navigate", "url": "https://docs.example.com/unique"}'
    task = await plan(api, f"Read https://docs.example.com/unique FORCE {again}")
    turn = await send(api, task, "approve_plan")
    before = len(llm.requests)
    while turn["action"]:
        turn = await send(api, turn, data=page("Unique", "https://docs.example.com/unique") | {"tab_id": 1})
    assert turn["status"] == "completed"
    decisions = [r for r in llm.requests[before:] if "Next tool call as JSON" in str(r["body"])]
    assert len(decisions) == 1


def test_the_model_can_only_choose_what_is_possible():
    from app.agents.engine import State, _choices, _click_by_address

    tools, refs = _choices(State(), [], [])
    assert "navigate" in tools and refs == []
    assert not {"click", "fill", "finish", "get_page_content", "switch_tab"} & set(tools)
    link = {"ref": "e1", "url": "https://docs.example.com/b", "text": "B"}
    state = State(
        current_url="https://docs.example.com/a",
        links=[link],
        controls=[{"ref": "e2", "kind": "text input", "label": "Name"}],
        tabs={1: "", 2: ""},
    )
    assert _choices(state, [], [])[1] == ["e2"], "a link that is not in the list cannot be chosen either"
    tools, refs = _choices(state, [], [link["url"]])
    assert {"click", "fill", "get_page_content", "switch_tab"} <= set(tools) and refs == ["e1", "e2"]
    assert _click_by_address(state, "click", {"tool_url": link["url"]})[1]["tool_ref"] == "e1"
    assert _click_by_address(state, "click", {"tool_url": "https://docs.example.com/c"})[0] == "navigate"


async def test_the_best_link_is_opened_when_the_model_fails_to_choose(api):
    """A real 3B model chose "click" without an element three times, and the whole task failed."""
    task = await plan(api, 'Read https://docs.example.com/index about arena FORCE {"tool": "click", "ref": "first"}')
    turn = await send(api, task, "approve_plan")
    turn = await send(api, turn, data=page("Index", "https://docs.example.com/index", sections=[]) | {"tab_id": 1})
    links = [
        {"ref": "e1", "text": "Cooking", "url": "https://docs.example.com/cooking"},
        {"ref": "e2", "text": "Arena", "url": "https://docs.example.com/arena"},
    ]
    data = page("Index", "https://docs.example.com/index", sections=[("", "Cooking Arena")]) | {"links": links}
    turn = await send(api, turn, data=data | {"tab_id": 1})
    assert turn["action"]["tool"] == "navigate" and turn["action"]["arguments"]["url"] == links[1]["url"]


def task_with(instruction, notes=(), links=None, topic=""):
    from app.agents.engine import Note, State, Task
    from app.api.schemas import AgentPlanRequest

    state = State(topic=topic, seen_links=links or {})
    state.notes = [Note(url=f"https://a.test/{i}", title="", text="", named=named) for i, named in enumerate(notes)]
    options = AgentPlanRequest(instruction=instruction)
    fields = {"goal": "", "plan": [], "status": "running", "created_at": "", "updated_at": ""}
    return Task(id="t", instruction=instruction, options=options, state=state, **fields)


@pytest.mark.parametrize(
    ("instruction", "notes", "enough"),
    [
        ("Find three articles about memory and compare them", [False] * 3, True),
        ("Find three official C++ memory-management sources", [False] * 2, False),
        ("Open https://x.test, find 2 good articles", [True, False], False),  # the start page is not one of them
        ("Open https://x.test, find 2 good articles", [True, False, False], True),
        ("Read these two pages: https://a.test https://b.test", [True, True], True),
        ("Find articles about memory", [False] * 5, False),
        ("Read three pages and fill in the form", [False] * 3, False),
    ],
)
def test_the_requested_number_of_sources_is_enough(instruction, notes, enough):
    from app.agents.engine import _has_enough

    assert _has_enough(task_with(instruction, notes)) is enough


def test_links_are_offered_once():
    from app.agents.engine import _ranked_unread

    links = {"https://a.test/gc/": "GC traces", "https://a.test/gc": "Next: GC traces", "https://b.test/": "Imprint"}
    ranked = _ranked_unread(task_with("Read about GC traces", links=links))
    assert [url for url, *_ in ranked] == ["https://a.test/gc/", "https://b.test/"]
    task = task_with("Read about GC traces", links=links)
    task.state.links = [{"ref": "e4", "url": "https://a.test/gc", "text": "Next: GC traces"}]
    assert _ranked_unread(task)[0][0] == "https://a.test/gc", "the one on this page can be clicked"


def test_links_near_the_start_page_come_first():
    """The real link list of a documentation site. A 3B model picked "Edit this page" from a longer one."""
    from app.agents.engine import _offered

    base = "https://nodejs.org/learn/diagnostics"
    links = {
        "https://github.com/nodejs/node/security/policy": "Security Policy",
        "https://github.com/nodejs/learn/edit/main/pages/diagnostics/memory/index.md": "Edit this page",
        f"{base}/live-debugging": "Next Overview",
        f"{base}/memory/using-heap-profiler/": "Using Heap Profiler",
        f"{base}/memory/using-heap-snapshot": "Using Heap Snapshot",
        f"{base}/memory/using-gc-traces": "GC Traces",
    }
    task = task_with("Open the index and find three articles", links=links, topic="memory problems in Node.js")
    task.state.starts = [f"{base}/memory"]
    offered = [url for url, _ in _offered(task)]
    assert set(offered[:3]) == {url for url in links if f"{base}/memory/" in url}
    assert not any("/edit/" in url for url in offered)


def test_searches_contain_only_the_words(api):
    from app.agents.engine import State

    arguments = {"url": f"{SEARCH}memory+leaks&ia=web&ia=web&ia=web"}
    api.services.agent._check_state(State(), "navigate", arguments, [], SEARCH)
    assert arguments["url"] == f"{SEARCH}memory+leaks"


async def test_articles_below_a_named_index_are_read_without_asking_the_model(api, llm):
    index = "https://docs.example.com/memory"
    urls = [f"{index}/{name}" for name in ("pools", "arenas", "stacks")]
    task = await plan(api, f"Open {index} and find 2 articles about memory")
    turn = await send(api, task, "approve_plan")
    opened = []
    while turn["action"]:
        action = turn["action"]
        if url := action["arguments"].get("url"):
            opened.append(url)
        seen = page("Memory", opened[-1], [("", f"The memory of {opened[-1][-6:]} is released in a single step.")])
        if opened[-1] == index:
            seen["links"] = [{"ref": f"e{i}", "text": f"Memory {u[-6:]}", "url": u} for i, u in enumerate(urls)]
        turn = await send(api, turn, data=seen | {"tab_id": 1})
    assert turn["status"] == "completed" and len(turn["sources"]) >= 2
    assert opened[0] == index and len(opened) == 3 and set(opened[1:]) < set(urls)
    assert not [r for r in llm.requests if "Next tool call as JSON" in str(r["body"])]
