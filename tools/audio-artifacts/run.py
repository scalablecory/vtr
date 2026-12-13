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
from analysis import harmonic_metrics, converged_peak, period_closure, summary, linear_reference, db
from validation import check_matrix, measured_violations, native_budget_contract, normalize_config, digest, file_sha256


def load(path, dtype, channels):
    data = np.fromfile(path, dtype=dtype)
    if len(data) % channels:
        raise ValueError(f"partial interleaved frame: {path}")
    return data.reshape(-1, channels)


def measure(path,budgets,legacy=None):
    c = normalize_config(json.loads(path.read_text()),legacy)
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
    if not len(a) or len(a)!=c["analysis_frames"]:
        raise ValueError("empty analysis window")
    r = {**c, "status": "ok", "input_sha256": hashlib.sha256(x.tobytes()).hexdigest(),
         "output_sha256": hashlib.sha256(y.tobytes()).hexdigest()}
    metrics = [summary(b[:, i]) for i in range(channels)]
    r["channel_metrics"] = metrics
    for key in metrics[0]:
        r[key] = max(abs(m[key]) for m in metrics)
    r["input_peak"] = float(np.max(np.abs(a)))
    r["peak_growth_db"] = db(r["sample_peak"] / max(r["input_peak"], 1e-30))
    r["max_sample_step"] = float(np.max(np.abs(np.diff(b.astype(float), axis=0))))
    precise = load(str(prefix)+".output.f64", "<f8", channels)
    gains = load(str(prefix)+".gain.f32", "<f4", channels)
    if precise.shape != b.shape or gains.shape != b.shape:
        raise ValueError("truncated precision/control trace")
    if legacy is not None:
        r["raw_record_sha256"]=digest({"json":file_sha256(path),"input.f32":r["input_sha256"],
            "output.f32":r["output_sha256"],"output.f64":hashlib.sha256(precise.tobytes()).hexdigest(),
            "gain.f32":hashlib.sha256(gains.tobytes()).hexdigest(),
            "reference.f32":file_sha256(str(prefix)+".reference.f32")})
    r["rounding_peak"] = float(np.max(np.abs(precise-b)))
    r["gain_ripple_db"] = float(np.max(np.ptp(gains, axis=0)))
    if c["event"] == "none":
        midpoint = len(gains)//2
        r["gain_half_mean_asymmetry_db"] = float(np.max(np.abs(
            np.mean(gains[:midpoint].astype(float), axis=0)-
            np.mean(gains[midpoint:].astype(float), axis=0))))
        criteria=budgets["analysis"]
        closure=period_closure(x,y,start,len(b),criteria["required_cycle_pairs"],
                               criteria["cycle_closure_absolute"],criteria["input_cycle_closure_absolute"])
        r["period_closure"]=closure
        horizon=(c.get("settled_override",False) and
                 c.get("settling_time_constants",0)>=criteria["settling_time_constants"] and
                 c.get("closure_pairs_horizon",0)>=criteria["required_cycle_pairs"] and
                 (start-criteria["required_cycle_pairs"]*len(b))/c["rate"]>=
                 criteria["settling_time_constants"]*c.get("slowest_time_constant_seconds",float("inf")))
        r["settling_horizon_qualified"]=bool(horizon)
        r["analysis_kind"]="settled_periodic" if closure["locally_closed"] and horizon else "periodic_startup"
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
        bad = np.flatnonzero(error[at:] > budgets["hard"]["reenable_error_against_tracked_history"])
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


