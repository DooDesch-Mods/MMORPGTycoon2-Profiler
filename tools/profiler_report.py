"""Export a stopped native profiler capture to CSV/Markdown, optionally compare one capture."""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import statistics

MAX_INPUT = 1024 * 1024


def load(path: Path) -> dict:
    if path.stat().st_size > MAX_INPUT:
        raise ValueError(f"Capture exceeds {MAX_INPUT} bytes: {path}")
    capture = json.loads(path.read_text(encoding="utf-8"))
    validate(capture)
    return capture


def natural(value, name):
    if type(value) is not int or value < 0:
        raise ValueError(f"{name} must be a nonnegative integer")
    return value


def validate(capture):
    if capture.get("schema") != 1 or capture.get("state") != "stopped":
        raise ValueError("A stopped schema-1 capture is required; active captures are incomplete")
    if not isinstance(capture.get("owner"), dict) or any(type(capture["owner"].get(key)) is not int or capture["owner"][key] <= 0 for key in ("pid", "process_creation_filetime", "game_thread_id")):
        raise ValueError("Capture lacks native owner identity")
    if not isinstance(capture.get("capture_id"), str) or re.fullmatch(r"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}", capture["capture_id"]) is None:
        raise ValueError("Capture lacks capture_id")
    for key in ("started_monotonic_ns", "ended_monotonic_ns", "completed_updates", "events_dropped", "nodes_dropped"):
        natural(capture.get(key), key)
    if capture["ended_monotonic_ns"] < capture["started_monotonic_ns"]:
        raise ValueError("Capture ends before it starts")
    intervals = capture.get("frame_intervals_ns")
    if not isinstance(intervals, list) or len(intervals) > 4096:
        raise ValueError("Invalid bounded frame intervals")
    for value in intervals:
        natural(value, "frame interval")
    nodes = capture.get("nodes")
    if not isinstance(nodes, list) or len(nodes) > 255:
        raise ValueError("Invalid bounded call tree")
    seen = {0}
    children = set()
    for node in nodes:
        if type(node.get("id")) is not int or node["id"] in seen or node.get("parent") not in seen:
            raise ValueError("Node IDs must be unique and parents must precede children")
        if not isinstance(node.get("name"), str) or len(node["name"]) > 768 or any(c in node["name"] for c in "\r\n\0|"):
            raise ValueError("Invalid bounded section name")
        key = (node["parent"], node["name"])
        if key in children:
            raise ValueError("Duplicate named path under one parent")
        children.add(key)
        for key in ("calls", "inclusive_ns", "exclusive_ns", "max_ns", "cpu_ns", "cpu_samples", "cpu_failed", "first_cpu_error"):
            natural(node.get(key), "node " + key)
        if node["exclusive_ns"] > node["inclusive_ns"] or node["cpu_samples"] + node["cpu_failed"] > node["calls"]:
            raise ValueError("Invalid exclusive wall time or CPU sample count")
        seen.add(node["id"])
    native = capture.get("native_trace_events", [])
    if not isinstance(native, list) or len(native) > 2048:
        raise ValueError("Invalid bounded native trace prefix")
    for event in native:
        for key in ("epoch", "sequence", "nanoseconds", "thread", "token", "frame", "section", "kind"):
            natural(event.get(key), "native event " + key)
    events = capture.get("events")
    if not isinstance(events, list) or len(events) > 2048:
        raise ValueError("Invalid bounded raw events")
    for event in events:
        if event.get("node") not in seen - {0}:
            raise ValueError("Raw event refers to an unknown call-tree node")
        for key in ("frame", "start_ns", "wall_ns", "cpu_ns"):
            natural(event.get(key), "event " + key)
        if type(event.get("cpu_valid")) is not bool:
            raise ValueError("Raw event lacks CPU validity")


def percentile(values, pct):
    return sorted(values)[max(0, math.ceil(len(values) * pct) - 1)] if values else None


