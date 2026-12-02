#!/usr/bin/env python3
"""Aggregate the Mac mini M4 MemKit vs ETL CSVs.

The aggregation rules are fixed in README.md. This script implements those
rules and writes results.csv, results.json, and RESULTS.md beside itself.
Blank numeric cells stay missing. A speedup is never invented for a row whose
correctness is not pass.
"""

from __future__ import annotations

import csv
import json
import math
import re
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE / "out"
PUBLISHED = ["O2.csv", "O3.csv", "Os.csv", "O2-lto.csv"]
CONTAINERS = ["vector", "queue", "ring", "hashmap", "stack"]
TIE_REL = 0.03
TIE_LO = 1.0 - TIE_REL
TIE_HI = 1.0 / (1.0 - TIE_REL)


def num(text: str | None) -> float | None:
    if text is None:
        return None
    text = text.strip()
    if text == "":
        return None
    try:
        value = float(text)
    except ValueError:
        return None
    if math.isnan(value) or math.isinf(value):
        return None
    return value


def geomean(values: list[float]) -> float | None:
    good = [v for v in values if v > 0.0]
    if not good:
        return None
    return math.exp(sum(math.log(v) for v in good) / len(good))


def load_csv(path: Path) -> list[dict[str, str]]:
    with path.open(newline="") as handle:
        return list(csv.DictReader(handle))


def is_headline_shape(row: dict[str, str]) -> bool:
    return (
        row.get("scenario") == "primary"
        and row.get("cap_mode") == "runtime"
        and row.get("layout") == "embedded"
        and row.get("correctness") == "pass"
        and row.get("opt") == "O2"
        and row.get("lto") == "0"
    )


def speedup_of(row: dict[str, str]) -> float | None:
    if row.get("correctness") != "pass":
        return None
    return num(row.get("speedup"))


def workload_tie(row: dict[str, str]) -> bool:
    mk = num(row.get("mk_median_ns"))
    etl = num(row.get("etl_median_ns"))
    if mk is None or etl is None or mk < 0.0 or etl < 0.0:
        return False
    peak = max(mk, etl)
    if peak > 0.0 and abs(mk - etl) / peak < TIE_REL:
        return True
    mk_p25 = num(row.get("mk_p25_ns"))
    mk_p75 = num(row.get("mk_p75_ns"))
    etl_p25 = num(row.get("etl_p25_ns"))
    etl_p75 = num(row.get("etl_p75_ns"))
    if None in (mk_p25, mk_p75, etl_p25, etl_p75):
        return False
    return (etl_p25 <= mk <= etl_p75) and (mk_p25 <= etl <= mk_p75)


def ratio_band(speedup: float) -> str:
    if speedup > TIE_HI:
        return "memkit"
    if speedup < TIE_LO:
        return "etl"
    return "tie"


def fmt(value: float | None, digits: int = 3) -> str:
    if value is None:
        return "—"
    return f"{value:.{digits}f}"


def container_tree(rows: list[dict[str, str]], require_measured: bool) -> dict:
    grouped: dict[tuple[str, str], list[float]] = defaultdict(list)
    counts: dict[tuple[str, str], int] = defaultdict(int)
    for row in rows:
        if require_measured and row.get("loop_limited") == "1":
            continue
        speedup = speedup_of(row)
        if speedup is None or speedup <= 0.0:
            continue
        key = (row["container"], row["operation"])
        grouped[key].append(speedup)
        counts[key] += 1
    operations: dict[str, dict] = defaultdict(dict)
    for (container, operation), values in grouped.items():
        operations[container][operation] = {
            "speedup": geomean(values),
            "workloads": counts[(container, operation)],
        }
    containers = {}
    for name in CONTAINERS:
        ops = operations.get(name, {})
        op_speedups = [item["speedup"] for item in ops.values() if item["speedup"]]
        containers[name] = {
            "speedup": geomean(op_speedups),
            "operations": ops,
        }
    platform = geomean([item["speedup"] for item in containers.values() if item["speedup"]])
    return {"platform_speedup": platform, "containers": containers}


