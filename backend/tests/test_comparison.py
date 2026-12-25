import json

import pytest

from app.orchestration import prompts
from app.orchestration.assistant import attribute_notes
from app.orchestration.comparison import (
    aspects_schema,
    column_schema,
    parse_object,
    read_aspects,
    read_column,
    render_comparison,
    summary_schema,
)
from app.orchestration.context import Source

SOURCES = [
    Source(1, "RAII | scopes", "", "Memory is freed when the scope ends. Release is immediate and predictable."),
    Source(3, "Garbage collection", "", "Memory is freed later. The program may pause while spare memory is used."),
]

NOTES = {1: "- It costs nothing at run time.", 3: "- Collection costs pauses."}


def reply(**changes):
    value = {
        "aspects": [{"aspect": "Cost", "source_1": "No cost at run time [3].", "source_3": "Not stated."}],
        "common": [{"text": "Memory is freed.", "sources": [3, 1, 1]}, {"text": "Only one.", "sources": [1]}],
        "differences": [{"text": "Release is predictable.", "sources": [1, 9]}, {"text": "Invented.", "sources": [9]}],
        "final": "Interpretation: use RAII.",
    }
    return {**value, **changes}


def test_cells_are_cited_by_position_not_by_the_model():
    lines = render_comparison(reply(), SOURCES, NOTES).split("\n")
    assert lines[1] == "| Aspect | [1] RAII / scopes | [3] Garbage collection |"
    assert lines[2] == "|---|---|---|"
    assert lines[3] == "| Cost | No cost at run time. [1] | not stated |"


def test_points_without_enough_known_sources_are_dropped():
    text = render_comparison(reply(), SOURCES, NOTES)
    assert "- Memory is freed. [1][3]" in text and "Only one" not in text
    assert "- Release is predictable. [1]" in text and "Invented" not in text and "[9]" not in text
    assert text.endswith("Interpretation: use RAII.")


def test_cells_the_source_does_not_support_are_taken_out():
    rows = [{"aspect": "Cost", "source_1": "No cost at run time.", "source_3": "Quantum teleportation is slow."}]
    assert "| Cost | No cost at run time. [1] | — |" in render_comparison(reply(aspects=rows), SOURCES, NOTES)


def test_a_source_in_another_language_is_checked_against_its_notes():
    german = [Source(1, "Speicher", "", "Der Destruktor gibt den Speicher frei."), SOURCES[1]]
    rows = [{"aspect": "Release", "source_1": "The destructor frees the memory.", "source_3": "Later."}]
    notes = {1: "- The destructor frees memory at once."}
    assert "| The destructor frees the memory. [1] |" in render_comparison(reply(aspects=rows), german, notes)


@pytest.mark.parametrize("data", [{}, {"aspects": 5}, {"aspects": [{"aspect": "x"}]}, {"aspects": [None, 3]}])
def test_unusable_data_gives_nothing(data):
    assert render_comparison(data, SOURCES, NOTES) == ""


@pytest.mark.parametrize("broken", ["", "no json", "{", "[1]", "{]"])
def test_unusable_replies_give_nothing(broken):
    assert parse_object(broken) == {} and read_aspects(broken) == []


def test_aspects_are_cleaned():
    text = '{"aspects": ["Cost", "cost", "", 7, "A|B", "Use", "Risk", "Speed", "Size"]}'
    assert read_aspects(text) == ["cost", "A/B", "Use", "Risk", "Speed"]


def test_text_cannot_break_out_of_the_table():
    rows = [{"aspect": "A|B\n## Title", "source_1": "memory\n\n# scope | ends", "source_3": ["no"]}]
    text = render_comparison(reply(aspects=rows), SOURCES, NOTES)
    assert "| A/B ## Title | memory # scope / ends [1] | not stated |" in text


def test_an_agreement_only_one_source_supports_is_dropped():
    """A real 3B model wrote exactly this kind of 'agreement' and named all sources."""
    claimed = [{"text": "The program may pause and needs spare memory.", "sources": [1, 3]}]
    text = render_comparison(reply(common=claimed, differences=claimed), SOURCES, NOTES)
    assert "## Agreements" not in text
    assert "- The program may pause and needs spare memory. [3]" in text


