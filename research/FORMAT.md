# Research document format

A research document is a Markdown file in the directory of `research/` that fits it
([README.md](README.md)), named for its subject (`projects/digizoid-smartvektor.md`).
A compliance matrix follows its own format instead
([protocols/compliance/README.md](protocols/compliance/README.md)).

It opens with:

- **Observed:** the date, and the version, commit or revision of each source. A source
  tree is pinned to a commit, and every `file:line` cited from it is re-read at that
  commit before the document is committed. A web page that changes without versions is
  given with the date it was read and, where the site shows one, its "last updated"
  date;
- **Sources:** primary sources (specification, datasheet, source tree, issue), each with
  the location of what is cited (section, `file:line`, issue comment);
- **Reproduced:** no, or how, where and when (the probe or measurement program beside the
  document, its machine and load).

Then what the source says or what was measured, then what it implies for vtr: a
requirement (`design/requirements.md`), a decision record, a plan item or a test, each
linked. Quote sparingly; never copy code.

A claim not yet checked first-hand is a lead (`register.md`) and is never cited as the
justification in a decision record.

A path in backticks must exist (`tools/check-deps/docs_check.py` checks it); a proposed
file or directory is written as plain text ("a new hal/rp1"). So is a path in another
project, named with its project ("littlefs's tests/test_exhaustion.toml", "Linux's
tools/hv/"): docs_check takes any backticked path that starts like one of vtr's to be
vtr's.
