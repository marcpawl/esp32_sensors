---
name: git
description: Commit and ship with `dev.py git ship`, or `git commit -F`
  when working by hand. Use whenever work is ready for review, before
  committing, or when a pull request must be opened or refreshed.
---

# Committing with git in this repository

## Finishing a task with `git ship`

`./scripts/dev.py git ship` replaces the separate commit, push, and `gh`
calls that finish a task. Use it unless the user asks for another workflow.

1. Run `./scripts/dev.py git ship --dry-run`. It is read-only and prints
   the branch, the `v0.1` branch point, the open pull request, every commit
   from the branch point, and which handover files exist.
2. Write the three files with the Write tool:
   - `.git/commit_msg.txt` — the commit message;
   - `.git/pr_title.txt` — a title derived only from the commits between
     the `v0.1` branch point and HEAD (the commits the dry run lists), not
     from the branch's full history;
   - `.git/pr_body.md` — a description under 100 words, drawn from those
     same commits.
   Do not add a `pull_request:` trailer: the command appends or rewrites it
   once the pull request exists.
3. Run `./scripts/dev.py git ship`. Success is one line:
   `git ship: ok (BRANCH -> v0.1, PR #N ready, SHA)`.

The command validates all three files before staging anything, fetches
`origin/v0.1`, and creates `devpy/<subject-slug>` when the current branch
is protected. It stages everything with `git add -A`, commits with `-F`,
and pushes. It then checks and repairs the merge settings, creates a draft
or updates the open pull request, appends the trailer, marks the request
ready, and deletes the handover files only after success.

The host half resolves `GH_TOKEN` (or `GITHUB_TOKEN`, or `gh auth token`)
and re-executes inside the container, so `git ship` needs no wrapper.

## Run git and gh in the container

Every `git` and `gh` command runs inside the dev container, not on the host.
The examples in this skill show the command itself; run it through
`./scripts/dev.py shell`:

```bash
./scripts/dev.py shell git status
./scripts/dev.py shell git commit -F .git/commit_msg.txt
./scripts/dev.py shell git push origin BRANCH
./scripts/dev.py shell gh pr view N
```

`dev.py shell` joins its arguments with spaces and does not quote them, so
an argument containing spaces splits into several words. Quote the whole
command as one argument when any value has spaces, and prefer a
`--body-file`/`-F` flag for long text. See `scripts/AGENTS.md`.

