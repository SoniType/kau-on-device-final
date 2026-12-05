#!/usr/bin/env python3
"""Compare telemetry JSONL files from bounded and SPSC runs."""

import json
import sys
from pathlib import Path


def load_samples(path):
    samples = []
    summary = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        item = json.loads(line)
        if item.get("type") == "summary":
            summary = item
        elif item.get("type") == "sample":
            samples.append(item)
    return samples, summary


def mean(values):
    return sum(values) / len(values) if values else 0.0


def stage_metric(samples, summary, stage, field):
    summary_latency = summary.get("latency_us", {})
    if stage in summary_latency and field in summary_latency[stage]:
        return summary_latency[stage][field]
    values = [
        item["latency_us"][stage][field]
        for item in samples
        if "latency_us" in item
        and stage in item["latency_us"]
        and item["latency_us"][stage].get("count", 0) > 0
        and field in item["latency_us"][stage]
    ]
    return mean(values)


def report(name, samples, summary):
    rates = [
        item["throughput"]["completed_windows_s"] for item in samples
    ]
    realtime = [
        item["throughput"]["realtime_factor"] for item in samples
    ]
    cpu = [item["cpu"]["process_percent"] for item in samples]
    states = [item["bottleneck"]["state"] for item in samples]
    return {
        "name": name,
        "samples": len(samples),
        "mean_completed_windows_s": mean(rates),
        "mean_realtime_factor": mean(realtime),
        "mean_process_cpu_percent": mean(cpu),
        "preprocess_cpu_mean_us": stage_metric(
            samples, summary, "preprocess_cpu", "mean"
        ),
        "preprocess_cpu_p95_us": stage_metric(
            samples, summary, "preprocess_cpu", "p95"
        ),
        "preprocess_wall_mean_us": stage_metric(
            samples, summary, "preprocess_wall", "mean"
        ),
        "preprocess_wall_p95_us": stage_metric(
            samples, summary, "preprocess_wall", "p95"
        ),
        "preprocess_sched_mean_us": stage_metric(
            samples, summary, "preprocess_sched", "mean"
        ),
        "npu_roundtrip_mean_us": stage_metric(
            samples, summary, "npu_roundtrip", "mean"
        ),
        "npu_roundtrip_p95_us": stage_metric(
            samples, summary, "npu_roundtrip", "p95"
        ),
        "e2e_decision_mean_us": stage_metric(
            samples, summary, "e2e_decision", "mean"
        ),
        "e2e_decision_p95_us": stage_metric(
            samples, summary, "e2e_decision", "p95"
        ),
        "rss_peak_bytes": summary.get("rss_peak_bytes", 0),
        "cpu_temperature_peak_c": summary.get("cpu_temperature_peak_c", 0),
        "bottleneck_states": sorted(set(states)),
        "telemetry_dropped": summary.get("telemetry_dropped", 0),
    }


def main():
    if len(sys.argv) != 3:
        raise SystemExit(
            "usage: compare_bench.py bounded.jsonl spsc.jsonl")
    bounded = report("bounded", *load_samples(sys.argv[1]))
    spsc = report("spsc", *load_samples(sys.argv[2]))
    result = {"bounded": bounded, "spsc": spsc}
    if bounded["mean_realtime_factor"] >= spsc["mean_realtime_factor"]:
        result["recommended_queue"] = "bounded"
    else:
        result["recommended_queue"] = "spsc"
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