def classify_workloads(rows: list[dict[str, str]]) -> dict[str, int]:
    counts = {"memkit": 0, "etl": 0, "tie": 0, "unmeasured": 0}
    for row in rows:
        if row.get("loop_limited") == "1" or speedup_of(row) is None:
            counts["unmeasured"] += 1
            continue
        if workload_tie(row):
            counts["tie"] += 1
        elif speedup_of(row) > 1.0:
            counts["memkit"] += 1
        else:
            counts["etl"] += 1
    return counts


def classify_operations(tree: dict) -> dict[str, int]:
    counts = {"memkit": 0, "etl": 0, "tie": 0}
    for container in tree["containers"].values():
        for item in container["operations"].values():
            speedup = item["speedup"]
            if speedup is None:
                continue
            counts[ratio_band(speedup)] += 1
    return counts


def pack(row: dict[str, str]) -> dict:
    return {
        "container": row["container"],
        "operation": row["operation"],
        "element": row["element"],
        "capacity": int(float(row["capacity"])) if row.get("capacity") else None,
        "mk_median_ns": num(row.get("mk_median_ns")),
        "etl_median_ns": num(row.get("etl_median_ns")),
        "speedup": speedup_of(row),
        "mk_ram": int(float(row["mk_ram"])) if row.get("mk_ram") else None,
        "etl_ram": int(float(row["etl_ram"])) if row.get("etl_ram") else None,
    }


def extremes(rows: list[dict[str, str]], limit: int = 10) -> tuple[list[dict], list[dict]]:
    chosen = []
    for row in rows:
        if row.get("loop_limited") == "1":
            continue
        if speedup_of(row) is None:
            continue
        chosen.append(pack(row))
    chosen.sort(key=lambda item: item["speedup"])
    return list(reversed(chosen[-limit:])), chosen[:limit]


def ram_table(rows: list[dict[str, str]]) -> list[dict]:
    want_caps = {16, 64, 256, 1024}
    want_elements = {"uint32_t", "Pod32", "Pod64", "NonTrivial"}
    seen = {}
    for row in rows:
        if row.get("container") not in CONTAINERS:
            continue
        try:
            capacity = int(float(row["capacity"]))
        except (TypeError, ValueError):
            continue
        element = row.get("element")
        if capacity not in want_caps or element not in want_elements:
            continue
        key = (row["container"], element, capacity)
        if key in seen:
            continue
        seen[key] = {
            "container": row["container"],
            "element": element,
            "capacity": capacity,
            "mk_ram": int(float(row["mk_ram"] or 0)),
            "etl_ram": int(float(row["etl_ram"] or 0)),
            "mk_object": int(float(row["mk_object"] or 0)),
            "etl_object": int(float(row["etl_object"] or 0)),
            "mk_storage": int(float(row["mk_storage"] or 0)),
            "etl_storage": int(float(row["etl_storage"] or 0)),
            "usable": int(float(row["usable"] or 0)),
        }
    order = {(name, element, cap): i for i, (name, element, cap) in enumerate(
        (c, e, n)
        for c in CONTAINERS
        for e in ("uint32_t", "Pod32", "Pod64", "NonTrivial")
        for n in (16, 64, 256, 1024)
    )}
    return [seen[key] for key in sorted(seen, key=lambda item: order.get(item, 10**9))]


