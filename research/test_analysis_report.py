"""T33: the committed analysis report comes from its sources, each number traces to a field, no claim."""
import json
import re
from pathlib import Path

import analysis_report as ar
import narrate
from test_narrate import CLAIMS, uncited

TEXT = ar.REPORT.read_text()
_, *parts = re.split(r"^## `(.+)`$", TEXT, flags=re.M)
SECTIONS = dict(zip(parts[::2], parts[1::2]))
FILES = {name: ar.FOLDER / name for name in SECTIONS}
BENCH = {name: body for name, body in SECTIONS.items() if "replay" not in name}


def prose():
    """The report without its cited values and its links. Each link must lead to a file."""
    assert [t for t in re.findall(r"\]\((.+?)\)", TEXT) if not (ar.FOLDER / t).is_file()] == []
    return uncited(re.sub(r"\]\(.+?\)", "]", TEXT), FILES)


def test_the_committed_report_is_the_output_of_the_script():
    assert TEXT == ar.render(), "run: python3 research/analysis_report.py"


def test_the_report_covers_every_run_of_t19_and_t21_and_a_replay():
    assert set(BENCH) == {p.name for p in ar.FOLDER.glob("2026-12-24-*.json")}
    assert len(BENCH) == 9 + 24 and len(SECTIONS) == len(BENCH) + 1


def test_every_number_in_the_report_traces_to_its_cited_field():
    assert re.findall(r"\S*\d\S*", prose()) == []


def test_the_report_makes_no_alpha_or_prediction_claim_and_does_not_judge_the_books():
    assert narrate.SCOPE in TEXT
    words = prose().replace(narrate.SCOPE, "")
    assert re.findall(CLAIMS, words, flags=re.I) == []
    assert re.findall(r"\b(faster|slower|better|worse|quicker)\b", words, flags=re.I) == []


def test_each_benchmark_section_has_its_limits_and_a_link_to_its_published_report():
    for name, body in BENCH.items():
        published = "book-a-vs-book-b" if "-ab-" in name else "book-a-baseline"
        assert "not idle" in body and f"](2026-12-24-{published}.md)" in body, name


def test_the_replay_matches_and_no_folder_of_the_machine_is_published():
    (name,) = SECTIONS.keys() - BENCH.keys()
    replay = json.loads(FILES[name].read_text())
    assert replay["match"] is True and "matches the live hash" in SECTIONS[name]
    assert not Path(replay["log"]).is_absolute()
    assert [n for n in BENCH if json.loads(FILES[n].read_text())["method"]["log_dir"] in TEXT] == []
