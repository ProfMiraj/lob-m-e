"""T24: the data of the /benchmarks page is a copy of the committed results and of their report."""
import json
from collections import Counter

import benchmark_summary as bs

COMMITTED = bs.FOLDER / "summary.json"
LEFT_OUT = {("method", "log_dir"), ("core", "per_rep"), ("end_to_end", "per_rep")}


def test_the_committed_summary_is_the_output_of_the_script():
    assert COMMITTED.read_text() == bs.render(), "run: python3 research/benchmark_summary.py"


def test_each_run_is_its_result_file_without_the_fields_left_out():
    runs = json.loads(COMMITTED.read_text())["runs"]
    assert [r["file"] for r in runs] == sorted(p.name for p in bs.FOLDER.glob("2026-12-24-ab-*.json"))
    for run in runs:
        raw = json.loads((bs.FOLDER / run.pop("file")).read_text())
        for section, field in LEFT_OUT:
            del raw[section][field]
        assert run == raw


def test_each_mix_has_four_runs_of_each_book():
    runs = json.loads(COMMITTED.read_text())["runs"]
    assert Counter((r["method"]["mix"], r["method"]["book"]) for r in runs) == {
        (mix, book): 4 for mix in ("balanced", "aggressive", "cancel-heavy")
        for book in ("Book A MapBook", "Book B ArrayBook")}


def test_the_conclusion_the_rule_and_the_limits_are_the_words_of_the_report():
    summary = json.loads(COMMITTED.read_text())["report"]
    intro, *sections = summary["text"].split("\n## ")
    report = (bs.FOLDER / summary["file"]).read_text()
    assert report.startswith(intro) and "no gain shows in any mix" in intro
    assert [s.splitlines()[0] for s in sections] == list(bs.SECTIONS)
    for section in sections:
        assert f"\n## {section}\n## " in report


def test_the_reader_learns_the_state_of_the_machine_and_which_engine_was_measured():
    text = json.loads(COMMITTED.read_text())["report"]["text"]
    assert "\n## Machine state\n" in text and "This Mac was not idle." in text
    assert "- **Engine**: the end-to-end path ran the engine of that commit, from before crash recovery" in text


def test_no_folder_of_the_benchmark_machine_is_published():
    text = COMMITTED.read_text()
    assert "log_dir" not in text and "/private/" not in text
