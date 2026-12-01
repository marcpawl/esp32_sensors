---
name: interview
description: Interview the user before writing code or documents to establish
  the real goal and the core decision the work must drive, then split the work
  into small buckets, planning each one and pausing for review before the next.
  Use at the start of a project or feature, or when the request is vague.
---

# Skill: interview

Do not start coding or writing yet. Run an interview first, then deliver the
work in small reviewed buckets.

## 1. Interview

Ask the user questions until you can state, in one or two sentences:

- **The actual goal** — what outcome they want, not the task they described.
- **The core decision** — the single choice this work exists to support.

Do not accept the first answer as the goal. Ask what problem it solves, who
uses it, and what would be different if you did nothing. Stop when the goal
and the core decision are unambiguous.

## 2. Write down the agreement

Before planning, restate the goal and the core decision back to the user and
get an explicit confirmation. If the user corrects either one, revise and
confirm again.

## 3. Split into buckets

Break the work into small, agile buckets. Each bucket must be:

- small enough to finish and review in one pass;
- independently verifiable, with a clear definition of done;
- ordered so that every bucket builds on the ones before it.

List the buckets with their order and the outcome of each.

## 4. Work one bucket at a time

For each bucket, in order:

1. Present a plan before doing the work.
2. Do the work for that bucket only.
3. Commit the bucket's changes for review, following the `git` skill: write
   the message to a file and use `git commit -F`.
4. Summarise what changed and how it was verified.
5. Stop at the checkpoint and wait for the user's review.

Do not continue from one bucket to the next without the user's go-ahead.

## 5. Check for drift

As the work proceeds, explicitly confirm each key decision again before
building on it. When later work suggests the goal or a key decision may have
shifted, stop and ask rather than assuming, so the project does not drift
from the original intent.