def test_a_sentence_about_a_source_keeps_its_marker():
    """Removing every marker left "Source discusses the scope, while source ..."."""
    text = "Source [1] frees memory when the scope ends, while source_3 frees memory later. [1][3]"
    result = render_comparison(reply(differences=[{"text": text, "sources": [1, 3]}]), SOURCES, NOTES)
    assert "- Source [1] frees memory when the scope ends, while [3] frees memory later.\n" in result + "\n"
    conclusion = "Source [1] is predictable. Source [7] is wrong. Both [1, 3] free memory."
    result = render_comparison(reply(final=conclusion), SOURCES, NOTES)
    assert result.endswith("Interpretation: Source [1] is predictable. Both [1][3] free memory.")


def test_repeated_notes_are_dropped():
    notes = (
        "- The source states that the collector needs spare memory to run efficiently.\n"
        "- The source mentions that the collector needs spare memory to run efficiently.\n"
        "- The collector may pause the program."
    )
    assert attribute_notes(notes, 2).count("[2]") == 2


def test_remarks_about_missing_text_are_not_findings():
    remark = "The article does not provide specific details about other articles. [3]"
    rows = [
        {"aspect": "Cost", "source_1": "No cost", "source_3": remark},
        {"aspect": "Other", "source_1": remark, "source_3": ""},
    ]
    text = render_comparison(reply(aspects=rows), SOURCES, NOTES)
    assert "| Cost | No cost [1] | not stated |" in text and "| Other |" not in text
    assert attribute_notes(f"- It pauses. [1]\n- {remark}\n- RAII does not provide a collector.", 3) == (
        "- It pauses. [3]\n- RAII does not provide a collector. [3]"
    )


def test_knowledge_from_training_is_not_cited_as_the_page():
    """Seen with a 3B model: general statements about V8, cited to a page about reporting security problems."""
    source = "Report a security problem to the team by email. You will get an answer in five days. It is not public."
    invented = "- The V8 engine uses a generational collector and it can cause latency spikes in the heap."
    true = "- A security problem is reported to the team by email, and you get an answer in five days."
    assert attribute_notes(f"{invented}\n{true}", 1, source) == f"{true} [1]"
    german = "- Ein Sicherheitsproblem wird dem Team per E-Mail gemeldet, die Antwort kommt in fünf Tagen."
    assert attribute_notes(german, 1, source) == f"{german} [1]", "a translation cannot be checked by its words"
    missing = "- The provided source material does not contain any specific information about Node.js."
    assert attribute_notes(missing, 1) == ""


def test_a_reply_that_was_cut_off_still_gives_the_complete_items():
    full = json.dumps({"common": [{"text": f'Fact {i} "x" {{', "sources": [1]} for i in range(3)], "final": "End."})
    assert [c["text"][:6] for c in parse_object(full[: full.index("Fact 2") + 4])["common"]] == ["Fact 0", "Fact 1"]
    assert parse_object(f"Here it is: {full} Done.")["final"] == "End."


def test_no_reply_can_reach_the_output_limit():
    """Four sources did not fit into the output of a real model, and the whole comparison was lost."""

    def longest(part):
        if part["type"] == "object":
            return {k: longest(v) for k, v in part["properties"].items()}
        if part["type"] == "array":
            return [longest(part["items"])] * part["maxItems"]
        return "word " * (part["maxLength"] // 5) if part["type"] == "string" else 1

    for schema in (aspects_schema(), column_schema(["x"] * 5), summary_schema(list(range(1, 9)))):
        assert len(json.dumps(longest(schema))) / 4 < 1024


def test_a_column_is_cleaned_of_labels_and_repetition():
    column = {
        "aspect_1": "Cost of Memory: It needs spare memory.",
        "aspect_2": "Pauses",
        "aspect_3": "it needs spare memory.",
        "aspect_4": "Note: this uses std::move.",
    }
    cells = read_column(column, ["Cost", "Pauses", "Limits", "Use", "Missing"])
    assert cells == ["It needs spare memory.", "", "", "Note: this uses std::move.", ""]
    rows = [{"aspect": "Cost", "source_1": "No cost.", "source_3": "No specific note provided for Cost."}]
    assert "| No cost. [1] | not stated |" in render_comparison({"aspects": rows}, SOURCES, NOTES)


def test_the_conclusion_keeps_only_what_the_named_sources_say():
    final = (
        "Choose by ownership. [1] and [3] both say that the program may pause while spare memory is used. "
        "[3] says that the program may pause. This last sentence was cut o"
    )
    text = render_comparison(reply(final=final), SOURCES, NOTES)
    assert text.endswith("Interpretation: Choose by ownership. [3] says that the program may pause.")


def test_the_topic_is_taken_out_of_the_question():
    assert prompts.topic_of(prompts.report_question("Open x and save", "memory problems")) == "memory problems"
    assert prompts.topic_of("Which one is faster?") == "Which one is faster?"
