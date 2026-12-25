"""Fail if the Compose resource caps exceed the Oracle Always Free budget, or if a log has no size limit.

Usage: docker compose --profile kafka config --format json | python3 check_caps.py
Every service must set deploy.resources.limits cpus and memory; an uncapped
service counts as over budget. Every service must also set logging: { driver: local }.
"""
import json
import re
import sys

BUDGET_CPUS = 2.0
BUDGET_BYTES = 12 * 1024**3  # 12 GiB
UNITS = {"": 1, "b": 1, "k": 1024, "m": 1024**2, "g": 1024**3}


def to_bytes(value):
    # docker compose config gives bytes; the raw "2G" form is accepted too.
    m = re.fullmatch(r"(\d+(?:\.\d+)?)\s*([kmg]?)b?", str(value).strip().lower())
    if not m:
        raise ValueError(f"unreadable memory limit {value!r}")
    return int(float(m.group(1)) * UNITS[m.group(2)])


def main():
    services = json.load(sys.stdin)["services"]
    cpus = mem = 0.0
    ok = True
    for name in sorted(services):
        # Docker's default driver keeps a log without an end, so strangers could fill the disk. `local` keeps at most
        # 100 MB of each container. An option could raise that, so there must be none.
        if services[name].get("logging") != {"driver": "local"}:
            print(f"{name:10} LOG WITHOUT A LIMIT: needs logging: {{ driver: local }} and no options")
            ok = False
        resources = (services[name].get("deploy") or {}).get("resources") or {}
        limits = resources.get("limits") or {}
        if "cpus" not in limits or "memory" not in limits:
            print(f"{name:10} UNCAPPED: needs deploy.resources.limits cpus and memory")
            ok = False
            continue
        c, b = float(limits["cpus"]), to_bytes(limits["memory"])
        cpus += c
        mem += b
        print(f"{name:10} cpus {c:5.2f}  memory {b / 1024**2:7.0f} MiB")
    over = cpus > BUDGET_CPUS + 1e-9 or mem > BUDGET_BYTES
    print(f"{'total':10} cpus {cpus:5.2f}  memory {mem / 1024**2:7.0f} MiB"
          f"  (budget {BUDGET_CPUS:.2f} OCPU / {BUDGET_BYTES / 1024**2:.0f} MiB)")
    print("FAIL: over budget, uncapped, or a log without a limit" if over or not ok else "OK: within budget")
    return 1 if over or not ok else 0


if __name__ == "__main__":
    sys.exit(main())
