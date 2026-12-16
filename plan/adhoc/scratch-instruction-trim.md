# Scratch: instruction trim (cohesion and context-efficiency review)

Text-only. Baseline sizes recorded in the session scratchpad (wc -lw of
`git ls-files .claude CLAUDE.md`). Order: vtr-worker.md, CLAUDE.md, rules/*, skills/*,
.claude/README.md (plus the convention line). One commit per file or group. Strip
history, keep the instruction; dedupe into the file that loads when needed; verify kept
paths; docs_check and ci.sh deps; merge main before the report.
