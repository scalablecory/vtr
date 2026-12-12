#!/usr/bin/env python3
"""Analyze deterministic native exports; preserve metrics and worst-case artifacts."""
import argparse
import hashlib
import json
import pathlib
import sys
import platform
import subprocess
import numpy as np
import scipy
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from scipy.io import wavfile
from analysis import harmonic_metrics, reconstructed_peak, summary, linear_reference, db


def load(path, dtype, channels):
    data = np.fromfile(path, dtype=dtype)
    if len(data) % channels:
        raise ValueError(f"partial interleaved frame: {path}")
    return data.reshape(-1, channels)


def measure(path):
    c = json.loads(path.read_text())
    if not c["prepared"]:
        return {**c, "status": "preparation_rejected"}
    prefix = path.with_suffix("")
    channels = c["channels"]
    x = load(str(prefix)+".input.f32", "<f4", channels)
    y = load(str(prefix)+".output.f32", "<f4", channels)
    if c["fault"]:
        if len(y) != c["failed_at"] or len(x) != len(y)+1:
            raise ValueError("inconsistent fault admission metadata")
        return {**c, "status": "processor_fault"}
    if len(x) != c["frames"] or x.shape != y.shape:
        raise ValueError(f"truncated export {path}")
    start = c["analysis_start"]
    a, b = x[start:], y[start:]
    if not len(a):
        raise ValueError("empty analysis window")
    r = {**c, "status": "ok", "input_sha256": hashlib.sha256(x.tobytes()).hexdigest()}
    metrics = [summary(b[:, i]) for i in range(channels)]
    for key in metrics[0]:
        r[key] = max(abs(m[key]) for m in metrics)
    r["input_peak"] = float(np.max(np.abs(a)))
    r["peak_growth_db"] = db(r["sample_peak"] / max(r["input_peak"], 1e-30))
    r["max_sample_step"] = float(np.max(np.abs(np.diff(b.astype(float), axis=0))))
    precise = load(str(prefix)+".output.f64", "<f8", channels)
    gains = load(str(prefix)+".gain.f32", "<f4", channels)
    if precise.shape != b.shape or gains.shape != b.shape:
        raise ValueError("truncated precision/control trace")
    r["rounding_peak"] = float(np.max(np.abs(precise-b)))
    r["gain_ripple_db"] = float(np.max(np.ptp(gains, axis=0)))
    if c["event"] == "none":
        midpoint = len(gains)//2
        r["gain_half_mean_drift_db"] = float(np.max(np.abs(
            np.mean(gains[:midpoint].astype(float), axis=0)-
            np.mean(gains[midpoint:].astype(float), axis=0))))
    r["identity_error"] = float(np.max(np.abs(a.astype(float)-b)))
    if c["engine"] == "linear":
        reference = np.column_stack([linear_reference(x[:, i], c["linear_coefficients"])
                                     for i in range(channels)])[start:]
        r["linear_reference_error"] = float(np.max(np.abs(reference-b)))
    if c["event"] == "reenable":
        reference = load(str(prefix)+".reference.f32", "<f4", channels)
        if reference.shape != x.shape:
            raise ValueError("truncated warm-history reference")
        error = np.max(np.abs(y.astype(float)-reference), axis=1)
        at = int(.9*c["rate"])
        r["reenable_error"] = float(np.max(error[at:]))
        bad = np.flatnonzero(error[at:] > 2e-6)
        r["first_reenable_violation"] = int(at+bad[0]) if len(bad) else None
    if c["event"] == "silence" or c["signal"] in ("impulse", "step", "noise"):
        tail = b[int(1.2*c["rate"]):]
        r["silence_tail_peak"] = float(np.max(np.abs(tail)))
    if c["event"] == "none":
        bins = [c["bin"]] + ([c["bin2"]] if c["signal"] == "two_tone" else [])
        ms = [harmonic_metrics(b[:, i], bins) for i in range(channels)]
        for key in ms[0]:
            r[key] = max(m[key] for m in ms)
    return r


