---
name: coderabbit-review
description: >-
  Checks, triggers and waits for CodeRabbit reviews on a GitHub PR, and retries once its review
  limit lifts. Use when asked to trigger a code review, after pushing fixes to a PR, before
  checking a PR for comments, or when CodeRabbit says a review was rate limited or skipped.
---

# CodeRabbit review

One script, run from the repo root under Windows PowerShell 5.1 or `pwsh`:

```powershell
powershell -ExecutionPolicy Bypass -File .agents/skills/coderabbit-review/scripts/coderabbit.ps1 -Pr <n> -Action <Status|Trigger|Wait|Retry>
```

It finds the repo from `origin` and only reads the PR, apart from posting the request comment. Replying to and resolving threads is `github-pr-review`'s job.

## Why a trigger is needed

On this repo CodeRabbit reviews a PR once, when it opens. Every later push gets the check result "Review skipped: manual review required for this OSS repository", so a fix push stays unreviewed until someone posts `@coderabbitai review`. CodeRabbit answers on the PR conversation:

- a command reply, written as "Review triggered." when it accepts and edited to "Review finished." when done (incremental reviews took 6–15 min);
- "Review rate limited. … Your next included review will be available in N minutes." Nothing is reviewed;
- the same limit with no reply: a "Review limit reached … Next included review available in N minutes" block added to its walkthrough comment (PR #32);
- "Already reviewed the last commit": nothing new since its last review;
- sometimes no reply, only the review: it may also re-run the head's CodeRabbit check (in progress, then success; PR #32);
- once (PR #31), nothing at all.

The script reads all of these into one verdict. A request counts for the head only if it came after the head's CodeRabbit check: a push made during a review needs its own request. A check that re-runs to success after a request is that request's answer, and the head counts as reviewed.

## The loop

1. **Status**: `-Action Status` prints the head, the CodeRabbit check on it, the last request and its answer, then `VERDICT:`
   - `REVIEWED`: go to step 4.
   - `NEEDS_TRIGGER`, `NO_ANSWER` (a request unanswered for 30 min): step 2.
   - `IN_PROGRESS`: a review is running or a request awaits its answer; step 3.
   - `RATE_LIMITED`: `AVAILABLE_AT` gives the local time the limit lifts; step 5.
   - `FAILED`: "Action not completed" for another reason; show the user the printed answer.
2. **Trigger**: `-Action Trigger` posts `@coderabbitai review` (new commits only). `-Full` posts `@coderabbitai full review` (the whole changeset): use it after a rebase or force-push, or when the answer was "Already reviewed" and a re-review is wanted. It refuses a closed PR (exit 2), a reached limit (3) and a running review (5); `-Force` overrides, for when the user asks.
3. **Wait**: `-Action Wait` polls every 30 s for up to 40 min. Run it as a background command: a review outlasts a foreground call. It exits when the verdict leaves `IN_PROGRESS`:

   | Exit | Verdict | Next |
   |---|---|---|
   | 0 | `REVIEWED` | step 4 |
   | 3 | `RATE_LIMITED` | step 5 |
   | 4 | `FAILED` | show the user the answer |
   | 6 | `NEEDS_TRIGGER` | no request covers the head (it changed, or none was posted): step 2 |
   | 7 | `NO_ANSWER` | step 2, once; a second silence goes to the user |
   | 8 | still `IN_PROGRESS` after the timeout | Status, then Wait again; a review is still running, so do not post another request |
   | 1 | `gh` failed five times in a row, or posting a request failed | report the printed error; Status shows whether the request went out |

4. **Read the review** with `github-pr-review`'s `fetch-pr-threads.ps1 -Pr <n>`: the unresolved threads, and CodeRabbit replies in resolved threads newer than the last push (it pushes back inside threads it resolved).
5. **Rate limited**: tell the user when the limit lifts, then run `-Action Retry` as a background command. It sleeps until `AVAILABLE_AT` plus a minute, triggers, waits, and loops until the head is reviewed or it has posted `-MaxAttempts` (3) requests; exit codes as Wait. Each wait inside it has its own 40-min timeout, so a Retry can run for hours. CodeRabbit's reply says the review "may still proceed through usage-based billing": billing is the user's call, so the loop waits instead.

The loop is done when the verdict is `REVIEWED` and every thread from step 4 is answered.

## Other states

- **Automatic reviews paused** (Status prints it): `@coderabbitai resume` restores them. Ask the user first: it changes how the PR is reviewed from then on.
- A merged or closed PR still reports a verdict; Trigger and Retry leave it alone.

## Tests

`tests/coderabbit-review.Tests.ps1` checks `scripts/coderabbit-lib.ps1` offline: reply parsing against CodeRabbit's real reply texts, and the verdict for request timelines seen on this repo. Run it under both shells after changing the library, and add a case for any CodeRabbit answer the library reports as `UNKNOWN`:

```powershell
powershell -ExecutionPolicy Bypass -File .agents/skills/coderabbit-review/tests/coderabbit-review.Tests.ps1
pwsh -File .agents/skills/coderabbit-review/tests/coderabbit-review.Tests.ps1
```
