"""Narrates lob_bench and lob_replay result files in plain language (T33): measured numbers only.

    python3 research/narrate.py <result.json> [...]

A fixed template, no model. A value enters the text only through a {field} placeholder, which prints
it as the file holds it, followed by the field's name, under a heading that names the file. So no
ratio, average or other computed number appears: no field holds one.
"""
from __future__ import annotations

import argparse
import json
import re
from pathlib import Path

SCOPE = "Scope: the recorded runs below only. No claim about trading results or about any later run."
PERCENTILES = {"p50": "p50_ns", "p90": "p90_ns", "p99": "p99_ns", "p99.9": "p99_9_ns", "max": "max_ns"}


def fill(template: str, data: dict) -> str:
    """Replaces each {path.to.field} with the field's value and its citation."""
    def cite(m: re.Match) -> str:
        value = data
        for key in m[1].split("."):
            value = value[int(key)] if isinstance(value, list) else value[key]
        return f"{value} (`{m[1]}`)"
    return re.sub(r"\{([\w.]+)\}", cite, template)


def latency(data: dict, name: str, title: str) -> str:
    def f(key: str) -> str:
        return "{" + name + "." + key + "}"
    p99 = [rep["p99_ns"] for rep in data[name]["per_rep"]]
    text = (f"{title}. What the clock covers: {f('definition')}. Over {f('samples')} samples, in ns: "
            + ", ".join(f"{label} {f(key)}" for label, key in PERCENTILES.items())
            + f". Throughput: {f('throughput_cmds_per_s')} commands/s.")
    if len(p99) > 1:
        low, high = p99.index(min(p99)), p99.index(max(p99))
        text += (f" Between repetitions, the lowest p99 is {f(f'per_rep.{low}.p99_ns')} ns"
                 f" and the highest is {f(f'per_rep.{high}.p99_ns')} ns.")
    coarse = [label for label, key in PERCENTILES.items()
              if data[name][key] <= data["method"]["clock_resolution_ns"]]
    if coarse:
        text += f" Do not read {', '.join(coarse)} as a latency: the clock cannot resolve a value this small."
    return text


def benchmark(data: dict) -> str:
    return "\n\n".join([
        "Workload: mix {method.mix}, seed {method.seed}, {method.commands} commands, stream {method.stream_hash}."
        " In percent: new {method.new_pct}, cancel {method.cancel_pct}, amend {method.amend_pct}."
        " Measured repetitions: {method.reps}, after {method.warmup} discarded for warmup."
        " Set rate: {method.rate_cmds_per_s} commands/s, where zero means as fast as the ring accepts.",
        "Machine: {method.cpu}, {method.cores} cores, {method.os}. Pinning: {method.pinning}."
        " Build: {method.compiler}, {method.build_type}, flags {method.flags}, git {method.git_sha}."
        " Clock resolution: {method.clock_resolution_ns} ns.",
        "Each repetition gave {counts.events} events, {counts.trades} trades and {counts.rejects} rejects.",
        latency(data, "core", "Core latency"),
        latency(data, "end_to_end", "End-to-end latency, measured apart from core latency"),
    ])


def replay(data: dict) -> str:
    verdict = {
        True: "The replay matches the live hash: replay {replay_hash}, live {live_hash}.",
        False: "The replay DIVERGED: replay hash {replay_hash}, live hash {live_hash}.",
        None: "The replay hash is {replay_hash}. No live hash was given, so this report does not show a match.",
    }[data["match"]]
    start = ("The replay re-ran every record." if data["snapshot"] is None else
             "The replay started from a snapshot of the first {start_record} records and re-ran the rest.")
    return "\n\n".join([
        verdict,
        "The log holds {records} records, from sequence {first_sequence} to {last_sequence}, with {trades} trades. "
        + start,
        "The replay took {duration_us} microseconds. That is a single timing, not a benchmark. Build: git {git_sha}.",
    ])


def narrate(paths: list[Path]) -> str:
    if len({p.name for p in paths}) < len(paths):
        raise ValueError("two result files have the same name, so a heading would not name one file")
    parts = ["# Analysis of measured runs", SCOPE]
    for path in paths:
        data = json.loads(path.read_text())
        if data.get("schema") == "lob-bench/1":
            template = benchmark(data)
        elif "replay_hash" in data:
            template = replay(data)
        else:
            raise ValueError(f"{path.name} is neither a lob-bench/1 result nor a lob_replay report")
        parts += [f"## `{path.name}`", fill(template, data)]
    return "\n\n".join(parts) + "\n"


if __name__ == "__main__":
    p = argparse.ArgumentParser(description="Narrate lob_bench and lob_replay result files as Markdown on stdout.")
    p.add_argument("results", nargs="+", type=Path)
    print(narrate(p.parse_args().results), end="")
