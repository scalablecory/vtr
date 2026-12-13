"""Content-bound, exclusively owned native-render checkpoints (host tools only)."""
from contextlib import contextmanager
import fcntl
import json
import os
import pathlib
import tempfile
from validation import CONFIG_FIELDS, LEGACY_CONTROL_DEFAULTS, digest, record_hashes, normalize_config

REQUEST_FIELDS=tuple(key for key in CONFIG_FIELDS if key not in ("bypass","analysis_start","frames"))


def request_config(record):
    values=normalize_config(record) if record.get("metadata_schema",1)==2 else {**LEGACY_CONTROL_DEFAULTS,**record}
    return {key:values[key] for key in REQUEST_FIELDS}


def atomic_json(path, value):
    encoded=json.dumps(value,indent=2,allow_nan=False)+"\n"
    temporary=None
    try:
        with tempfile.NamedTemporaryFile(mode="w",dir=path.parent,prefix=".render-",delete=False) as out:
            temporary=pathlib.Path(out.name)
            out.write(encoded);out.flush();os.fsync(out.fileno())
        os.replace(temporary,path)
    finally:
        if temporary is not None and temporary.exists():temporary.unlink()


@contextmanager
def directory_lease(directory):
    # Pass this descriptor to every renderer child. A killed parent must not
    # release ownership while a surviving child still writes its partial files.
    directory.mkdir(parents=True,exist_ok=True)
    with open(directory/"render.lock","a+b") as lock:
        try:fcntl.flock(lock.fileno(),fcntl.LOCK_EX|fcntl.LOCK_NB)
        except BlockingIOError as error:raise RuntimeError("another renderer owns this directory") from error
        yield lock.fileno()
        # Closing, rather than LOCK_UN, preserves a shared child-held lease.


def prepare_directory(directory, identity, information):
    provenance_path=directory/"render-provenance.json"
    ledger_path=directory/"render-ledger.json"
    if provenance_path.exists():
        old=json.loads(provenance_path.read_text())
        if old.get("schema")!=2 or old.get("identity")!=identity:
            raise ValueError("render provenance differs; use a new directory (legacy runs cannot resume)")
        if not ledger_path.exists():raise ValueError("render ledger missing; refusing unverified reuse")
        ledger=json.loads(ledger_path.read_text())
        if ledger.get("schema")!=2 or ledger.get("identity_sha256")!=digest(identity):
            raise ValueError("render ledger identity differs")
        return ledger
    foreign=[p.name for p in directory.iterdir() if p.name!="render.lock"]
    if foreign:raise ValueError("new render directory must be empty")
    ledger={"schema":2,"identity_sha256":digest(identity),"cases":{}}
    # Publish the ledger first; a crash before provenance publication is refused
    # as an unowned nonempty directory, rather than silently adopted.
    atomic_json(ledger_path,ledger)
    atomic_json(provenance_path,{"schema":2,"identity":identity,"information":information})
    return ledger


def describe_record(directory, request):
    index=request["id"];prefix=directory/f"case-{index}"
    c=json.loads(prefix.with_suffix(".json").read_text())
    if c.get("metadata_schema")!=2 or c.get("id")!=index or c.get("fault") or not c.get("prepared") or not c.get("settled_override"):
        raise ValueError(f"invalid completed record {index}")
    if request_config(c)!=request_config(request) or c["bypass"]!="track":
        raise ValueError(f"rendered configuration differs for case {index}")
    if c.get("settling_time_constants")!=40 or c.get("closure_pairs_horizon")!=3:
        raise ValueError("rendered settling contract differs")
    for suffix,frames,width in (("input.f32",c["frames"],4),("output.f32",c["frames"],4),
                                ("reference.f32",c["frames"],4),("output.f64",c["analysis_frames"],8),
                                ("gain.f32",c["analysis_frames"],4)):
        path=pathlib.Path(str(prefix)+"."+suffix)
        if path.stat().st_size!=frames*c["channels"]*width:raise ValueError(f"truncated case {index}")
    return {"request_sha256":digest(request_config(request)),"files":record_hashes(prefix)}


def verify_completed(directory, request, ledger):
    entry=ledger["cases"].get(str(request["id"]))
    if entry is None:return False
    if describe_record(directory,request)!=entry:
        raise ValueError(f"completed case {request['id']} changed; refusing reuse")
    return True


def discard_uncommitted(directory,index):
    # Only these workflow-owned names may be reclaimed under the directory
    # lease. Unknown files and every committed record are left alone.
    for suffix in ("json","input.f32","output.f32","output.f64","gain.f32","reference.f32","log"):
        path=directory/f"case-{index}.{suffix}"
        if path.exists():path.unlink()
