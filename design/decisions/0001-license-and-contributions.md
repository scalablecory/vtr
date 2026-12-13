# 0001: License and contribution policy

- Status: accepted (license choice pending the project owner)
- Date: 2026-12-06
- Phase: 0
- Governs: `hal/`, `libraries/`, `platforms/`, `tools/`

## Context
Choosing a license is the owner's call and has legal consequences an implementer cannot
decide. Nothing in M1 depends on it, but the independent release criteria do.

## Alternatives
- Pick a permissive license now (MIT, Apache-2.0, or dual). Fast, but not ours to pick.
- Leave the repository unlicensed and block external contributions until the owner decides.

## Decision
The repository stays unlicensed ("all rights reserved") until the owner adds a `LICENSE`
file and amends this record. Until then:
- No external contributions are accepted.
- No third-party code is copied into the repository. Third-party development tools are used
  only as external programs or build-time downloads, never vendored (see 0008).
- Every library release is labeled experimental and unlicensed.

## Consequences
Library releases (independent release criteria) are blocked on this record being amended.
Recommendation to the owner, not a decision: Apache-2.0 OR MIT dual licensing is common for
systems libraries that want wide adoption and an explicit patent grant.

## Evidence
Owner instructions in CLAUDE.md and README ("Not yet chosen").