def code_size() -> list[dict]:
    path = OUT / "size" / "sizes.txt"
    if not path.exists():
        return []
    text = path.read_text()
    current = None
    sizes: dict[str, int] = {}
    for line in text.splitlines():
        if line.startswith("/") or line.startswith("benchmarks/"):
            current = Path(line.rstrip(":")).name
            continue
        match = re.search(r"Section __text:\s+(\d+)", line)
        if match and current:
            sizes[current] = int(match.group(1))
    empty = sizes.get("empty", 0)
    binary = {"hashmap": "hash"}
    rows = []
    for container in CONTAINERS:
        stem = binary.get(container, container)
        mk = sizes.get(f"{stem}_mk")
        etl = sizes.get(f"{stem}_etl")
        if mk is None or etl is None:
            continue
        rows.append(
            {
                "container": container,
                "mk_text": mk,
                "etl_text": etl,
                "mk_incremental": mk - empty,
                "etl_incremental": etl - empty,
            }
        )
    return rows


def correctness_report(rows: list[dict[str, str]]) -> dict:
    counts: dict[str, int] = defaultdict(int)
    fails = []
    for row in rows:
        counts[row.get("correctness") or ""] += 1
        if row.get("correctness") == "fail":
            fails.append(
                {
                    "container": row.get("container"),
                    "operation": row.get("operation"),
                    "element": row.get("element"),
                    "capacity": row.get("capacity"),
                    "scenario": row.get("scenario"),
                    "notes": row.get("notes") or "",
                }
            )
    return {"counts": dict(counts), "failures": fails}


def scenario_summary(rows: list[dict[str, str]]) -> dict:
    by_scenario: dict[str, list[float]] = defaultdict(list)
    for row in rows:
        if row.get("loop_limited") == "1":
            continue
        speedup = speedup_of(row)
        if speedup is None:
            continue
        by_scenario[row.get("scenario") or ""].append(speedup)
    return {
        name: {"workloads": len(values), "geomean": geomean(values)}
        for name, values in sorted(by_scenario.items())
    }


def opt_summary(all_rows: list[dict[str, str]]) -> list[dict]:
    groups: dict[tuple[str, str], list[dict[str, str]]] = defaultdict(list)
    for row in all_rows:
        if row.get("scenario") != "primary":
            continue
        if row.get("cap_mode") != "runtime" or row.get("layout") != "embedded":
            continue
        if row.get("correctness") != "pass":
            continue
        groups[(row.get("opt") or "", row.get("lto") or "")].append(row)
    out = []
    for (opt, lto), rows in sorted(groups.items()):
        tree = container_tree(rows, require_measured=True)
        inclusive = container_tree(rows, require_measured=False)
        out.append(
            {
                "opt": opt,
                "lto": lto,
                "platform_speedup": tree["platform_speedup"],
                "platform_speedup_inclusive": inclusive["platform_speedup"],
                "containers": {
                    name: item["speedup"] for name, item in tree["containers"].items()
                },
            }
        )
    return out


def md_table(headers: list[str], body: list[list[str]]) -> str:
    lines = [
        "| " + " | ".join(headers) + " |",
        "| " + " | ".join("---" for _ in headers) + " |",
    ]
    for row in body:
        lines.append("| " + " | ".join(row) + " |")
    return "\n".join(lines)