def artifacts(c, source, output):
    prefix = source / f"case-{c['id']}"
    channels = c["channels"]
    x = load(str(prefix)+".input.f32", "<f4", channels)
    y = load(str(prefix)+".output.f32", "<f4", channels)
    rate = int(round(c["rate"]))
    begin = c["analysis_start"]
    if c["event"] == "reenable":
        begin = max(0, int(.85*c["rate"]))
    end = min(len(y), begin+int(.6*c["rate"]))
    target = output / f"case-{c['id']}"
    target.mkdir(exist_ok=True)
    wavfile.write(target / "input.wav", rate, x[begin:end])
    wavfile.write(target / "output.wav", rate, y[begin:end])
    reference = load(str(prefix)+".reference.f32", "<f4", channels)
    if c["event"] == "reenable":
        wavfile.write(target / "reference.wav", rate, reference[begin:end])
        wavfile.write(target / "residual.wav", rate, (y[begin:end]-reference[begin:end]).astype(np.float32))
    peak8 = max(reconstructed_peak(y[begin:end, i], 8, 64) for i in range(channels))
    peak16 = max(reconstructed_peak(y[begin:end, i], 16, 96) for i in range(channels))
    peak32 = max(reconstructed_peak(y[begin:end, i], 32, 128) for i in range(channels))
    c = {**c, "reconstructed_peak_8": peak8, "reconstructed_peak_16": peak16,
         "reconstructed_peak_32": peak32, "reconstruction_delta": abs(peak32-peak16),
         "wav_rate_rounded": c["rate"] != rate}
    # Fractional sample rates remain exact in JSON; WAV's integer rate is labelled.
    (target / "metrics.json").write_text(json.dumps(c, indent=2, allow_nan=False)+"\n")
    fig, axes = plt.subplots(2, 1, figsize=(10, 6))
    t = np.arange(end-begin)/c["rate"]
    axes[0].plot(t, x[begin:end, 0], label="input", alpha=.7)
    axes[0].plot(t, y[begin:end, 0], label="output", alpha=.7)
    axes[0].legend(loc="upper right"); axes[0].set_xlabel("seconds"); axes[0].set_ylabel("FS")
    n = end-begin
    w = np.hanning(n)
    a = np.abs(np.fft.rfft(y[begin:end, 0]*w))*2/max(np.sum(w), 1)
    axes[1].plot(np.fft.rfftfreq(n, 1/c["rate"]), 20*np.log10(np.maximum(a, 1e-15)))
    axes[1].set_xlabel("Hz"); axes[1].set_ylabel("dBFS (windowed)")
    fig.tight_layout(); fig.savefig(target / "signal.png"); plt.close(fig)
    return c


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=pathlib.Path)
    p.add_argument("output", type=pathlib.Path)
    p.add_argument("--renderer", type=pathlib.Path, help="preserved native executable for provenance")
    args = p.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    rows = [measure(path) for path in sorted(args.source.glob("case-*.json"),
             key=lambda path: int(path.stem.split("-")[1]))]
    if not rows:
        raise ValueError("no exported cases")
    worst = {}
    for key in ["resolved_folded_ratio", "resolved_product_ratio", "dc", "peak_growth_db",
                "reenable_error", "silence_tail_peak", "gain_ripple_db"]:
        candidates = [r for r in rows if key in r and r["status"] == "ok" and
                      r["engine"] not in ("identity", "clip", "linear")]
        worst[key] = sorted(candidates, key=lambda r: r[key], reverse=True)[:3]
    ids = {c["id"] for cases in worst.values() for c in cases}
    details = [artifacts(c, args.source, args.output) for c in rows if c["id"] in ids]
    failures = [c for c in rows if c["status"] != "ok"]
    identity = [c for c in rows if c["engine"] == "identity"]
    linear = [c for c in rows if c["engine"] == "linear"]
    if any(c.get("identity_error", 1) != 0 for c in identity):
        raise ValueError("identity analyzer calibration failed")
    if any(c.get("linear_reference_error", 1) > 2e-6 for c in linear):
        raise ValueError("linear analyzer calibration failed")
    metadata = {"schema": 1, "python": platform.python_version(), "numpy": np.__version__,
                "scipy": scipy.__version__, "matplotlib": matplotlib.__version__,
                "cases": len(rows), "faults": len(failures), "worst": worst}
    metadata["git_head_at_analysis"] = subprocess.check_output(
        ["git", "rev-parse", "HEAD"], text=True).strip()
    metadata["source_hashes_at_analysis"] = {
        str(path): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in sorted(pathlib.Path("tools/audio-artifacts").glob("*.py"))}
    if args.renderer:
        metadata["renderer_sha256"] = hashlib.sha256(args.renderer.read_bytes()).hexdigest()
    metadata["provenance_note"] = "Analysis-time sources; render identity is the preserved native binary and exact input hashes."
    (args.output / "summary.json").write_text(json.dumps(metadata, indent=2, allow_nan=False)+"\n")
    (args.output / "metrics.json").write_text(json.dumps(rows, indent=2, allow_nan=False)+"\n")
    (args.output / "worst-details.json").write_text(json.dumps(details, indent=2, allow_nan=False)+"\n")
    # Causal first-failure prefix reduction retains the complete required prehistory.
    reduced = [{"case": c["id"], "max_frames": c["first_reenable_violation"]+1,
                "criterion": "tracked_reference_error > 2e-6 FS", "original_frames": c["frames"]}
               for c in rows if c.get("first_reenable_violation") is not None]
    (args.output / "reduced-events.json").write_text(json.dumps(reduced, indent=2)+"\n")
    print(f"analyzed {len(rows)} cases, {len(failures)} processor/preparation faults, {len(reduced)} re-enable violations")
    for key, cases in worst.items():
        if cases: print(f"{key}: case {cases[0]['id']} = {cases[0][key]:.9g}")
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
