#!/usr/bin/env python3
"""Render every periodic matrix case with declared pole/controller settling.

Two independent workers at most; native files are exclusive-created. Completed
cases can be resumed, but an incomplete existing case is never silently reused.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import pathlib
import platform
import subprocess
import threading
from validation import digest, file_sha256
from render_integrity import (request_config, directory_lease, prepare_directory,
                              describe_record, verify_completed, discard_uncommitted, atomic_json)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("renderer",type=pathlib.Path)
    p.add_argument("source",type=pathlib.Path)
    p.add_argument("output",type=pathlib.Path)
    p.add_argument("--workers",type=int,choices=(1,2),default=2)
    args=p.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    cases=sorted((json.loads(path.read_text()) for path in args.source.glob("case-*.json")),key=lambda c:c["id"])
    selected=[c for c in cases if c["event"]=="none"]
    if [c["id"] for c in cases]!=list(range(732)) or len(selected)!=594:
        raise ValueError("complete primary matrix required")
    identity={"renderer_sha256":file_sha256(args.renderer),"contract":2,
              "source_requests_sha256":digest([request_config(c) for c in selected]),
              "case_ids":[c["id"] for c in selected],"bypass":"track",
              "settling_time_constants":40,"closure_pairs_horizon":3}
    information={"git_head":subprocess.check_output(["git","rev-parse","HEAD"],text=True).strip(),
                 "machine":platform.machine(),"workers":args.workers}
    with directory_lease(args.output) as lease_fd:
        ledger=prepare_directory(args.output,identity,information)
        guard=threading.Lock()
        def render(c):
            index=c["id"]
            with guard:entry=ledger["cases"].get(str(index))
            if entry is not None:
                verify_completed(args.output,c,{"cases":{str(index):entry}})
                return index
            discard_uncommitted(args.output,index)
            result=subprocess.run([str(args.renderer.resolve()),str(args.output),str(index),"--settled"],
                                  capture_output=True,text=True,timeout=600,pass_fds=(lease_fd,))
            (args.output/f"case-{index}.log").write_text(result.stdout+result.stderr)
            if result.returncode:raise RuntimeError(f"incomplete case {index}")
            entry=describe_record(args.output,c)
            with guard:
                ledger["cases"][str(index)]=entry
                atomic_json(args.output/"render-ledger.json",ledger)
            return index
        with ThreadPoolExecutor(max_workers=args.workers) as pool:
            futures=[pool.submit(render,c) for c in selected]
            try:
                for count,future in enumerate(as_completed(futures),1):
                    future.result()
                    if count%16==0 or count==len(futures):print(f"settled renders: {count}/{len(futures)}",flush=True)
            except BaseException:
                for future in futures:future.cancel()
                raise


if __name__=="__main__":main()
