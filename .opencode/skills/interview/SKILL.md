---
name: interview
description: Interview the user before writing code or documents to establish
  the real goal and the core decision the work must drive, then split the work
  into small buckets and write a self-contained plan. Use at the start of a
  project or feature, or when the request is vague. The `plan_execution` skill
  delivers the plan once it is agreed.
---

# Skill: interview

Do not start coding or writing yet. Run an interview first, agree the brief,
write a plan that will deliver the work in small reviewed buckets.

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

## 3. Goal of the interview

A plan that is complete enough that another agent or user may review it to
make improvements. When the plan is settled, another agent of the user may
implement it with the `plan_execution` skill.

The implementing model may be lower capability — often cheaper — so the plan
must stand on its own. The reviewer and implementer may never see the
interview.

## 4. Split into buckets

Break the work into small, agile buckets. Each bucket must be:

- specific enough to be implemented from the plan alone;
- small enough to finish and review in one pass;
- independently verifiable, with a clear definition of done;
- ordered so that every bucket builds on the ones before it.

List the buckets in order with the outcome of each.

## 5. Write the plan

Write the plan only when the user asks. Finishing the interview is not by
itself a request to write it.


### 5.1 Where plans live

Plans are Markdown files in `doc/plans/`. A completed plan moves to
`doc/plans/archive/`, so the top-level directory holds only work in flight.

### 5.2 Naming

Name a plan `{date}{index}_{topic}.md`:

- `date` is `YYYYMMDD`;
- `index` is `A` for the first plan of the day, then `B`, `C`, `D`, and so
  on for later plans on the same day;
- `topic` is lowercase letters, digits, and underscores only, under 20
  characters.

Check `doc/plans/` and `doc/plans/archive/` for plans from that date before
choosing the index.

Example: `20261206A_config_sensors.md`.

### 5.3 Contents

- The goal and the core decision, in the agreed sentences.
- Buckets section
    - A pointer to the `plan_execution` skill
      (`.opencode/skills/plan_execution/SKILL.md`), which says how the
      buckets are implemented.
    - The ordered buckets as checkboxes, each with its definition of done.
- An empty `## Deviations` section at the end.

## 6 Reviews

A review revises the plan itself. Edit the plan in place before
implementation starts, and commit the change with the `git` skill.

Reviews done by agents should include in the git commit message
the trailer:

reviewed-by: <MODEL_NAME> <MODEL_VERSION>  <MODEL_LEVEL>

Leave the field blank where there is no applicable data.

Example: 

```
reviewed-by: Deepseek V3.1 Flash Free Low
```

