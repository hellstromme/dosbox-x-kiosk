---
name: coderabbit-review
description: >-
  Checks, triggers and waits for CodeRabbit reviews on a GitHub PR, and retries once its review
  limit lifts. Use when asked to trigger a code review, after pushing fixes to a PR, before
  checking a PR for comments, or when CodeRabbit says a review was rate limited or skipped.
---

The full skill is `.agents/skills/coderabbit-review/SKILL.md`. Read it first and follow it exactly. Its scripts live under `.agents/skills/coderabbit-review/scripts/`; run them from the repo root.

Reading, replying to and resolving the review threads is the `github-pr-review` skill's job.
