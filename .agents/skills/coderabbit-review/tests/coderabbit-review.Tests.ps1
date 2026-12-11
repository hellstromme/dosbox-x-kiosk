<#
.SYNOPSIS
    Offline tests for the CodeRabbit reply parsing in scripts/coderabbit-lib.ps1.
.DESCRIPTION
    The sample bodies are CodeRabbit's own replies from this repository's PRs. Run under both
    shells after changing the library:
        powershell -ExecutionPolicy Bypass -File .agents/skills/coderabbit-review/tests/coderabbit-review.Tests.ps1
        pwsh -File .agents/skills/coderabbit-review/tests/coderabbit-review.Tests.ps1
    Exits 0 when every check passes, 1 otherwise.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "../scripts/coderabbit-lib.ps1")
$script:failures = 0

function Assert-Equal($Expected, $Actual, [string]$Message) {
    if ("$Expected" -eq "$Actual") {
        Write-Host "  PASS  $Message" -ForegroundColor Green
    } else {
        Write-Host "  FAIL  $Message (expected '$Expected', got '$Actual')" -ForegroundColor Red
        $script:failures++
    }
}

function New-CommandReply([string]$Summary, [string]$Text) {
    return "<!-- coderabbit-ai-generated:v1 -->`n`n<!-- This is an auto-generated reply by CodeRabbit -->`n" +
           "<!-- CodeRabbit review command invocation: v2:d3dba0f5 -->`n<details>`n<summary>$Summary</summary>`n" +
           "<dl>`n<dd>`n<br>`n`n$Text`n`n</dd>`n</dl>`n</details>"
}

$rateLimited = New-CommandReply "Action not completed" ("Review rate limited.`n`n---`n`nYour included review limit is currently " +
    "reached under our [Fair Usage Limits Policy](https://docs.coderabbit.ai/management/rate-limits#fair-usage-limits-policy). " +
    "This review may still proceed through usage-based billing if eligible. Your next included review will be available in 18 minutes.")
$finished = New-CommandReply "Action performed" ("Review finished.`n`n> Note: CodeRabbit is an incremental review system and does " +
    "not re-review already reviewed commits. This command is applicable only when automatic reviews are paused.")
$fullFinished = New-CommandReply "Action performed" "Full review finished."
$triggered = New-CommandReply "Actions performed" "Review triggered."
$otherFailure = New-CommandReply "Action not completed" "Unable to review: the pull request is closed."

Write-Host "Reply outcomes"
Assert-Equal "RATE_LIMITED" (Get-CrReplyOutcome $rateLimited).Outcome "rate-limited reply"
Assert-Equal 18 (Get-CrReplyOutcome $rateLimited).Wait.TotalMinutes "rate-limited reply carries its 18-minute wait"
Assert-Equal "FINISHED" (Get-CrReplyOutcome $finished).Outcome "incremental review finished"
Assert-Equal "FINISHED" (Get-CrReplyOutcome $fullFinished).Outcome "full review finished"
Assert-Equal "PENDING" (Get-CrReplyOutcome $triggered).Outcome "acknowledged, still running"
Assert-Equal "FAILED" (Get-CrReplyOutcome $otherFailure).Outcome "other 'Action not completed'"
Assert-Equal "NONE" (Get-CrReplyOutcome "@hellstromme Thanks for fixing this.").Outcome "a chat reply is not a command reply"
$already = "<!-- coderabbit-ai-generated:v1 -->`n`n<!-- This is an auto-generated reply by CodeRabbit -->`n" +
           "Already reviewed the last commit. Use ``@coderabbitai full review`` to rerun a review of the entire changeset."
Assert-Equal "ALREADY_REVIEWED" (Get-CrReplyOutcome $already).Outcome "'Already reviewed the last commit' answers a request"
$chat = "<!-- This is an auto-generated reply by CodeRabbit -->`n> [!TIP]`n> For best results, initiate chat on the files or code changes."
Assert-Equal "NONE" (Get-CrReplyOutcome $chat).Outcome "a CodeRabbit chat answer is not a command reply"

# PR #32, 16:58: no reply; the walkthrough comment was edited with a rate-limit block. The same
# comment also holds "~60 minutes" (review effort), which is not the wait.
$summaryLimited = "<!-- coderabbit-ai-generated:v1 -->`n<!-- This is an auto-generated comment: summarize by coderabbit.ai -->`n" +
    "<!-- This is an auto-generated comment: rate limited by coderabbit.ai -->`n> [!WARNING]`n> ## Review limit reached`n>`n" +
    "> You've used all free OSS reviews for now. Wait for the free limit to reset to keep reviewing this public repository.`n>`n" +
    "> **Next included review available in 38 minutes.**`n<!-- end of auto-generated comment: rate limited by coderabbit.ai -->`n" +
    "**Estimated code review effort:** 4 (Complex) | ~60 minutes"