def write_results_md(payload: dict) -> str:
    headline = payload["headline"]
    lines = [
        "# MemKit vs ETL — Mac mini M4 results",
        "",
        "Speedup is ETL median nanoseconds divided by MemKit median nanoseconds. A value above 1 means MemKit is faster. The rules are in `README.md`. This file is generated by `aggregate.py` from the CSV files.",
        "",
        "## Executive summary",
        "",
        f"On the headline filter (primary workloads, runtime MemKit capacity, embedded ETL storage, correctness pass, -O2, LTO off, above the timer floor) the platform speedup is **{fmt(headline['platform_speedup'])}**.",
        f"The same geomean with timer-floor rows included is **{fmt(headline['platform_speedup_inclusive'])}**.",
        "",
        "Each container speedup is the geometric mean of its operation speedups. Each operation speedup is the geometric mean of its workloads. Containers have equal weight, and operations inside a container have equal weight.",
        "",
        md_table(
            ["Container", "Speedup", "MemKit faster ops", "ETL faster ops", "Tied ops"],
            [
                [
                    name,
                    fmt(item["speedup"]),
                    str(sum(1 for op in item["operations"].values() if op["speedup"] and ratio_band(op["speedup"]) == "memkit")),
                    str(sum(1 for op in item["operations"].values() if op["speedup"] and ratio_band(op["speedup"]) == "etl")),
                    str(sum(1 for op in item["operations"].values() if op["speedup"] and ratio_band(op["speedup"]) == "tie")),
                ]
                for name, item in headline["containers"].items()
            ],
        ),
        "",
        f"Operation-level record: MemKit {headline['operation_record']['memkit']}, ETL {headline['operation_record']['etl']}, tied {headline['operation_record']['tie']}. An operation is tied when its geomean speedup is between {TIE_LO:.2f} and {TIE_HI:.3f}.",
        f"Workload-level record, using the median 3% rule or overlapping inner quartiles: MemKit {headline['workload_record']['memkit']}, ETL {headline['workload_record']['etl']}, tied {headline['workload_record']['tie']}, below the timer floor {headline['workload_record']['unmeasured']}.",
        "",
        "## Per operation",
        "",
    ]
    for name, item in headline["containers"].items():
        lines.append(f"### {name}")
        lines.append("")
        lines.append(
            md_table(
                ["Operation", "Speedup", "Workloads", "Call"],
                [
                    [op, fmt(data["speedup"]), str(data["workloads"]), ratio_band(data["speedup"]) if data["speedup"] else "—"]
                    for op, data in item["operations"].items()
                ],
            )
        )
        lines.append("")
    lines.extend(
        [
            "## Largest measured differences",
            "",
            "These are individual headline workloads, not the equal-weight geomean. They show magnitude. They are not a second score.",
            "",
            "### Largest MemKit advantages",
            "",
            md_table(
                ["Container", "Operation", "Element", "N", "MemKit ns", "ETL ns", "Speedup"],
                [
                    [
                        item["container"],
                        item["operation"],
                        item["element"],
                        str(item["capacity"]),
                        fmt(item["mk_median_ns"], 2),
                        fmt(item["etl_median_ns"], 2),
                        fmt(item["speedup"]),
                    ]
                    for item in headline["memkit_advantages"]
                ],
            ),
            "",
            "### Largest MemKit disadvantages",
            "",
            md_table(
                ["Container", "Operation", "Element", "N", "MemKit ns", "ETL ns", "Speedup"],
                [
                    [
                        item["container"],
                        item["operation"],
                        item["element"],
                        str(item["capacity"]),
                        fmt(item["mk_median_ns"], 2),
                        fmt(item["etl_median_ns"], 2),
                        fmt(item["speedup"]),
                    ]
                    for item in headline["memkit_disadvantages"]
                ],
            ),
            "",
            "## Memory",
            "",
            "MemKit RAM is the container object plus its caller-provided element storage. Those two regions are not assumed to be adjacent. Embedded ETL RAM is `sizeof` of the ETL object, which already contains its element buffer. `etl_storage` is the element-buffer portion inside that object, except for `unordered_map`, where the node pool and buckets are not split out and `etl_storage` is 0. A ring's ETL buffer holds N+1 slots so the usable capacity is N.",
            "",
            md_table(
                ["Container", "Element", "N", "MemKit RAM", "ETL RAM", "MemKit object", "MemKit storage", "ETL storage"],
                [
                    [
                        item["container"],
                        item["element"],
                        str(item["capacity"]),
                        str(item["mk_ram"]),
                        str(item["etl_ram"]),
                        str(item["mk_object"]),
                        str(item["mk_storage"]),
                        str(item["etl_storage"]),
                    ]
                    for item in payload["ram"]
                ],
            ),
            "",
            "## Code size",
            "",
            "Separate `-Os` programs, one library and one container each, for `uint32_t` capacity 64. The figure is the Mach-O `__text` section. Incremental bytes subtract the empty program. This is host arm64 text, not an MCU flash image.",
            "",
        ]
    )
    if payload["code_size"]:
        lines.append(
            md_table(
                ["Container", "MemKit text", "ETL text", "MemKit incremental", "ETL incremental"],
                [
                    [
                        item["container"],
                        str(item["mk_text"]),
                        str(item["etl_text"]),
                        str(item["mk_incremental"]),
                        str(item["etl_incremental"]),
                    ]
                    for item in payload["code_size"]
                ],
            )
        )
    else:
        lines.append("Code-size binaries were not present when this report was generated.")
    lines.extend(["", "## Correctness", ""])
    counts = payload["correctness"]["counts"]
    lines.append(
        "O2, LTO off, all scenarios: "
        + ", ".join(f"{key} {value}" for key, value in sorted(counts.items()))
        + "."
    )
    lines.append("")
    lines.append("A failed correctness check removes that workload from every speedup. The groups below are every O2 failure, collapsed by container, operation, and scenario. The full rows remain in `results.csv`.")
    lines.append("")
    if payload["correctness"]["failures"]:
        grouped = {}
        for item in payload["correctness"]["failures"]:
            key = (item["container"], item["operation"], item["scenario"])
            bucket = grouped.setdefault(key, {"n": 0, "note": item["notes"] or ""})
            bucket["n"] += 1
        lines.append(
            md_table(
                ["Container", "Operation", "Scenario", "Rows", "Note"],
                [
                    [
                        key[0] or "",
                        key[1] or "",
                        key[2] or "",
                        str(bucket["n"]),
                        bucket["note"].replace("|", "/")[:220],
                    ]
                    for key, bucket in sorted(grouped.items())
                ],
            )
        )
    else:
        lines.append("No correctness failures in the O2 run.")
    asan_note = payload.get("asan_note")
    if asan_note:
        lines.append("")
        lines.append(asan_note)
    lines.extend(
        [
            "",
            "## Other scenarios",
            "",
            "These geometric means are over workloads inside one scenario. They are not part of the headline platform speedup. Rows below the timer floor are omitted here.",
            "",
            md_table(
                ["Scenario", "Workloads", "Geomean speedup"],
                [
                    [name, str(item["workloads"]), fmt(item["geomean"])]
                    for name, item in payload["scenarios"].items()
                ],
            ),
            "",
            "## Other optimization levels",
            "",
            "Same headline filter, with the optimization level and LTO flag changed. The primary published number remains -O2 without LTO.",
            "",
            md_table(
                ["Opt", "LTO", "Platform", "Inclusive", "vector", "queue", "ring", "hashmap", "stack"],
                [
                    [
                        item["opt"],
                        item["lto"],
                        fmt(item["platform_speedup"]),
                        fmt(item["platform_speedup_inclusive"]),
                        fmt(item["containers"].get("vector")),
                        fmt(item["containers"].get("queue")),
                        fmt(item["containers"].get("ring")),
                        fmt(item["containers"].get("hashmap")),
                        fmt(item["containers"].get("stack")),
                    ]
                    for item in payload["by_opt"]
                ],
            ),
            "",
            "## How to read the timer",
            "",
            "The host clock quantum is about 40 ns. With 30 repetitions, the nearest-rank p99 is the maximum sample. That maximum is a sample extreme, not a worst-case execution-time bound.",
            "",
            "Rows flagged `loop_limited` are faster than three times the measured empty clock-pair cost, or they show a ratio above 20 on a result under 2 ns. Those rows stay in the CSV and in the inclusive geomean. They stay out of the headline geomean.",
            "",
            "The cold sample is one batch after an 8 MiB cache scrub. It is not a per-element cold-cache measurement, because the batch itself is long.",
            "",
            "The M4 changes frequency and can schedule work on performance or efficiency cores. The benchmark asks for interactive QoS. Interrupts are not masked. There is no hardware cycle counter on this host, so the cycle columns are empty.",
            "",
            "STM32F446, ESP32-S3, and ESP32-P4 were not run. No MCU number appears in this report. The port notes are in `ports/README.md`.",
            "",
        ]
    )
    return "\n".join(lines)


