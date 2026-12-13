#!/usr/bin/env python3
"""Response-matched periodic controller reference for the retained fast corner.

Uses ideal Fourier lowpass/downsampling on a coherent periodic steady window;
does not change the base-rate linear band response. Calibration at factor one
and successive high-rate convergence are both mandatory. No audibility claim.
"""
import argparse
import json
import pathlib
import numpy as np
from scipy.signal import resample
from analysis import harmonic_metrics
from validation import richardson_doubling


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source",type=pathlib.Path)
    p.add_argument("references",type=pathlib.Path)
    p.add_argument("case",type=int)
    args=p.parse_args()
    budgets=json.loads(pathlib.Path(__file__).with_name("budgets-v2.json").read_text())["analysis"]
    c=json.loads((args.source/f"case-{args.case}.json").read_text())
    if c["event"]!="none" or c["engine"]!="band" or c["stages"]!=1 or c["variant"]!=0:
        raise ValueError("only the documented periodic mono/independent corner is supported")
    if max(c[k] for k in ("fast","body","engage","recover","rise","fall"))>1e-4:
        raise ValueError("reference prehistory is calibrated only for the fast corner")
    start=c["analysis_start"];n=c["analysis_frames"]
    x=np.fromfile(args.source/f"case-{args.case}.input.f32",dtype="<f4").reshape(-1,c["channels"])[start:,0].astype(float)
    y=np.fromfile(args.source/f"case-{args.case}.output.f32",dtype="<f4").reshape(-1,c["channels"])[start:,0].astype(float)
    rows=[];previous=None;previous_extrapolation=None
    for factor in (1,8,16,32,64,128,256,512,1024,2048,4096):
        path=args.references/f"case-{args.case}-factor-{factor}.delta.f64"
        if not path.exists():continue
        raw=np.fromfile(path,dtype="<f8")
        if len(raw)!=(n+512)*factor or not np.isfinite(raw).all():raise ValueError("truncated reference")
        delta=raw[256*factor:-256*factor]
        down=delta if factor==1 else resample(delta,n)
        result=x+down
        r={"factor":factor,"peak_difference_from_processor":float(np.max(np.abs(result-y))),
           "rms_difference_from_processor":float(np.sqrt(np.mean((result-y)**2))),
           "products":harmonic_metrics(result,[c["bin"],c["bin2"]])}
        if previous is not None:
            r["convergence_peak"]=float(np.max(np.abs(result-previous)))
            if factor>=16:
                # Cancel the first-order sample/hold integration bias. Report
                # convergence of extrapolated models separately from raw rates.
                extrapolation=richardson_doubling(result,previous,factor,rows[-1]["factor"])
                r["extrapolated_products"]=harmonic_metrics(extrapolation,[c["bin"],c["bin2"]])
                if previous_extrapolation is not None:
                    r["extrapolated_convergence_peak"]=float(np.max(np.abs(extrapolation-previous_extrapolation)))
                previous_extrapolation=extrapolation
        rows.append(r);previous=result
    if not rows or rows[0]["factor"]!=1 or rows[0]["peak_difference_from_processor"]>budgets["alias_reference_factor_one_absolute"]:
        raise ValueError("factor-one law/response calibration failed")
    output={"case":c,"reference":"analytic interpolation of fixed base-rate band; independent long-double controller; ideal periodic Fourier lowpass",
            "channel":0,"factors":rows,"budget_version":2,"converged":len(rows)>=3 and rows[-1].get("extrapolated_convergence_peak",1)<budgets["alias_extrapolated_convergence_absolute"]}
    path=args.references/f"case-{args.case}-analysis.json"
    path.write_text(json.dumps(output,indent=2,allow_nan=False)+"\n")
    for row in rows:print(row,flush=True)
    return 0 if output["converged"] else 1


if __name__=="__main__":raise SystemExit(main())
