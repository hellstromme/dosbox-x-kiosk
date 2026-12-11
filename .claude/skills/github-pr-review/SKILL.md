---
name: github-pr-review
description: Fetches, filters, replies to, and resolves GitHub PR review threads using the GitHub CLI (gh) with JSON payloads passed as files, immune to Windows/PowerShell quoting issues. Use whenever triaging or resolving PR comments on GitHub.
---

The full skill is `.agents/skills/github-pr-review/SKILL.md`. Read it first and follow it exactly. Its scripts live under `.agents/skills/github-pr-review/scripts/`; run them from the repo root.

Each entry in the resolve JSON is exactly `{"threadId", "body", "resolve"}`. To get a fresh CodeRabbit review before reading threads, use the `coderabbit-review` skill.
