"""T33: each number in the narration traces to a field of its result file; no alpha or prediction claim.

SYNTHETIC FIXTURES: every value here is made up to exercise the template. None of it is a
measurement, so never quote it as a result.
"""
import json
import re

import pytest

import narrate

NAMES = ("p50_ns", "p90_ns", "p99_ns", "p99_9_ns", "max_ns", "throughput_cmds_per_s")


def section(base, reps=(200, 100, 300)):
    """SYNTHETIC. No two values are equal, so a value cited to the wrong field fails the trace."""
    return {"definition": f"SYNTHETIC clock {base}, not a measurement", "samples": base + 50,
            **{n: base + i for i, n in enumerate(NAMES)},
            "per_rep": [{n: base + r + i for i, n in enumerate(NAMES)} for r in reps]}


BENCH = {
    "schema": "lob-bench/1",
    "method": {"mix": "SYNTHETIC-mix", "seed": 11, "commands": 12, "warmup": 13, "reps": 14, "rate_cmds_per_s": 0,
               "new_pct": 15, "cancel_pct": 16, "amend_pct": 17, "stream_hash": "0x00000000000000ab",
               "clock_resolution_ns": 1001, "cpu": "SYNTHETIC CPU 9", "cores": 18, "os": "SYNTHETIC OS 24.5.0",
               "compiler": "SYNTHETIC cc 21.0", "build_type": "Release", "flags": "-O3", "git_sha": "synthetic0",
               "log_dir": "/synthetic-folder", "pinning": "none: SYNTHETIC"},
    "counts": {"commands": 12, "events": 19, "trades": 20, "rejects": 21, "reports": 22},
    "core": section(1000),
    "end_to_end": section(5000),
}
REPLAY = {"log": "/synthetic-folder/book.log", "snapshot": None, "start_record": 0, "records": 31,
          "first_sequence": 32, "last_sequence": 33, "trades": 34, "replay_hash": "00000000000000cd",
          "live_hash": "00000000000000cd", "match": True, "duration_us": 35, "git_sha": "synthetic1"}
RESULTS = {  # one file per branch of the template
    "synthetic-seed1.json": BENCH,
    "synthetic-one-rep.json": BENCH | {"core": section(1000, reps=(0,))},
    "synthetic-match.json": REPLAY,
    "synthetic-mismatch.json": REPLAY | {"live_hash": "00000000000000ef", "match": False},
    "synthetic-no-live-hash.json": REPLAY | {"live_hash": None, "match": None},
    "synthetic-snapshot.json": REPLAY | {"snapshot": "/synthetic-folder/book.snap", "start_record": 36},
}


@pytest.fixture
def write(tmp_path):
    def _write(name, data):
        path = tmp_path / name
        path.write_text(json.dumps(data))
        return path
    return _write


@pytest.fixture
def files(write):
    return {name: write(name, data) for name, data in RESULTS.items()}


def uncited(text, files):
    """The narration without its cited values, its file headings and the percentile names (p50, p99.9).

    Independent of narrate.py: it reads each file again, and each value must stand right before the
    name of the field that holds it. A digit left in the result therefore has no source.
    """
    rest, *sections = re.split(r"^## `(.+)`$", text, flags=re.M)
    assert sections[::2] == list(files)
    for name, body in zip(sections[::2], sections[1::2]):
        data = json.loads(files[name].read_text())
        while cite := re.search(r" \(`([\w.]+)`\)", body):
            value = data
            for key in cite[1].split("."):
                value = value[int(key)] if isinstance(value, list) else value[key]
            before = body[:cite.start()]
            assert before.endswith(str(value)), f"{name}: {before[-30:]!r} is not {cite[1]} = {value!r}"
            body = before.removesuffix(str(value)) + body[cite.end():]
        rest += body
    return re.sub(r"\bp(50|90|99\.9|99)\b", "", rest)


def test_every_number_traces_to_its_cited_field(files):
    text = narrate.narrate(list(files.values()))
    assert "1000 (`core.p50_ns`)" in text and "31 (`records`)" in text  # not vacuous
    assert re.findall(r"\S*\d\S*", uncited(text, files)) == []


def test_the_trace_check_catches_a_wrong_and_an_uncited_number(files):
    text = narrate.narrate(list(files.values()))
    with pytest.raises(AssertionError, match="core.p50_ns"):
        uncited(text.replace("1000 (`core.p50_ns`)", "999 (`core.p50_ns`)"), files)
    assert re.search(r"\d", uncited(text.replace("1000 (`core.p50_ns`)", "21000 (`core.p50_ns`)"), files))
    assert re.search(r"\d", uncited(text + "Core is 3 times as fast.", files))


def test_no_alpha_or_prediction_claim(files):
    text = narrate.narrate(list(files.values()))
    assert narrate.SCOPE in text
    prose = uncited(text, files).replace(narrate.SCOPE, "")
    claims = r"\b(alpha|predict\w*|forecast\w*|expect\w*|profit\w*|p&l|pnl|returns?|signals?|outperform\w*" \
             r"|strateg\w*|will|would|likely|future)\b"
    assert re.findall(claims, prose, flags=re.I) == []


def test_spread_cites_the_lowest_and_highest_repetition(files):
    spread = "lowest p99 is 1102 (`core.per_rep.1.p99_ns`) ns and the highest is 1302 (`core.per_rep.2.p99_ns`) ns"
    assert spread in narrate.narrate([files["synthetic-seed1.json"]])
    assert "`core.per_rep" not in narrate.narrate([files["synthetic-one-rep.json"]])  # one run has no spread


def test_percentiles_at_or_below_the_clock_resolution_are_flagged(files):
    text = narrate.narrate([files["synthetic-seed1.json"]])  # core p50 1000, p90 1001; the clock steps 1001
    assert text.count("Do not read") == 1
    assert "Do not read p50, p90 as a latency" in text


@pytest.mark.parametrize("name, says", [("match", "matches the live hash"), ("mismatch", "DIVERGED"),
                                        ("no-live-hash", "does not show a match")])
def test_replay_verdict_is_the_one_in_the_report(files, name, says):
    text = narrate.narrate([files[f"synthetic-{name}.json"]])
    verdicts = ("matches the live hash", "DIVERGED", "does not show a match")
    assert [v for v in verdicts if v in text] == [says]


def test_local_paths_in_a_result_are_not_narrated(files):
    assert "synthetic-folder" not in narrate.narrate(list(files.values()))


def test_an_unknown_file_or_a_repeated_name_is_refused(files, write, tmp_path):
    with pytest.raises(ValueError, match="other.json"):
        narrate.narrate([write("other.json", BENCH | {"schema": "lob-bench/2"})])
    with pytest.raises(ValueError, match="same name"):  # a heading must name one file
        narrate.narrate([files["synthetic-match.json"], tmp_path / "sub" / "synthetic-match.json"])
