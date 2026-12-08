---
name: interview
description: Interview the user before writing code or documents to establish
  the real goal and the core decision the work must drive, then split the work
  into small buckets, writing a self-contained plan and pausing for review
  after each one. Use at the start of a project or feature, or when the
  request is vague.
---

# Skill: interview

Do not start coding or writing yet. Run an interview first, agree the brief,
write a plan, then deliver the work in small reviewed buckets.

## 1. Interview

Ask the user questions until you can state, in one or two sentences:

- **The actual goal** — the outcome they want, not the task they described.
- **The core decision** — the single choice this work exists to support.

Do not accept the first answer as the goal. Ask what problem it solves, who
uses it, and what would be different if you did nothing. Stop when the goal
and the core decision are unambiguous.

## 2. Agree the brief

Restate the goal and the core decision to the user and get an explicit
confirmation. If the user corrects either one, revise and confirm again.

Keep the two agreed sentences: they open the plan.

## 3. Split into buckets

Break the work into small, agile buckets. Each bucket must be:

- small enough to finish and review in one pass;
- independently verifiable, with a clear definition of done;
- ordered so that every bucket builds on the ones before it.

List the buckets in order with the outcome of each.

## 4. Write the plan

Write the plan only when the user asks. Finishing the interview is not by
itself a request to write it.

The plan must stand on its own. A different — often cheaper — model
implements it and may never see the interview, and the user may have another
model critique it first. Every bucket must be implementable from the file
alone.

### Where plans live

Plans are Markdown files in `doc/plans/`. A completed plan moves to
`doc/plans/archive/`, so the top-level directory holds only work in flight.

### Naming

Name a plan `{date}{index}_{topic}.md`:

- `date` is `YYYYMMDD`;
- `index` is `A` for the first plan of the day, then `B`, `C`, `D`, and so
  on for later plans on the same day;
- `topic` is lowercase letters, digits, and underscores only, under 20
  characters.

Check `doc/plans/` and `doc/plans/archive/` for plans from that date before
choosing the index.

Example: `20261206A_config_sensors.md`.

### Contents

- The goal and the core decision, in the agreed sentences.
- The ordered buckets as checkboxes, each with its definition of done.
- An empty `## Deviations` section at the end.

A critique revises the plan itself. Edit the plan in place before
implementation starts; `## Deviations` is only for drift once the buckets
are being implemented.

## 5. Work one bucket at a time

For each bucket, in order:

1. Present a plan before doing the work.
2. Do the work for that bucket only.
3. Tick the bucket off in the plan.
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

Commit plan edits with the bucket that caused them, so the drift is tracked
next to the code change.

## 6. Check for drift

As the work proceeds, confirm each key decision again before building on it.
When later work suggests the goal or a key decision may have shifted, stop
and ask rather than assuming, so the project does not drift from the
original intent.

## 7. Use one plan at a time

The user names the plan to work on; ask which one if they did not. Consume
only that plan. Every other plan is historical, and requirements do not move
from one plan into another.
