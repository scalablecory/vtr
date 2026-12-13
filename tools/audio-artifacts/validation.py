"""Versioned artifact matrix integrity and measured acceptance criteria."""
from collections import Counter
import hashlib
import json
import math

LEGACY_CONTROL_DEFAULTS = {"control_seconds": .01, "onset_db": 3, "onset_width_db": 6, "floor_db": -120}
CONFIG_FIELDS = ("id", "rate", "frequency", "tone", "tone2", "q", "level", "amount", "punch",
                 "fast", "body", "engage", "recover", "rise", "fall", "threshold", "ratio",
                 "knee", "range", "channels", "stages", "variant", "signal", "engine", "event",
                 "group", "analysis_start", "analysis_frames", "frames", "bin", "bin2",
                 "control_seconds", "onset_db", "onset_width_db", "floor_db", "bypass")


def normalize_config(row, legacy=None):
    result = dict(row)
    schema = result.get("metadata_schema", 1)
    if schema == 1:
        if legacy is None:
            raise ValueError("archived metadata requires its registered preserved renderer")
        for name, value in legacy["fixed_controls"].items():
            if name in result and result[name] != value:
                raise ValueError("legacy fixed-control interpretation mismatch")
            result[name] = value
        if "bypass" in result and result["bypass"] != legacy["bypass"]:
            raise ValueError("legacy bypass interpretation mismatch")
        result["bypass"] = legacy["bypass"]
        result["legacy_interpretation"] = legacy["bypass"]
    elif schema != 2:
        raise ValueError("unsupported native metadata schema")
    elif legacy is not None:
        raise ValueError("an archived schema-1 renderer cannot produce schema-2 records")
    for name in (*LEGACY_CONTROL_DEFAULTS, "bypass"):
        if name not in result:
            raise ValueError(f"native metadata omits effective control {name}")
    if result["bypass"] not in ("freeze", "track"):
        raise ValueError("invalid effective bypass policy")
    return result


def file_sha256(path):
    value = hashlib.sha256()
    with open(path, "rb") as source:
        for chunk in iter(lambda: source.read(1024*1024), b""):
            value.update(chunk)
    return value.hexdigest()


RECORD_SUFFIXES = ("json", "input.f32", "output.f32", "output.f64", "gain.f32", "reference.f32")


def record_hashes(prefix):
    return {suffix: file_sha256(str(prefix)+"."+suffix) for suffix in RECORD_SUFFIXES}


def records_fingerprint(rows):
    return digest([[r["id"], r["raw_record_sha256"]] for r in sorted(rows, key=lambda r:r["id"])])


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":"),
                                     allow_nan=False).encode()).hexdigest()


def matrix_fingerprint(rows, fields=CONFIG_FIELDS):
    entries = []
    for row in sorted(rows, key=lambda r: r["id"]):
        config = {key: row[key] for key in fields}
        entries.append([row["id"], digest(config), row["input_sha256"]])
    return digest(entries)


def build_manifest(rows, contiguous=True, fields=CONFIG_FIELDS):
    ids = sorted(r["id"] for r in rows)
    if len(ids)!=len(set(ids)) or (contiguous and ids != list(range(len(rows)))):
        raise ValueError("unique contiguous IDs starting at zero required")
    engines = Counter(r["engine"] for r in rows)
    calibrations = {key: engines[key] for key in ("identity", "linear", "clip")}
    if not all(calibrations.values()):
        raise ValueError("all three calibration engines required")
    result = {"schema": 1, "case_count": len(rows), "config_fields": list(fields),
            "calibration_counts": calibrations, "matrix_sha256": matrix_fingerprint(rows,fields),
            "provenance": "Baseline-v2 exact float32 inputs and complete exported configurations; native GCC14 x86-64. Changing stimuli/coverage requires a reviewed manifest version."}
    if not contiguous:result["ids"]=ids
    return result