def asan_sentence() -> str:
    path = OUT / "asan.log"
    if not path.exists():
        return ""
    text = path.read_text(errors="replace")
    diagnostics = text.count("ERROR:") + text.count("runtime error")
    exit_path = OUT / "asan.exit"
    exit_code = exit_path.read_text().strip() if exit_path.exists() else "unknown"
    if diagnostics == 0:
        return (
            "The separate -O1 ASan/UBSan check printed no AddressSanitizer or UBSan diagnostic. "
            f"The process exit code is {exit_code}. "
            "The lifetime probe runs in this build."
        )
    return (
        f"The separate -O1 ASan/UBSan check printed {diagnostics} sanitizer diagnostic lines. "
        "See out/asan.log. Those diagnostics are not a performance result."
    )


def main() -> int:
    missing = [name for name in PUBLISHED if not (OUT / name).exists()]
    if missing:
        print("missing " + ", ".join(missing))
        return 1
    frames = []
    for name in PUBLISHED:
        frames.extend(load_csv(OUT / name))
    o2 = [row for row in frames if row.get("opt") == "O2" and row.get("lto") == "0"]
    headline_rows = [row for row in o2 if is_headline_shape(row)]
    tree = container_tree(headline_rows, require_measured=True)
    inclusive = container_tree(headline_rows, require_measured=False)
    advantages, disadvantages = extremes(headline_rows)
    env_path = OUT / "environment.txt"
    payload = {
        "environment_file": str(env_path) if env_path.exists() else None,
        "environment_text": env_path.read_text() if env_path.exists() else "",
        "rules": {
            "speedup": "etl_median_ns / mk_median_ns",
            "headline": "scenario=primary, cap_mode=runtime, layout=embedded, correctness=pass, opt=O2, lto=0, loop_limited=0",
            "tie_relative": TIE_REL,
            "tie_ratio_band": [TIE_LO, TIE_HI],
            "weight": "geomean of workloads per operation, geomean of operations per container, geomean of containers",
            "p99": "nearest-rank; with 30 samples p99 equals the max sample and is not a WCET bound",
        },
        "headline": {
            "platform_speedup": tree["platform_speedup"],
            "platform_speedup_inclusive": inclusive["platform_speedup"],
            "containers": tree["containers"],
            "operation_record": classify_operations(tree),
            "workload_record": classify_workloads(headline_rows),
            "memkit_advantages": advantages,
            "memkit_disadvantages": disadvantages,
        },
        "ram": ram_table(headline_rows),
        "code_size": code_size(),
        "correctness": correctness_report(o2),
        "scenarios": scenario_summary(
            [
                row
                for row in o2
                if row.get("scenario") != "primary"
                and row.get("layout") in ("embedded", "external")
            ]
        ),
        "asan_note": asan_sentence(),
        "by_opt": opt_summary(frames),
        "rows": len(frames),
    }
    result_csv = HERE / "results.csv"
    with result_csv.open("w", newline="") as handle:
        if frames:
            writer = csv.DictWriter(handle, fieldnames=list(frames[0].keys()))
            writer.writeheader()
            writer.writerows(frames)
    (HERE / "results.json").write_text(json.dumps(payload, indent=2) + "\n")
    (HERE / "RESULTS.md").write_text(write_results_md(payload))
    print(
        f"rows {len(frames)} headline platform {fmt(tree['platform_speedup'])} "
        f"inclusive {fmt(inclusive['platform_speedup'])}"
    )
    for name, item in tree["containers"].items():
        print(f"  {name:8} {fmt(item['speedup'])}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
