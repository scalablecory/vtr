# Research record format

One file per record under the subdirectory that fits (`projects/`, `protocols/`,
`hardware/`, `community/`, `benchmarks/`, `failure-patterns/`), named `R-NNNN-short-title.md`.

```markdown
# R-NNNN: Title

- Status: lead | verified | rejected | superseded by R-NNNN
- Observed: YYYY-MM-DD
- Sources: primary source URLs with version, commit or revision; source location (file:line,
  section, issue comment)
- Reproduced: no | yes (how, where, when)

## Observation
What the source actually says or what was measured. Quote sparingly; never copy code.

## Requirement
The requirement this implies for vtr, or "none". Link it into design/requirements.md once
verified.

## Alternatives
How other projects handle it; what vtr could do.

## Verification
The test, fuzz target or benchmark that guards the requirement.

## Acceptance
Who accepted the record and when; the decision record it feeds, if any.
```

A record stays a `lead` until its source has been checked first-hand. Leads are never cited
as justification in decision records.