def check_matrix(rows, manifest):
    if manifest["schema"] not in (1, 2) or manifest["case_count"] <= 0:
        raise ValueError("unsupported matrix manifest")
    errors = []
    ids = [r["id"] for r in rows]
    expected_ids=manifest.get("ids",list(range(manifest["case_count"])))
    if len(expected_ids)!=manifest["case_count"] or len(set(expected_ids))!=len(expected_ids):
        raise ValueError("invalid manifest IDs")
    if sorted(ids) != expected_ids:
        errors.append({"criterion": "complete_matrix_ids", "actual_count": len(rows),
                       "expected_count": manifest["case_count"]})
    counts = Counter(r["engine"] for r in rows)
    for engine in ("identity", "linear", "clip"):
        expected = manifest["calibration_counts"][engine]
        if expected <= 0:
            raise ValueError("manifest must require every calibration engine")
        if counts[engine] != expected:
            errors.append({"criterion": "calibration_count", "engine": engine,
                           "actual": counts[engine], "expected": expected})
    try:
        expected_fingerprint = manifest.get("matrix_sha256")
        if manifest["schema"] == 2:
            modes = {r["bypass"] for r in rows}
            if len(modes) != 1 or next(iter(modes)) not in manifest["profiles"]:
                errors.append({"criterion":"effective_bypass_profile"})
                return errors
            profile = manifest["profiles"][next(iter(modes))]
            expected_fingerprint = profile["matrix_sha256"]
            if any(r.get("legacy_interpretation") for r in rows):
                if not all(r.get("legacy_interpretation") == next(iter(modes)) for r in rows):
                    errors.append({"criterion":"mixed_legacy_processing_provenance"})
                if records_fingerprint(rows) != profile["legacy_records_sha256"]:
                    errors.append({"criterion":"legacy_record_content_fingerprint"})
        if matrix_fingerprint(rows, manifest["config_fields"]) != expected_fingerprint:
            errors.append({"criterion": "matrix_configuration_or_input_fingerprint"})
    except KeyError as e:
        errors.append({"criterion": "missing_matrix_field", "field": str(e)})
    return errors


def measured_violations(rows, budgets):
    errors = []
    hard, analysis = budgets["hard"], budgets["analysis"]
    faults = sum(r["status"] != "ok" for r in rows)
    if faults > hard["processor_faults_in_valid_matrix"]:
        errors.append({"criterion": "processor_fault_count", "measured": faults})
    for row in rows:
        if row["status"] != "ok":
            continue
        checks = []
        if row["engine"] == "identity":
            checks.append(("identity_error", hard["identity_error"]))
        if row["engine"] == "linear":
            checks.append(("linear_reference_error", analysis["linear_reference_error"]))
        if row["event"] == "reenable":
            checks.append(("reenable_error", hard["reenable_error_against_tracked_history"]))
        for key, limit in checks:
            value = row.get(key)
            if value is None or not math.isfinite(value) or value > limit:
                errors.append({"case": row["id"], "criterion": key, "measured": value, "limit": limit})
    return errors


def richardson_doubling(current, previous, factor, previous_factor):
    if factor!=2*previous_factor:
        raise ValueError("Richardson cancellation requires consecutive doubling factors")
    return 2*current-previous


def native_budget_contract(budgets):
    # These criteria are exercised by C++ tests, not by offline tone metrics.
    # Fail if the file changes without updating the corresponding test contract.
    criteria={
        "meter_rms_relative_error":(2e-12,"meter: float32 extremes and cancellation match long double moments"),
        "meter_dc_error_divided_by_peak":(2e-12,"meter: float32 extremes and cancellation match long double moments"),
        "transition_noop_error":(0,"transition: equivalent admission preserves excited source candidate and plan lifetime"),
        "transition_endpoint_error":(0,"transition: warmup and fade publish exact endpoints and commit active bank last"),
        "window_event_trajectory_error":(0,"transition: window budget and output backpressure preserve state and trajectory")}
    for key,(limit,_) in criteria.items():
        if budgets["hard"][key]!=limit:
            raise ValueError(f"native test contract differs from budget {key}; update and rerun its C++ tests")
    return {key:{"limit":limit,"test":test} for key,(limit,test) in criteria.items()}
