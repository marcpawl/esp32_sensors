---
name: maintain-agents-md
description: Use when creating, updating, or reviewing AGENTS.md files to keep context lean, high-signal, and free of anti-patterns.
---

# AGENTS.md Authoring & Maintenance Rules

`AGENTS.md` is injected into context on every task. Keep it concise, actionable, and strictly focused on rules an agent cannot infer by reading the codebase.

## What NOT to Add to `AGENTS.md`

### 1. Exhaustive File-by-File Inventories
* **Do not** list or summarize every `.cpp`, `.hpp`, `.ts`, `.py`, or other standard source file in the repository.
* **Why:** File lists cause context bloat, burn tokens on every prompt, and go stale whenever files are renamed, split, or added. Agents can discover file purposes via file names, directory structures, and search tools.
* **Instead:** Summarize at the **top-level directory** level and mention only non-obvious entry points or files with special constraints (e.g., auto-generated files that must not be edited).

### 2. Full API References or Codebase Walkthroughs
* **Do not** paste class definitions, function signatures, or lengthy architectural essays.
* **Why:** Source code and headers are the single source of truth. Duplicating them in `AGENTS.md` creates drift and bloats context.
* **Instead:** Point the agent to existing docs (e.g., `docs/architecture.md`) or key header files to read on demand.

### 3. Generic Programming Advice & Standard Language Conventions
* **Do not** include universal best practices (e.g., "write clean code," "use RAII," "avoid memory leaks," "handle errors properly").
* **Why:** Models already know standard idioms. Generic rules dilute attention away from project-specific requirements.
* **Instead:** State only **non-standard** or **project-specific** rules (e.g., "Exceptions are disabled (`-fno-exceptions`); return `std::expected` for all fallible operations").

### 4. Secrets, Credentials, or Local Machine Paths
* **Do not** include API keys, tokens, internal passwords, or hardcoded local paths (e.g., `/Users/name/...`).
* **Why:** Security risk and breaks portability across developers and CI environments.

### 5. Deep Submodule Details in the Root File
* **Do not** crowd the root `AGENTS.md` with rules that only apply to one isolated folder or subsystem.
* **Instead:** Place scoped `AGENTS.md` files inside the relevant subdirectories so they load only when the agent works in that area.

## Quick Review Checklist
Before saving changes to `AGENTS.md`, verify every line against these three questions:
1. **Can the agent figure this out in one tool call?** (If yes, remove it.)
2. **Does this apply to most tasks in this directory?** (If no, move it to a subdirectory `AGENTS.md` or separate doc.)
3. **Is this still likely to be true six months from now?** (If no, remove it.)

