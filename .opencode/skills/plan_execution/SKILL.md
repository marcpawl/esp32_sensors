---
name: plan_execution
description: How to deliver an approved plan from the `interview` skill, one
  bucket at a time. Use when the user names a plan in `doc/plans/` or asks to
  start, continue, or finish implementing one, and before changing the code
  or documents the plan covers.
---

# Skill: Plan Execution

Use this skill with the named plan. If no plan exists yet, run the
`interview` skill first. Use the `git` skill for the commit step.

## 1. Work one bucket at a time

For each bucket, in order:

1. Present a plan before doing the work.
2. Do the work for that bucket only.
3. Tick the bucket off in the plan, and make no other change to it.
4. Record any change under `## Deviations` (see below).
5. Commit the bucket's code and plan changes together for review, following
   the `git` skill: write the message to a file and use `git commit -F`.
6. Summarise what changed and how it was verified.
7. Stop at the checkpoint and wait for the user's review.

Do not continue from one bucket to the next without the user's go-ahead.

### Deviations

The plan is the agreement. Once implementation has started, append an entry
to `## Deviations` whenever the work or the plan moves away from it, with:

- the bucket;
- what changed;
- why it changed;
- how it was resolved.

Any edit to the buckets during implementation counts — adding, removing,
reordering, or rewording one — not only work that diverges as it runs.

## 2. Check for drift

As the work proceeds, confirm each key decision again before building on it.
When later work suggests the goal or a key decision may have shifted, stop
and ask rather than assuming, so the project does not drift from the
original intent.

## 3. Use one plan at a time

The user names the plan to work on; ask which one if they did not. Consume
only that plan. Every other plan is historical, and requirements do not move
from one plan into another.
