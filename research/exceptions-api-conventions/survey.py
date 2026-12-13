#!/usr/bin/env python3
"""The error-site survey behind ../exceptions-api-conventions.md.

    survey.py counts ROOT   one tab-separated row per component of libraries/ and hal/
    survey.py enums  ROOT   every error-like enum class in a public header, with its values

Counts are of regular-expression matches in a component's include/ and src/ (tests, fuzz
targets, benchmarks and examples excluded), so they size work; they are not a parse.
Columns: header mentions of an expected/result type; the same in src/; failure origins
(`std::unexpected(` or `return error::x`); propagation lines
(`return std::unexpected(r.error())`); std::optional in headers; VTR_ASSERT/panic sites;
co_await; task<; the error-like enum names.
"""
import pathlib
import re
import sys

SKIP = {"tests", "fuzz", "benchmarks", "examples"}
RES_HDR = re.compile(r"\b(?:std::expected<|io::result<|(?<![\w:])result<)")
ORIGIN = re.compile(r"std::unexpected\(|return\s+(?:io::)?error::\w+|return\s+\w*error::\w+;")
PROP = re.compile(r"return\s+std::unexpected\(\s*\w+(?:\.|->)error\(\)\s*\)")
ENUM_NAME = re.compile(
    r"enum\s+class\s+(\w*(?:error|status|errc|reject|reason|outcome|failure)\w*)", re.I)
ENUM_BODY = re.compile(
    r"enum\s+class\s+(\w*(?:error|status|errc|reject|reason|outcome|failure|code)\w*)"
    r"\s*(?::\s*[\w:]+)?\s*\{(.*?)\}", re.I | re.S)
ASSERT = re.compile(r"\bVTR_ASSERT\b|\bvtr::panic\(|\bpanic\(")
COAWAIT = re.compile(r"\bco_await\b")
TASK = re.compile(r"\btask<")
OPT = re.compile(r"std::optional<")


def components(root):
    for base in ("libraries", "hal"):
        for cm in sorted((root / base).rglob("CMakeLists.txt")):
            d = cm.parent
            if SKIP & set(d.relative_to(root).parts):
                continue
            if (d / "include").is_dir() or (d / "src").is_dir():
                yield d


def sources(d, sub):
    p = d / sub
    if not p.is_dir():
        return []
    return [f for f in p.rglob("*") if f.suffix in (".hpp", ".cpp", ".h", ".inc", ".ipp")]


def matches(files, rx):
    return sum(len(rx.findall(f.read_text(errors="replace"))) for f in files)


def counts(root):
    print("component\thdr_result\tsrc_result\torigins\tpropagation\thdr_optional"
          "\tpanics\tco_await\ttask\tenums")
    for d in components(root):
        hdr, src = sources(d, "include"), sources(d, "src")
        both = hdr + src
        names = sorted({m.group(1) for f in both
                        for m in ENUM_NAME.finditer(f.read_text(errors="replace"))})
        row = [str(d.relative_to(root)), matches(hdr, RES_HDR), matches(src, RES_HDR),
               matches(both, ORIGIN), matches(both, PROP), matches(hdr, OPT),
               matches(both, ASSERT), matches(both, COAWAIT), matches(both, TASK),
               ",".join(names)]
        print("\t".join(str(x) for x in row))


def enums(root):
    for base in ("libraries", "hal"):
        for f in sorted((root / base).rglob("*.hpp")):
            if SKIP & set(f.parts):
                continue
            for m in ENUM_BODY.finditer(f.read_text(errors="replace")):
                body = re.sub(r"//[^\n]*", "", m.group(2))
                names = [re.sub(r"\s*=.*", "", x).strip() for x in body.split(",")]
                print(f"{f.relative_to(root)}: {m.group(1)}: {' '.join(n for n in names if n)}")


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in ("counts", "enums"):
        sys.exit(__doc__)
    {"counts": counts, "enums": enums}[sys.argv[1]](pathlib.Path(sys.argv[2]))