The host `gh` is 2.45.0, the Ubuntu package. That release asks for
`projectCards` when it loads a pull request, GitHub now rejects the whole
query because Projects (classic) is sunset, and `gh pr edit` fails on every
call (issue #90). The image ships `gh` 2.104.0, which no longer sends that
field. Upgrading the host copy is deliberately out of scope: the repository
already has one toolchain in the image, and a host install is a second copy
that drifts from it.

Credentials work differently for the two tools:

- `git push` uses the host `~/.ssh`, mounted read-only, so the key never
  enters the image and the host's `known_hosts` already trusts GitHub.
- `gh` is an API client and needs a token. The host stores it in the desktop
  keyring, which the container cannot read, so pass it in for the command:

  ```bash
  GH_TOKEN="$(gh auth token)" ./scripts/dev.py shell gh pr view N
  ```

  `gh auth token` runs on the host, where the keyring is reachable, and the
  `GH_TOKEN` passthrough in `docker/docker-compose.yml` carries the value
  into the container. Without it, `gh auth status` reports "The token in
  default is invalid" and every API call fails with HTTP 401.

`git ship` performs this token step itself. The `GH_TOKEN` wrapper above
is only for `git` and `gh` commands run by hand.

The container's `/tmp` is its own directory, not the host's. A file written
on the host under `/tmp` is invisible inside the container, so put scratch
files the container must read inside the repository (for example under
`.git/`), or create them in the container.

## Quality checks

Applicable quality checks should be run prior to pushing

There are no quality checks for .md files.
Skill cpp_qc is used for C++ and CMake changes.
Skill python_qc is used for C++ and CMake changes.

Ask if the quality checks should be applied after
changes have been made  when the user has asked
for a code change.


## Pre-push hook

A version-controlled pre-push hook lives at `.githooks/pre-push`. Activate
it with `./scripts/dev.py install-hooks`, which sets
`core.hooksPath=.githooks`.

For pushes to recognized GitHub remotes, the hook checks open pull requests
for pushed branches and disables auto-merge (`gh pr merge --disable-auto`)
when it is enabled. It is a safety gate: if the destination is GitHub and
any required `gh` interaction fails (missing `gh`, bad auth, API/JSON
error, or an unparseable GitHub remote), the hook blocks the push. Fix the
reported issue and retry.

`git ship` already supplies the token. For a manual push, pass the host's
token through compose. Without it the hook reports
`HTTP 401: Requires authentication` and blocks the push:

```bash
GH_TOKEN="$(gh auth token)" ./scripts/dev.py shell \
  "git push origin BRANCH"
```

`gh auth token` runs on the host, where the keyring is reachable; see
"Run git and gh in the container" above. The same wrapper is needed for
`gh` commands run by hand, but `git commit` and `git log` do not need it.

## One commit per task step

When a task is completed in several steps, create a **new commit for each
step** as it is finished. Do not use `git commit --amend` to fold a later step
into an earlier commit, even when the earlier commit has not been pushed.

- Each commit should leave the tree in a working state.
- The commit message should describe that step, not the whole task.
- Amend only when the user explicitly asks for it.

## Commit Message

`git ship` reads `.git/commit_msg.txt`. When committing by hand, **never
pass the message on the command line either**. Write it to a file and use
`-F`:

```bash
# 1. Write the message inside the repository, because the container's /tmp is
#    not the host's. Write it with the Write tool to `.git/commit_msg.txt`.
$EDITOR .git/commit_msg.txt

# 2. Commit in the container, reading the message from that file.
./scripts/dev.py shell git commit -F .git/commit_msg.txt

# 3. Remove the file.
rm .git/commit_msg.txt
```

`git ship` deletes the file after a successful run. For a manual commit,
remove it yourself.

Do not stop to ask for approval of the message. Commit with it; rewording
before a push is cheap, and the message does not need to be final first.

`git commit -m "<message>"` is **not** used, and neither is a bare `git commit`
(which opens an editor).

### Why a file, not `-m`

A bare `git commit` **hangs** without a TTY. `EDITOR=vim` is set in this
environment, so git opens vim, vim exits with

```
Vim: Error reading input, exiting...
error: There was a problem with the editor 'vim'.
Please supply the message using either -m or -F option.
```

and the commit never happens — usually only after the quality gates have
already run and timed out. Writing the file and passing `-F` removes the editor
from the loop entirely.

`-m` avoids the editor too, but it is the fragile option: the messages in this
repository contain backticks, apostrophes, `$`, `!`, and multi-paragraph
bodies. Each of those is a shell-quoting hazard, and one badly quoted character
silently mangles the message. A file has no quoting at all.

### Message content

Match the existing log. Look at it before writing:

```bash
git log --format='=== %h%n%B' -5
```

Shape:

- **Subject line**, imperative mood, no trailing period, **≤ 72 columns**
  (`Add pycodestyle gate and republish the dev image as 20261109b`).
- **Blank line**, then a body wrapped at **72–79 columns**. This repository
  wraps at 79; do not exceed it.
- Explain **why**, not just what — the diff already says what changed. Compare
  options considered and say why the chosen one won.
- Reference the specific files, functions and tests that carry the change.

Repository-specific wisdom worth carrying into the body when relevant:

- A behaviour change that a reader could reasonably "fix" back to the old way
  deserves the reason it was chosen (e.g. a new image tag rather than moving an
  existing one, because `docker-compose.yml` uses `pull_policy: missing`).
- Tests are named by class where it helps the reviewer find them.

## Pull Request Message

The merge commit is written by GitHub, not by the session, so the pull request
has to read the way the commit should before the merge button is pressed. Two
repository settings decide how much of the pull request reaches the commit
message:

- `merge_commit_title=PR_TITLE` — the commit subject becomes the pull request
  title plus its number, e.g.
  `Stop the on-target esp_timer tests building all of ESP-IDF (#88)`;
- `merge_commit_message=PR_BODY` — the pull request **description** becomes
  the commit body, starting on the third line.

GitHub calls this combination "Pull request title and description". Only three
combinations are accepted, and none of them keeps the older
`Merge pull request #N from OWNER/BRANCH` subject alongside a description:

- `PR_TITLE` + `PR_BODY` — title and description; what this repository uses;
- `PR_TITLE` + `BLANK` — title only;
- `MERGE_MESSAGE` + `PR_TITLE` — classic merge subject plus title, no
  description. That was the setting until 2026-11-16, which is why merge
  commit `8ac8725` carried only the title line.

`git ship` reads these settings and repairs them before opening the pull
request. A wrong value silently drops the description, so the check is part
of every ship. The commands below diagnose them by hand:

```bash
gh api repos/{owner}/{repo} \
  --jq '{merge_commit_title, merge_commit_message}'
# expect {"merge_commit_title":"PR_TITLE","merge_commit_message":"PR_BODY"}
```

Repair them if they differ:

```bash
gh api -X PATCH repos/{owner}/{repo} \
  -f merge_commit_title=PR_TITLE \
  -f merge_commit_message=PR_BODY
```

Give the pull request a title that is a complete commit subject: imperative
mood, no trailing period, ≤ 72 columns **including** the ` (#N)` that GitHub
appends.

### Writing the description

The description is the merge commit's body, so write it the way the body of a
commit is written in this repository, not the way a review comment is:

- derive it from the issue the pull request is bound to, when there is one;
  from the pull request summary; and from the commits between the `v0.1`
  branch point and HEAD — exactly the commits `git ship --dry-run` lists,
  never the branch's full history or commits already on `v0.1`;
- **under 100 words**, in one paragraph, describing what the commits solve
  rather than listing them;
- wrapped at **72–79 columns**, so the commit body matches the log;
- without a `pull_request:` trailer: `git ship` appends or rewrites it after
  the pull request exists, so the merge commit points at the diff, the
  review, and the issue it closes:

```
pull_request: https://github.com/OWNER/REPO/pull/N
```

### Applying the description by hand

`git ship` applies `.git/pr_body.md` itself, including the trailer. If a
pull request must be edited without shipping, write the description to
`.git/pr_body.md` and use `gh pr edit` **in the container**:

```bash
GH_TOKEN="$(gh auth token)" ./scripts/dev.py shell \
  gh pr edit N --body-file .git/pr_body.md
```

Use `--body-file`, not `--body`, so the shell never has to quote the
description. The file must be inside the repository, because the container
cannot see a host file under `/tmp`.

Do not fall back to `gh api -X PATCH repos/{owner}/{repo}/pulls/N`. That
detour existed only while the host `gh` 2.45.0 was in use: it cannot edit a
pull request because it still asks for the sunset `projectCards` field
(issue #90). The container's `gh` 2.104.0 makes the same call without it, so
`gh pr edit` is the command again.

## Pull requests that change only guidance

When a pull request changes nothing but agent guidance, the CI checks can be
skipped:

- `AGENTS.md` files;
- skill files under `.opencode/skills/`.

Do not wait for the checks before asking for review. A single change to
source, a `CMakeLists.txt`, or `scripts/` means the checks run as usual.

## Branches

### Protected branches

Branches whose names match `v[0-9]+.[0-9]+(\.[0-9]+)?` are **protected**.
Do not remove them, either locally or remotely.

### Stale branches

A **stale branch** is an unprotected branch that:

- is not the current branch; and
- has no uncommitted changes in the working tree.

### Deleting stale branches

When asked to delete stale branches:

1. Gather the branches that qualify as stale.
2. Present the list for confirmation before deleting anything.
3. Delete only the branches the user confirms.
