# Tools

Requests for tools: what the self-reviews and reviews found missing or misleading in
`tools/`, one item per request with the session that filed it. Like
[upkeep.md](upkeep.md), the list belongs to no phase and gates no milestone; an item is
done in a commit of its own when a light slot is idle. Each bucket has a file of its own,
and what is done is in [plan/done/tools.md](done/tools.md)
(`tools/plan.py settle plan/tools/e-ci.md --write` moves it there).

A new request goes into the file of the bucket that it fits, as `N-new`; the lead numbers
it at the merge, with the next free id. The Windows PC's sessions number theirs from 60 up
in every bucket (E60, J60), every other session below 60. Requests that ask for the same
thing are one item, with every source named, "(from the X self-review, DATE; also Y,
DATE)", and the strongest evidence that any gave. One found overtaken is ticked
"obsolete: <why>". An item marked "Held" waits on files that another worker is changing.

A batch takes related items of one or two buckets, first what saves the most worker time
by the requests' own numbers. Of the priority list of 2026-12-23 two are left: E2 and B4.

| Bucket | What it is about |
|---|---|
| [A](tools/a-mutate.md) | mutate.py and mutation specs |
| [B](tools/b-check.md) | check.py test, build and list |
| [C](tools/c-gate.md) | check.py gate and lint |
| [D](tools/d-footprint.md) | footprint.py and image sizes |
| [E](tools/e-ci.md) | ci.sh, tiers and the deps stage |
| [F](tools/f-plan.md) | plan.py, indexes.py, decisions.py and adhoc.py |
| [G](tools/g-docs.md) | Docs, release and source checks |
| [H](tools/h-perf.md) | Perf, bench and the lock |
| [I](tools/i-fuzz.md) | Fuzz |
| [J](tools/j-lab.md) | QEMU, netns, lab and interop scripts |
| [K](tools/k-pictures.md) | README image and screenshots |
| [L](tools/l-sessions.md) | Sessions, logs and waits |
| [M](tools/m-cmake.md) | CMake helpers, test labels and `cmake_tests.py` |
| [N](tools/n-other.md) | Other tools |
| [O](tools/o-not-tools.md) | Not tool work: rules, skills, briefs and code filed here, for the lead |