def rows(capture):
    paths = {0: ""}
    result = []
    frames = capture["completed_updates"]
    for node in capture["nodes"]:
        path = (paths[node["parent"]] + "/" + node["name"]).lstrip("/")
        paths[node["id"]] = path
        result.append({"path": path, **node,
                       "inclusive_ms_per_update": node["inclusive_ns"] / 1e6 / frames if frames else None,
                       "exclusive_ms_per_update": node["exclusive_ns"] / 1e6 / frames if frames else None,
                       "cpu_ms_per_call": node["cpu_ns"] / 1e6 / node["cpu_samples"] if node["cpu_samples"] else None})
    return sorted(result, key=lambda row: row["exclusive_ns"], reverse=True)


def format_value(value):
    return "unavailable" if value is None else f"{value:.3f}"


def counter_rows(capture):
    result = []
    for group in ("parts", "apply_parts"):
        before = capture.get("counter_start", {}).get(group, {})
        after = capture.get("counter_end", {}).get(group, {})
        for name in sorted(set(before) | set(after)):
            first, last = before.get(name, {}), after.get(name, {})
            if not all(type(item.get(key)) is int and item[key] >= 0 for item in (first, last) for key in ("count", "total_ns")):
                raise ValueError(f"Missing integer counter baseline/end: {group}/{name}")
            if any(last[key] < first[key] for key in ("count", "total_ns")):
                raise ValueError(f"Counter decreased during capture: {group}/{name}")
            result.append({"group": group, "name": name, "calls": last["count"] - first["count"],
                           "total_ns": last["total_ns"] - first["total_ns"]})
    return result


def markdown(capture, baseline=None):
    owner = capture["owner"]
    intervals = capture["frame_intervals_ns"]
    mean = statistics.fmean(intervals) / 1e6 if intervals else None
    result = ["# Multiplayer profiler capture", "", f"- Capture: `{capture['capture_id']}`",
              f"- Owner: `{json.dumps(owner, sort_keys=True, ensure_ascii=False)}`",
              f"- Stop: {capture.get('stop_reason', 'unavailable')}; completed updates: {capture['completed_updates']}",
              f"- Interval samples: {len(intervals)}; mean {format_value(mean)} ms; p95 {format_value(percentile(intervals, .95) / 1e6 if intervals else None)} ms; p99 {format_value(percentile(intervals, .99) / 1e6 if intervals else None)} ms",
              f"- Mean update rate: {format_value(1000 / mean if mean else None)} updates/s. This is not rendered FPS.",
              f"- Dropped raw spans: {capture['events_dropped']}; unrepresented call-tree spans: {capture['nodes_dropped']}", "",
              f"- Multiplayer sections: {capture.get('instrumentation', {}).get('multiplayer_sections', 'instrumented sections supplied by capture producer')}", "",
              "## Measured sections", "",
              "Inclusive wall times overlap. Exclusive wall time subtracts immediate instrumented children and still includes uninstrumented calls and profiler overhead. The call tree contains named instrumented paths, not arbitrary sampled native stacks.", "",
              "| Instrumented path | Calls | Inclusive ms/update | Exclusive ms/update | Max call ms | CPU ms/call | CPU samples/failed |",
              "|---|---:|---:|---:|---:|---:|---:|"]
    for row in rows(capture):
        result.append(f"| `{row['path']}` | {row['calls']} | {format_value(row['inclusive_ms_per_update'])} | {format_value(row['exclusive_ms_per_update'])} | {row['max_ns']/1e6:.3f} | {format_value(row['cpu_ms_per_call'])} | {row['cpu_samples']}/{row['cpu_failed']} |")
    result += ["", "When CPU samples exist, they use the current thread's kernel+user time at coarse Update/Take boundaries only. Wall minus CPU does not distinguish Ready, Waiting, preemption or an exact blocking call. CPU rows overlap their children. No CPU result means unavailable, not zero cost.",
               "", "## Existing diagnostic counter deltas", "", "These rows overlap the sections above. Lifetime maxima cannot be subtracted to obtain interval maxima.", "",
               "| Counter | Calls | Wall ms |", "|---|---:|---:|"]
    for row in counter_rows(capture):
        if row["calls"]:
            result.append(f"| `{row['group']}/{row['name']}` | {row['calls']} | {row['total_ns']/1e6:.3f} |")
    if "raw_feed" in capture:
        feed = capture["raw_feed"]
        result += ["", "## Native producer coverage", "", f"Producer drops: {feed.get('producer_dropped', 'unavailable')}; incomplete frames excluded: {feed.get('incomplete_frames_excluded', 'unavailable')}; sequence errors: {feed.get('sequence_errors', 'unavailable')}.", "Only complete, balanced frames contribute section totals/maxima. The bounded native event prefix is retained separately. CPU is unavailable in this raw feed. Frame wall time wraps original native GameUpdate plus subscribed frame pairs; frame begin-to-begin intervals describe update rate."]
    if baseline is not None:
        result += ["", "## Comparison", "", f"Baseline: `{baseline['capture_id']}`. Differences are descriptive; different worlds, clock speeds, game versions or concurrent process load can change the result.", ""]
        previous = {row["path"]: row for row in rows(baseline)}
        current = {row["path"]: row for row in rows(capture)}
        result += ["| Path | Baseline exclusive ms/update | Current exclusive ms/update | Difference ms/update |", "|---|---:|---:|---:|"]
        for path in sorted(set(previous) | set(current)):
            first = previous.get(path, {}).get("exclusive_ms_per_update")
            last = current.get(path, {}).get("exclusive_ms_per_update")
            change = last-first if first is not None and last is not None else None
            result.append(f"| `{path}` | {format_value(first)} | {format_value(last)} | {format_value(change)} |")
    return "\n".join(result) + "\n"