Assert-Equal "RATE_LIMITED" (Get-CrReplyOutcome $summaryLimited).Outcome "rate-limit block in the walkthrough comment"
Assert-Equal 38 (Get-CrReplyOutcome $summaryLimited).Wait.TotalMinutes "its wait is the 'available in' time, not the effort estimate"
$summaryPlain = "<!-- This is an auto-generated comment: summarize by coderabbit.ai -->`n**Estimated code review effort:** 4 | ~60 minutes"
Assert-Equal "NONE" (Get-CrReplyOutcome $summaryPlain).Outcome "a walkthrough without the block is not an answer"

Write-Host "Wait spans"
Assert-Equal 18 (ConvertTo-CrWaitSpan "available in 18 minutes").TotalMinutes "minutes"
Assert-Equal 1 (ConvertTo-CrWaitSpan "available in 1 minute").TotalMinutes "one minute"
Assert-Equal 65 (ConvertTo-CrWaitSpan "available in 1 hour and 5 minutes").TotalMinutes "hours and minutes"
Assert-Equal 95 (ConvertTo-CrWaitSpan "wait 1 minute and 35 seconds before").TotalSeconds "minutes and seconds"
Assert-Equal 0 (ConvertTo-CrWaitSpan "no time given").TotalSeconds "no time: zero"

Write-Host "Trigger comments"
Assert-Equal $true (Test-CrTriggerComment "@coderabbitai review") "review"
Assert-Equal $true (Test-CrTriggerComment "  @coderabbitai full review`n") "full review"
Assert-Equal $false (Test-CrTriggerComment "@coderabbitai resume") "resume is not a review trigger"
Assert-Equal $false (Test-CrTriggerComment "Thanks @coderabbitai review was useful") "mention mid-sentence"

Assert-Equal $true (Test-CrTriggerComment "@coderabbitai review`nPlease look at the overlay change.") "command on the first line, more text after"

Write-Host "Verdicts"
$t0 = [datetime]::SpecifyKind([datetime]"2026-12-11T10:00:00", [DateTimeKind]::Utc)
function At([int]$Minutes) { return $t0.AddMinutes($Minutes) }
function Facts($Now, $Trigger, $Replies, $Reviews, $Check) {
    return [pscustomobject]@{ Now = $Now; Head = "H2"; Trigger = $Trigger; Replies = @($Replies); Reviews = @($Reviews); Check = $Check }
}
function Req([int]$M) { return [pscustomobject]@{ At = (At $M); Body = "@coderabbitai review" } }
function Rep([int]$C, [int]$U, [string]$Body) { return [pscustomobject]@{ CreatedAt = (At $C); UpdatedAt = (At $U); Body = $Body } }
function Rev([int]$M, [string]$Commit) { return [pscustomobject]@{ At = (At $M); Commit = $Commit } }
function Skipped([int]$M) { return [pscustomobject]@{ Status = "completed"; Conclusion = "skipped"; DoneAt = (At $M) } }

