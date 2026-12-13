#!/usr/bin/env python3
"""Verify earliest causal failing prefixes with the preserved baseline renderer."""
import argparse
import json
import pathlib
import subprocess
import numpy as np


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("renderer",type=pathlib.Path)
    p.add_argument("source",type=pathlib.Path)
    p.add_argument("report",type=pathlib.Path)
    p.add_argument("output",type=pathlib.Path)
    args=p.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    budget=json.loads(pathlib.Path(__file__).with_name("budgets-v2.json").read_text())
    limit=budget["hard"]["reenable_error_against_tracked_history"]
    rows=json.loads((args.report/"metrics.json").read_text())
    rows=sorted((r for r in rows if r.get("first_reenable_violation") is not None),
                key=lambda r:r["reenable_error"],reverse=True)[:3]
    if not rows:raise ValueError("no failing events to minimize")
    verified=[]
    for c in rows:
        count=c["first_reenable_violation"]+1;channels=c["channels"]
        entry={"case":c["id"],"first_failing_prefix_frames":count,"checks":[]}
        for frames,expected in ((count,True),(count-1,False)):
            directory=args.output/f"case-{c['id']}-frames-{frames}"
            subprocess.run([str(args.renderer.resolve()),str(directory),str(c["id"]),str(frames)],check=True)
            prefix=directory/f"case-{c['id']}";full=args.source/f"case-{c['id']}"
            for suffix in ("input.f32","output.f32","reference.f32"):
                data=pathlib.Path(str(prefix)+"."+suffix).read_bytes()
                original=pathlib.Path(str(full)+"."+suffix).read_bytes()
                if data!=original[:frames*channels*4]:raise ValueError("causal prefix changed signal or history")
            y=np.fromfile(str(prefix)+".output.f32",dtype="<f4").reshape(-1,channels)
            r=np.fromfile(str(prefix)+".reference.f32",dtype="<f4").reshape(-1,channels)
            at=int(.9*c["rate"]);error=float(np.max(np.abs(y[at:].astype(float)-r[at:]))) if frames>at else 0.
            if (error>limit)!=expected:raise ValueError("first-violation prefix did not minimize")
            entry["checks"].append({"frames":frames,"error":error,"violates":expected})
        verified.append(entry)
    (args.output/"verified-prefixes.json").write_text(json.dumps(verified,indent=2)+"\n")
    print(f"verified {len(verified)} earliest failing prefixes and one-frame-shorter nonfailures",flush=True)


if __name__=="__main__":main()