def export(capture, directory: Path, baseline=None):
    validate(capture)
    if baseline is not None:
        validate(baseline)
    report = markdown(capture, baseline)
    sections = rows(capture)
    counters = counter_rows(capture)
    encoded = json.dumps(capture, ensure_ascii=False, separators=(",", ":"))+"\n"
    if len(encoded.encode("utf-8")) > MAX_INPUT:
        raise ValueError("Capture exceeds the 1 MiB export budget")
    directory.mkdir(parents=True, exist_ok=False)
    raw = directory / "capture.json"
    raw.write_text(encoded, encoding="utf-8")
    (directory / "report.md").write_text(report, encoding="utf-8")
    with (directory / "sections.csv").open("w", newline="", encoding="utf-8") as stream:
        keys = ["path", "calls", "inclusive_ns", "exclusive_ns", "max_ns", "cpu_ns", "cpu_samples", "cpu_failed", "first_cpu_error"]
        writer = csv.DictWriter(stream, keys, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(sections)
    with (directory / "events.csv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, ["node", "frame", "start_ns", "wall_ns", "cpu_ns", "cpu_valid"])
        writer.writeheader()
        writer.writerows(capture["events"])
    with (directory / "counters.csv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, ["group", "name", "calls", "total_ns"])
        writer.writeheader()
        writer.writerows(counters)
    if "native_trace_events" in capture:
        with (directory / "native-events.csv").open("w", newline="", encoding="utf-8") as stream:
            writer = csv.DictWriter(stream, ["epoch", "sequence", "nanoseconds", "thread", "token", "frame", "section", "kind"])
            writer.writeheader()
            writer.writerows(capture["native_trace_events"])
    receipt = {"capture_id": capture["capture_id"], "owner": capture["owner"],
               "raw_sha256": hashlib.sha256(raw.read_bytes()).hexdigest(),
               "files": sorted(path.name for path in directory.iterdir())}
    if json.loads(raw.read_text(encoding="utf-8")) != capture:
        raise ValueError("Export readback differs from native capture")
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--compare", type=Path)
    args = parser.parse_args()
    try:
        result = export(load(args.input), args.output, load(args.compare) if args.compare else None)
    except (ValueError, OSError, KeyError, TypeError) as error:
        parser.exit(1, f"error: profiler export failed: {error}\n")
    print(json.dumps(result))


if __name__ == "__main__":
    main()
