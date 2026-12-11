<#
.SYNOPSIS
    Pure helpers for coderabbit.ps1 (no gh calls): reply parsing and the review verdict.
    Dot-source it. Works under Windows PowerShell 5.1 and pwsh.
.DESCRIPTION
    CodeRabbit answers a "@coderabbitai review" / "@coderabbitai full review" comment with a
    command reply: an issue comment holding "CodeRabbit review command invocation", whose
    <summary> is "Action(s) performed" or "Action not completed". It writes the reply when it
    accepts the request ("Review triggered.") and edits it when the review is done ("Review
    finished."), so a reply's latest body and its updated_at are what count.
#>

$script:CrBotLogin = "coderabbitai[bot]"
$script:CrStaleMinutes = 30          # A request with no answer this long was dropped (PR #31)
$script:CrPendingStaleMinutes = 90   # A "Review triggered." reply never edited this long was dropped
$script:CrDefaultRateWait = [TimeSpan]::FromMinutes(15) # A rate-limit reply that gives no time
$script:CrNoticeMinutes = 10         # A walkthrough limit notice this soon after a request answers it

# A comment that asks for a review: its first line is the command.
function Test-CrTriggerComment([string]$Body) {
    $first = ($Body.TrimStart() -split "`r?`n", 2)[0]
    return [bool]($first -match '^@coderabbitai\s+(full\s+)?review\s*$')
}

# A reply to a review command (not a chat reply or the PR summary).
function Test-CrCommandReply([string]$Body) {
    return [bool]($Body -match 'CodeRabbit review command invocation')
}

# "18 minutes", "1 hour and 5 minutes", "1 minute and 35 seconds" -> TimeSpan (zero if none).
function ConvertTo-CrWaitSpan([string]$Text) {
    $seconds = 0
    foreach ($m in [regex]::Matches($Text, '(\d+)\s*(hour|minute|second)s?\b')) {
        $n = [int]$m.Groups[1].Value
        switch ($m.Groups[2].Value) {
            'hour'   { $seconds += $n * 3600 }
            'minute' { $seconds += $n * 60 }
            'second' { $seconds += $n }
        }
    }
    return [TimeSpan]::FromSeconds($seconds)
}

# Classifies a comment body. Outcome is one of:
#   NONE              not an answer to a review request
#   PENDING           accepted, review still running ("Review triggered.")
#   FINISHED          "Review finished." / "Full review finished."
#   RATE_LIMITED      "Review rate limited."; Wait is the time CodeRabbit gave (zero if none)
#   ALREADY_REVIEWED  "Already reviewed the last commit": nothing new; "full review" reruns it all
#   FAILED            any other "Action not completed"
#   UNKNOWN           a command reply in a shape this library does not know; read it
function Get-CrReplyOutcome([string]$Body) {
    $result = [pscustomobject]@{ Outcome = "NONE"; Wait = [TimeSpan]::Zero; Text = "" }
    $already = $Body -match 'auto-generated reply by CodeRabbit' -and $Body -match 'Already reviewed the last commit'
    # The walkthrough comment, edited with a "Review limit reached" block (PR #32: no reply was sent)
    $limitBlock = [regex]::Match($Body, '(?is)auto-generated comment: rate limited by coderabbit\.ai -->(.*?)<!-- end of auto-generated comment: rate limited')
    if (-not $already -and -not $limitBlock.Success -and -not (Test-CrCommandReply $Body)) { return $result }
    $source = if ($limitBlock.Success) { $limitBlock.Groups[1].Value } else { $Body }
    # Drop comments, tags, and the block's quote / heading / alert markers
    $text = $source -replace '<!--.*?-->', '' -replace '<[^>]+>', ' ' -replace '(?m)^\s*>\s?', '' -replace '\[!WARNING\]|#+\s', '' -replace '\s+', ' '
    $result.Text = $text.Trim()
    if ($already) {
        $result.Outcome = "ALREADY_REVIEWED"
    } elseif ($limitBlock.Success -or $Body -match 'rate limited') {
        $result.Outcome = "RATE_LIMITED"
        # Only the "available in ..." phrase: other text can hold durations (an effort estimate)
        $avail = [regex]::Match($text, '(?i)available in\s+([^.*]+)')
        if ($avail.Success) { $result.Wait = ConvertTo-CrWaitSpan $avail.Groups[1].Value }
    } elseif ($Body -match 'review finished') {
        $result.Outcome = "FINISHED"
    } elseif ($Body -match '<summary>\s*Action not completed') {
        $result.Outcome = "FAILED"
    } elseif ($Body -match 'review triggered|review in progress') {
        $result.Outcome = "PENDING"
    } else {
        $result.Outcome = "UNKNOWN"
    }
    return $result
}

# The review verdict for the PR head, from facts gathered by coderabbit.ps1 (all times UTC):
#   Now; Head (sha); HeadAt (optional: the head commit's time, used while it has no check run)
#   Trigger: the last review request { At; Body }, or $null
#   Replies: CodeRabbit answers in comment order { CreatedAt; UpdatedAt; Body }
#   Reviews: CodeRabbit reviews with a body { At; Commit }
#   Check:   CodeRabbit's check run on the head { Status; Conclusion; DoneAt }, or $null
# A request counts for the head only if it came after the head's check run finished (a push
# after a request needs its own request). Verdict:
#   IN_PROGRESS    the check runs, a "Review triggered." reply is not done, or a request for
#                  the head has no answer yet
#   REVIEWED       the head is reviewed (a review of it, a successful check, or a request for
#                  it answered "finished" / "already reviewed")
#   RATE_LIMITED   a request for the head hit the limit; AvailableAt says when it lifts
#   FAILED         a request for the head got "Action not completed" (or an unknown reply)
#   NO_ANSWER      a request for the head got no answer for CrStaleMinutes
#   NEEDS_TRIGGER  anything else: the head was skipped or never reviewed
function Resolve-CrState($F) {
    $r = [pscustomobject]@{
        Verdict = ""; Answer = "NONE"; AnswerText = ""; AnswerAt = $null; AvailableAt = $null
        ReviewedHead = $false; RequestForHead = $false; Running = $false
    }
    foreach ($rv in @($F.Reviews)) { if ($null -ne $rv -and $rv.Commit -eq $F.Head) { $r.ReviewedHead = $true } }

    # Replies marked FromSummary are limit notices in the walkthrough comment, which CodeRabbit
    # edits for many reasons: they only stand in for a missing reply, never mask a real one
    $real = @()
    $notices = @()
    foreach ($rp in @($F.Replies)) {
        if ($null -eq $rp) { continue }
        if ($rp.PSObject.Properties["FromSummary"] -and $rp.FromSummary) { $notices += $rp } else { $real += $rp }
    }
    $lastReply = $null
    foreach ($rp in $real) { $lastReply = $rp }
    # A "Review triggered." reply runs until edited, unless the head's review landed after it
    $headReviewedAfterReply = $false
    if ($lastReply) {
        foreach ($rv in @($F.Reviews)) {
            if ($null -ne $rv -and $rv.Commit -eq $F.Head -and $rv.At -ge $lastReply.CreatedAt) { $headReviewedAfterReply = $true }
        }
    }
    $runningReply = $lastReply -and -not $headReviewedAfterReply -and
                    (Get-CrReplyOutcome $lastReply.Body).Outcome -eq "PENDING" -and
                    ($F.Now - $lastReply.UpdatedAt).TotalMinutes -le $script:CrPendingStaleMinutes
    $checkRunning = $F.Check -and $F.Check.Status -ne "completed"
    $r.Running = [bool]($runningReply -or $checkRunning)

    # A request counts for the head only after the head's check run finished, or, before
    # CodeRabbit has created one, after the head commit (HeadAt) was made
    $T = $F.Trigger
    $since = $null
    if ($F.Check) { $since = $F.Check.DoneAt }
    elseif ($F.PSObject.Properties["HeadAt"]) { $since = $F.HeadAt }
    $r.RequestForHead = [bool]($T -and (-not $since -or $T.At -ge $since))
    if ($r.RequestForHead) {
        $reply = $null
        foreach ($rp in $real) { if ($rp.CreatedAt -ge $T.At) { $reply = $rp } }
        if (-not $reply) {
            # PR #32: the notice appeared 7 s after the request
            foreach ($rp in $notices) {
                if ($rp.CreatedAt -ge $T.At -and ($rp.CreatedAt - $T.At).TotalMinutes -le $script:CrNoticeMinutes) { $reply = $rp }
            }
        }
        $review = $null
        foreach ($rv in @($F.Reviews)) {
            if ($null -ne $rv -and $rv.Commit -eq $F.Head -and $rv.At -ge $T.At -and
                (-not $review -or $rv.At -gt $review.At)) { $review = $rv }
        }
        if ($reply) {
            $o = Get-CrReplyOutcome $reply.Body
            $r.Answer = $o.Outcome
            $r.AnswerText = $o.Text
            $r.AnswerAt = $reply.UpdatedAt
            if ($o.Outcome -eq "RATE_LIMITED") {
                $wait = if ($o.Wait -gt [TimeSpan]::Zero) { $o.Wait } else { $script:CrDefaultRateWait }
                $r.AvailableAt = $reply.UpdatedAt + $wait
            }
        }
        # A review of the head after the request answers it, whatever a reply or a later edit
        # of the walkthrough comment (which can keep an old limit block) says
        if ($review) {
            $r.Answer = "FINISHED"
            $r.AnswerText = "review of $($review.Commit)"
            $r.AnswerAt = $review.At
        }
    }

    if ($r.Running) {
        $r.Verdict = "IN_PROGRESS"
    } elseif ($r.RequestForHead) {
        switch ($r.Answer) {
            "RATE_LIMITED" { $r.Verdict = if ($r.AvailableAt -gt $F.Now) { "RATE_LIMITED" } else { "NEEDS_TRIGGER" } }
            "FINISHED" { $r.Verdict = "REVIEWED" }
            "ALREADY_REVIEWED" { $r.Verdict = "REVIEWED" }
            "FAILED" { $r.Verdict = "FAILED" }
            "UNKNOWN" { $r.Verdict = "FAILED" }
            default {
                # NONE, or a PENDING reply left unedited past CrPendingStaleMinutes
                $r.Verdict = if (($F.Now - $T.At).TotalMinutes -gt $script:CrStaleMinutes) { "NO_ANSWER" } else { "IN_PROGRESS" }
            }
        }
    } elseif ($r.ReviewedHead -or ($F.Check -and $F.Check.Conclusion -eq "success")) {
        $r.Verdict = "REVIEWED"
    } else {
        $r.Verdict = "NEEDS_TRIGGER"
    }
    return $r
}