# Pushed H2 (skipped at 0), requested at 1, answered "finished" at 9 -> reviewed
$v = Resolve-CrState (Facts (At 10) (Req 1) @((Rep 1 9 $finished)) @((Rev 9 "H2")) (Skipped 0))
Assert-Equal "REVIEWED" $v.Verdict "request after the push, finished"
# Same, before the first reply (Trigger then Wait racing CodeRabbit)
$v = Resolve-CrState (Facts (At 2) (Req 1) @() @() (Skipped 0))
Assert-Equal "IN_PROGRESS" $v.Verdict "request with no answer yet"
# Accepted, still running
$v = Resolve-CrState (Facts (At 5) (Req 1) @((Rep 1 1 $triggered)) @() (Skipped 0))
Assert-Equal "IN_PROGRESS" $v.Verdict "'Review triggered.' not yet edited"
# A long full review: still running after 45 min, not given up
$v = Resolve-CrState (Facts (At 46) (Req 1) @((Rep 1 1 $triggered)) @() (Skipped 0))
Assert-Equal "IN_PROGRESS" $v.Verdict "a review still running after 45 min"
# Review requested on H1 at 0; H2 pushed (skipped at 5) while it ran; finished at 12 on H1
$v = Resolve-CrState (Facts (At 6) (Req 0) @((Rep 0 0 $triggered)) @() (Skipped 5))
Assert-Equal "IN_PROGRESS" $v.Verdict "push during a review: wait for the running review first"
$v = Resolve-CrState (Facts (At 13) (Req 0) @((Rep 0 12 $finished)) @((Rev 12 "H1")) (Skipped 5))
Assert-Equal "NEEDS_TRIGGER" $v.Verdict "push during a review: the old review does not cover the new head"
# Rate limited at 2 with 18 minutes; before and after the limit lifts
$v = Resolve-CrState (Facts (At 3) (Req 1) @((Rep 2 2 $rateLimited)) @() (Skipped 0))
Assert-Equal "RATE_LIMITED" $v.Verdict "rate limited"
Assert-Equal (At 20) $v.AvailableAt "available 18 minutes after the reply"
$v = Resolve-CrState (Facts (At 21) (Req 1) @((Rep 2 2 $rateLimited)) @() (Skipped 0))
Assert-Equal "NEEDS_TRIGGER" $v.Verdict "the limit has lifted: trigger again"
# A rate-limit reply without a time still waits (default 15 min)
$noTime = New-CommandReply "Action not completed" "Review rate limited."
$v = Resolve-CrState (Facts (At 3) (Req 1) @((Rep 2 2 $noTime)) @() (Skipped 0))
Assert-Equal "RATE_LIMITED" $v.Verdict "rate limited with no time given"
# PR #31: request answered by the review alone, then "Already reviewed"
$v = Resolve-CrState (Facts (At 20) (Req 1) @((Rep 17 17 $already)) @((Rev 14 "H2")) (Skipped 0))
Assert-Equal "REVIEWED" $v.Verdict "answered by a review, then 'already reviewed'"
# PR #31 09:22: a request nobody answered
$v = Resolve-CrState (Facts (At 40) (Req 1) @() @() (Skipped 0))
Assert-Equal "NO_ANSWER" $v.Verdict "a request with no answer for 39 min"
# Another "Action not completed"
$v = Resolve-CrState (Facts (At 3) (Req 1) @((Rep 2 2 $otherFailure)) @() (Skipped 0))
Assert-Equal "FAILED" $v.Verdict "action not completed"
# No request since the push; the check skipped the head
$v = Resolve-CrState (Facts (At 3) (Req -10) @((Rep -10 -2 $finished)) @((Rev -2 "H1")) (Skipped 0))
Assert-Equal "NEEDS_TRIGGER" $v.Verdict "an old request does not cover a new push"
# Automatic review of a new PR
$ok = [pscustomobject]@{ Status = "completed"; Conclusion = "success"; DoneAt = (At 5) }
$v = Resolve-CrState (Facts (At 6) $null @() @((Rev 5 "H2")) $ok)
Assert-Equal "REVIEWED" $v.Verdict "automatic review of the head"
# Pushed H2 at 0; CodeRabbit has not created its check run yet. The old request (-10) was
# answered for H1, so it says nothing about H2.
$noCheck = Facts (At 1) (Req -10) @((Rep -10 -2 $finished)) @((Rev -2 "H1")) $null
$noCheck | Add-Member -NotePropertyName HeadAt -NotePropertyValue (At 0)
Assert-Equal "NEEDS_TRIGGER" (Resolve-CrState $noCheck).Verdict "no check run yet: an old request does not cover the new head"
# The automatic review of H1 lands after a request for H2: it is not H2's review
$v = Resolve-CrState (Facts (At 9) (Req 6) @() @((Rev 8 "H1")) (Skipped 5))
Assert-Equal "IN_PROGRESS" $v.Verdict "a review of an older commit does not answer the head's request"
# A "Review triggered." reply left unedited after the head's review landed is not running
$v = Resolve-CrState (Facts (At 30) (Req 1) @((Rep 1 1 $triggered)) @((Rev 9 "H2")) (Skipped 0))
Assert-Equal "REVIEWED" $v.Verdict "unedited 'Review triggered.' after the head's review"
# The walkthrough is edited after the head's review and still carries an old limit block
$v = Resolve-CrState (Facts (At 30) (Req 1) @((Rep 20 20 $summaryLimited)) @((Rev 12 "H2")) (Skipped 0))
Assert-Equal "REVIEWED" $v.Verdict "a review of the head after the request outranks a later limit notice"
# Walkthrough limit notices (FromSummary) only stand in for a missing reply
function SumRep([int]$M) { $s = Rep $M $M $summaryLimited; $s | Add-Member -NotePropertyName FromSummary -NotePropertyValue $true; return $s }
$v = Resolve-CrState (Facts (At 2) (Req 1) @((SumRep 1)) @() (Skipped 0))
Assert-Equal "RATE_LIMITED" $v.Verdict "limit notice in the walkthrough, no reply"
$v = Resolve-CrState (Facts (At 5) (Req 1) @((Rep 2 2 $triggered), (SumRep 3)) @() (Skipped 0))
Assert-Equal "IN_PROGRESS" $v.Verdict "a running reply is not masked by a later walkthrough edit"
$v = Resolve-CrState (Facts (At 5) (Req 1) @((Rep 2 2 $otherFailure), (SumRep 3)) @() (Skipped 0))
Assert-Equal "FAILED" $v.Verdict "a real reply outranks a walkthrough limit notice"
$v = Resolve-CrState (Facts (At 50) (Req 1) @((SumRep 40)) @() (Skipped 0))
Assert-Equal "NO_ANSWER" $v.Verdict "a walkthrough edit long after the request is not its answer"
$running = [pscustomobject]@{ Status = "in_progress"; Conclusion = $null; DoneAt = $null }
$v = Resolve-CrState (Facts (At 1) $null @() @() $running)
Assert-Equal "IN_PROGRESS" $v.Verdict "check run in progress"

if ($script:failures -gt 0) {
    Write-Host "$($script:failures) check(s) failed" -ForegroundColor Red
    exit 1
}
Write-Host "All checks passed" -ForegroundColor Green
exit 0