def artifacts(c, source, output,budgets):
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
    c = {**c,"wav_rate_rounded": c["rate"] != rate}
    # Include known neighboring samples and measure an interior interval, so an
    # artificial WAV excerpt cut is not attributed to the processor's peak.
    context=max(128,min(4096,(len(y)-begin)//4))
    peak_end=min(end,len(y)-2*context)
    peak_begin=begin
    if peak_end<=peak_begin:raise ValueError("insufficient reconstruction context")
    context_begin=max(0,peak_begin-context);context_end=min(len(y),peak_end+context)
    interval=(peak_begin-context_begin,peak_end-context_begin)
    wide_begin=max(0,peak_begin-2*context);wide_end=min(len(y),peak_end+2*context)
    criteria=budgets["analysis"]
    references=[]
    for i in range(channels):
        args=(criteria["reconstructed_peak_absolute_convergence"],criteria["reconstructed_peak_relative_convergence"])
        narrow=converged_peak(y[context_begin:context_end,i],*args,region=interval)
        wide=converged_peak(y[wide_begin:wide_end,i],*args,region=(peak_begin-wide_begin,peak_end-wide_begin))
        delta=abs(wide["peak"]-narrow["peak"])
        tolerance=args[0]+args[1]*wide["peak"]
        references.append({"narrow":narrow,"wide":wide,"real_context_delta":delta,
                           "converged":narrow["converged"] and wide["converged"] and delta<=tolerance})
    c["interior_peak_reference"]={"frames":[peak_begin,peak_end],"context_frames":[context_begin,context_end],
                                  "wide_context_frames":[wide_begin,wide_end],
                                  "method":"Fourier global-grid candidate, direct long-double sinc local refinement; finite estimate, not a certified global maximum or upper bound",
                                  "channels":references,"converged":all(r["converged"] for r in references)}
    input_rms=float(np.sqrt(np.mean(x[begin:end].astype(float)**2)))
    output_rms=float(np.sqrt(np.mean(y[begin:end].astype(float)**2)))
    if output_rms>0 and input_rms>0:
        relative_gain=input_rms/output_rms
        common=.8/max(float(np.max(np.abs(x[begin:end]))),float(np.max(np.abs(y[begin:end])))*relative_gain,1e-30)
        wavfile.write(target/"listening-input.wav",rate,(x[begin:end].astype(float)*common).astype(np.float32))
        wavfile.write(target/"listening-output.wav",rate,(y[begin:end].astype(float)*(relative_gain*common)).astype(np.float32))
        c["listening_match"]={"method":"whole-excerpt unweighted RMS; common sample-peak scaling to .8 FS",
                              "input_gain":common,"output_gain":relative_gain*common}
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
    p.add_argument("--compare",type=pathlib.Path,help="baseline raw directory; require unchanged-law output identity")
    p.add_argument("--check",action="store_true",help="fail on the versioned measured acceptance criteria")
    p.add_argument("--retain",type=int,action="append",default=[],help="also render a retained baseline worst-case ID")
    p.add_argument("--retain-only",action="store_true",help="render only explicit retained IDs, while validating all matrix records")
    p.add_argument("--budgets",type=pathlib.Path,default=pathlib.Path(__file__).with_name("budgets-v2.json"))
    p.add_argument("--manifest",type=pathlib.Path,default=pathlib.Path(__file__).with_name("matrix-v2.json"))
    p.add_argument("--require-settled",action="store_true")
    p.add_argument("--metrics-only",action="store_true",help="validate matrix/metrics without rendering listening artifacts")
    args = p.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    budgets=json.loads(args.budgets.read_text())
    manifest=json.loads(args.manifest.read_text())
    if args.check and args.renderer is None:
        raise ValueError("--check requires the preserved --renderer for provenance")
    renderer_sha=file_sha256(args.renderer) if args.renderer else None
    legacy=manifest.get("legacy_renderers",{}).get(renderer_sha)
    for group in ("hard","analysis","regressions"):
        for key,value in budgets[group].items():
            if isinstance(value,bool) or not isinstance(value,(int,float)) or not np.isfinite(value) or value<0:
                raise ValueError(f"invalid budget {group}.{key}")
    if not isinstance(budgets["analysis"]["required_cycle_pairs"],int) or budgets["analysis"]["required_cycle_pairs"]<1:
        raise ValueError("positive integer closure-pair budget required")
    native_criteria=native_budget_contract(budgets)
    source_hashes={str(path):hashlib.sha256(path.read_bytes()).hexdigest()
                   for path in sorted(pathlib.Path(__file__).parent.glob("*.py"))}
    git_head=subprocess.check_output(["git","rev-parse","HEAD"],text=True).strip()
    rows=[]
    for path in sorted(args.source.glob("case-*.json"),key=lambda path:int(path.stem.split("-")[1])):
        rows.append(measure(path,budgets,legacy))
        if len(rows)%128==0:print(f"measured {len(rows)} cases",flush=True)
    if not rows:
        raise ValueError("no exported cases")
    matrix_errors=check_matrix(rows,manifest)
    violations=matrix_errors+measured_violations(rows,budgets)
    matrix_complete=not matrix_errors
    for c in rows:
        if args.require_settled and c["event"]=="none" and c.get("analysis_kind")!="settled_periodic":
            violations.append({"case":c["id"],"criterion":"settled_periodic_required"})
        if args.compare and c["status"]=="ok":
            prefix=args.compare/f"case-{c['id']}"
            input_hash=hashlib.sha256(pathlib.Path(str(prefix)+".input.f32").read_bytes()).hexdigest()
            if input_hash!=c["input_sha256"]:raise ValueError("baseline input mismatch")
            baseline_hash=hashlib.sha256(pathlib.Path(str(prefix)+".output.f32").read_bytes()).hexdigest()
            c["baseline_output_identical"]=baseline_hash==c["output_sha256"]
            if any(value!=0 for value in budgets["regressions"].values()):
                raise ValueError("only exact output-regression budgets are supported")
            if c["event"]!="reenable" and not c["baseline_output_identical"]:
                violations.append({"case":c["id"],"criterion":"unchanged_law_identity"})
    # Save the full matrix before expensive artifact rendering; never hide an
    # omitted case behind a successful subset or vacuous calibration checks.
    (args.output/"metrics.json").write_text(json.dumps(rows,indent=2,allow_nan=False)+"\n")
    (args.output/"startup-cases.json").write_text(json.dumps(
        [c["id"] for c in rows if c.get("analysis_kind")=="periodic_startup"],indent=2)+"\n")
    worst = {}
    for key in ["resolved_folded_ratio", "resolved_product_ratio", "dc", "peak_growth_db",
                "reenable_error", "silence_tail_peak", "gain_ripple_db"]:
        candidates = [r for r in rows if key in r and r["status"] == "ok" and
                      r["engine"] not in ("identity", "clip", "linear")]
        worst[key] = sorted(candidates, key=lambda r: r[key], reverse=True)[:3]
    ids = {c["id"] for cases in worst.values() for c in cases}
    ids.update(args.retain)
    if args.retain_only:
        if not args.retain:raise ValueError("explicit retained IDs required")
        ids=set(args.retain)
    if not ids.issubset({c["id"] for c in rows}):raise ValueError("unknown retained case")
    details=[]
    if not args.metrics_only and matrix_complete:
        for c in rows:
            if c["id"] in ids:
                details.append(artifacts(c,args.source,args.output,budgets))
                print(f"retained artifact case {c['id']}",flush=True)
    failures = [c for c in rows if c["status"] != "ok"]
    for c in details:
        if not c["interior_peak_reference"]["converged"]:
            violations.append({"case":c["id"],"criterion":"peak_reference_convergence"})
    metadata = {"schema": 1, "python": platform.python_version(), "numpy": np.__version__,
                "scipy": scipy.__version__, "matplotlib": matplotlib.__version__,
                "cases": len(rows), "faults": len(failures), "worst": worst}
    metadata["budget_version"]=budgets["version"];metadata["violations"]=violations
    metadata["matrix_complete"]=matrix_complete
    metadata["matrix_manifest_sha256"]=hashlib.sha256(args.manifest.read_bytes()).hexdigest()
    metadata["artifacts_rendered"]=not args.metrics_only and matrix_complete
    metadata["artifact_selection"]="explicit retained IDs" if args.retain_only else "worst cases plus retained IDs"
    metadata["native_test_criteria_not_evaluated_by_this_report"]=native_criteria
    metadata["git_head_at_analysis"] = git_head
    metadata["source_hashes_at_analysis"] = source_hashes
    if args.renderer:
        metadata["renderer_sha256"] = renderer_sha
    metadata["provenance_note"] = "Analysis-start source snapshots; render identity is preserved native binary plus exact input/config manifest. Native meter/transition/window criteria are validated separately by their named C++ tests, not inferred from this report."
    (args.output / "summary.json").write_text(json.dumps(metadata, indent=2, allow_nan=False)+"\n")
    (args.output / "worst-details.json").write_text(json.dumps(details, indent=2, allow_nan=False)+"\n")
    # Causal first-failure prefix reduction retains the complete required prehistory.
    reduced = [{"case": c["id"], "max_frames": c["first_reenable_violation"]+1,
                "criterion": "tracked_reference_error > 2e-6 FS", "original_frames": c["frames"]}
               for c in rows if c.get("first_reenable_violation") is not None]
    (args.output / "reduced-events.json").write_text(json.dumps(reduced, indent=2)+"\n")
    print(f"analyzed {len(rows)} cases, {len(failures)} processor/preparation faults, {len(reduced)} re-enable violations")
    for key, cases in worst.items():
        if cases: print(f"{key}: case {cases[0]['id']} = {cases[0][key]:.9g}")
    print(f"budget violations: {len(violations)}",flush=True)
    return bool(failures or (args.check and violations))


if __name__ == "__main__":
    sys.exit(main())
