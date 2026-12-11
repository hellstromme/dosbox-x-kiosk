<#
.SYNOPSIS
    Checks, triggers and waits for CodeRabbit reviews on a GitHub PR.
.DESCRIPTION
    -Action Status   (default) Prints the PR head, CodeRabbit's check run on it, the last review
                     request and its answer, then "VERDICT: <v>" (see Resolve-CrState in
                     coderabbit-lib.ps1): REVIEWED, NEEDS_TRIGGER, IN_PROGRESS, RATE_LIMITED
                     (with AVAILABLE_AT), FAILED or NO_ANSWER. Exit 0.
    -Action Trigger  Posts "@coderabbitai review" ("full review" with -Full). Without -Force it
                     refuses on a closed PR (exit 2), while the limit holds (3) and while a
                     review runs (5). Exit 0 when posted.
    -Action Wait     Polls every -PollSeconds until the verdict is no longer IN_PROGRESS, for up
                     to -TimeoutMinutes. Exit: 0 REVIEWED, 3 RATE_LIMITED, 4 FAILED,
                     6 NEEDS_TRIGGER, 7 NO_ANSWER, 8 timed out (still IN_PROGRESS),
                     1 gh failed five times in a row (or posting the request failed).
    -Action Retry    Until the head is reviewed, up to -MaxAttempts requests: sleeps out a rate
                     limit, triggers when needed, waits (each wait has its own -TimeoutMinutes).
                     Already REVIEWED: exits 0 without posting. Exit codes as Wait, plus 2 for a
                     closed PR.
    Works under Windows PowerShell 5.1 and pwsh.
#>
param(
    [Parameter(Mandatory = $true)]
    [int]$Pr,
    [ValidateSet("Status", "Trigger", "Wait", "Retry")]
    [string]$Action = "Status",
    [switch]$Full,
    [switch]$Force,
    [int]$TimeoutMinutes = 40,
    [int]$PollSeconds = 30,
    [int]$MaxAttempts = 3,
    [string]$Owner = "",
    [string]$Repo = ""
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "../../github-pr-review/scripts/gh-graphql.ps1")
. (Join-Path $PSScriptRoot "coderabbit-lib.ps1")

$script:WaitExit = @{ REVIEWED = 0; RATE_LIMITED = 3; FAILED = 4; NEEDS_TRIGGER = 6; NO_ANSWER = 7 }

function Write-Line([string]$Text) { [Console]::Out.WriteLine($Text) }

function ConvertTo-Utc($Value) {
    if ($null -eq $Value -or "$Value" -eq "") { return $null }
    if ($Value -is [datetime]) { return $Value.ToUniversalTime() }
    $styles = [Globalization.DateTimeStyles]::AdjustToUniversal -bor [Globalization.DateTimeStyles]::AssumeUniversal
    return [datetime]::Parse([string]$Value, [Globalization.CultureInfo]::InvariantCulture, $styles)
}

function Format-Local($Utc) {
    if ($null -eq $Utc) { return "-" }
    return $Utc.ToLocalTime().ToString("yyyy-MM-dd HH:mm:ss")
}

# GET a REST path; every page, flattened into one array.
function Get-GhList([string]$Path) {
    $r = Invoke-GhCommand @("api", $Path, "--paginate", "--slurp")
    if ($r.ExitCode -ne 0) { throw "gh api $Path failed: $($r.Message)" }
    $items = @()
    foreach ($page in @($r.Output | ConvertFrom-Json)) { foreach ($i in @($page)) { if ($null -ne $i) { $items += $i } } }
    return ,$items
}

function Get-GhObject([string]$Path) {
    $r = Invoke-GhCommand @("api", $Path)
    if ($r.ExitCode -ne 0) { throw "gh api $Path failed: $($r.Message)" }
    return ($r.Output | ConvertFrom-Json)
}

# Reads the PR from GitHub and returns the facts plus Resolve-CrState's verdict.
function Get-CrState {
    $base = "repos/$Owner/$Repo"
    $pull = Get-GhObject "$base/pulls/$Pr"
    $head = [string]$pull.head.sha

    $trigger = $null
    $triggerBy = ""
    $replies = @()
    $paused = $false
    foreach ($c in (Get-GhList "$base/issues/$Pr/comments?per_page=100")) {
        $body = [string]$c.body
        if (Test-CrTriggerComment $body) {
            $trigger = [pscustomobject]@{ At = (ConvertTo-Utc $c.created_at); Body = $body }
            $triggerBy = [string]$c.user.login
        }
        if ($c.user.login -ne $script:CrBotLogin) { continue }
        if ((Get-CrReplyOutcome $body).Outcome -ne "NONE") {
            $created = ConvertTo-Utc $c.created_at
            $updated = ConvertTo-Utc $c.updated_at
            # The walkthrough comment is old; its rate-limit block dates from its last edit
            $fromSummary = [bool]($body -match 'summarize by coderabbit\.ai')
            if ($fromSummary) { $created = $updated }
            $replies += [pscustomobject]@{ CreatedAt = $created; UpdatedAt = $updated; Body = $body; FromSummary = $fromSummary }
        }
        # The walkthrough comment is edited in place; its current body says whether reviews are paused
        if ($body -match 'summarize by coderabbit\.ai') { $paused = [bool]($body -match 'review paused by coderabbit\.ai') }
    }

    # A reply in a thread is stored as a review with an empty body; a real review has a body
    $reviews = @()
    foreach ($rv in (Get-GhList "$base/pulls/$Pr/reviews?per_page=100")) {
        if ($rv.user.login -ne $script:CrBotLogin -or [string]::IsNullOrWhiteSpace([string]$rv.body)) { continue }
        $reviews += [pscustomobject]@{ At = (ConvertTo-Utc $rv.submitted_at); Commit = [string]$rv.commit_id }
    }

    $check = $null
    $checkTitle = ""
    foreach ($run in @((Get-GhObject "$base/commits/$head/check-runs?per_page=100").check_runs)) {
        if ($run.name -ne "CodeRabbit") { continue }
        $check = [pscustomobject]@{
            Status = [string]$run.status; Conclusion = [string]$run.conclusion
            StartedAt = (ConvertTo-Utc $run.started_at); DoneAt = (ConvertTo-Utc $run.completed_at)
        }
        $checkTitle = [string]$run.output.title
    }

    # Right after a push CodeRabbit has not created the head's check run yet; the commit time
    # then decides which requests can cover the head
    $headAt = $null
    if (-not $check) { $headAt = ConvertTo-Utc (Get-GhObject "$base/commits/$head").commit.committer.date }

    $facts = [pscustomobject]@{
        Now = [datetime]::UtcNow; Head = $head; HeadAt = $headAt; Trigger = $trigger
        Replies = @($replies | Sort-Object CreatedAt); Reviews = $reviews; Check = $check
    }
    return [pscustomobject]@{
        Facts = $facts; State = [string]$pull.state; TriggerBy = $triggerBy; CheckTitle = $checkTitle
        Paused = $paused; R = (Resolve-CrState $facts)
    }
}

function Write-CrState($S) {
    $F = $S.Facts
    $R = $S.R
    Write-Line "PR #$Pr ($($S.State)) head $($F.Head.Substring(0, 9))"
    if ($F.Check) {
        Write-Line "Check run on head: $($F.Check.Status)/$($F.Check.Conclusion) - $($S.CheckTitle)"
    } else {
        Write-Line "Check run on head: none"
    }
    Write-Line "CodeRabbit review of head: $(if ($R.ReviewedHead) { 'yes' } else { 'no' })"
    if ($F.Trigger) {
        # A requested review re-runs the head's check, so a check that started after the request
        # and succeeded is that request's answer (the verdict does not depend on this label)
        if ($R.RequestForHead) { $scope = "after the head's CodeRabbit check" }
        elseif (-not $F.Check) { $scope = "older than the head commit" }
        elseif ($F.Check.Conclusion -eq "success" -and $F.Check.StartedAt -and $F.Trigger.At -le $F.Check.StartedAt) {
            $scope = "answered by the head's CodeRabbit check, which it re-ran"
        }
        else { $scope = "older than the head's CodeRabbit check" }
        Write-Line "Last request: $(Format-Local $F.Trigger.At) '$($F.Trigger.Body.Trim())' by $($S.TriggerBy) ($scope)"
    } else {
        Write-Line "Last request: none"
    }
    if ($R.AnswerAt) {
        $text = $R.AnswerText
        if ($text.Length -gt 200) { $text = $text.Substring(0, 200) + " ..." }
        Write-Line "Answer: $(Format-Local $R.AnswerAt) $($R.Answer) $text"
    }
    if ($R.Answer -eq "ALREADY_REVIEWED") { Write-Line "Note: nothing new to review; '-Action Trigger -Full' re-reviews the whole changeset" }
    if ($S.Paused) { Write-Line "Automatic reviews: paused ('@coderabbitai resume' resumes them)" }
    Write-Line "VERDICT: $($R.Verdict)"
    if ($R.Verdict -eq "RATE_LIMITED") {
        $mins = [math]::Ceiling(($R.AvailableAt - [datetime]::UtcNow).TotalMinutes)
        Write-Line "AVAILABLE_AT: $(Format-Local $R.AvailableAt) (in $mins min)"
    }
}

# Get-CrState, retried: one failed gh call must not end a long background Wait or Retry.
# Returns $null after five failures in a row.
function Get-CrStateRetrying {
    for ($failures = 1; $failures -le 5; $failures++) {
        try {
            return Get-CrState
        } catch {
            [Console]::Error.WriteLine("[coderabbit-review] reading the PR failed ($failures of 5): $_")
            if ($failures -lt 5) { Start-Sleep -Seconds $PollSeconds }
        }
    }
    return $null
}

function Get-CrExitCode([string]$Verdict) {
    $code = $script:WaitExit[$Verdict]
    if ($null -eq $code) { return 1 }
    return $code
}

function Invoke-CrTrigger([bool]$Forced) {
    $S = Get-CrStateRetrying
    if ($null -eq $S) { return 1 }
    $refusal = $null
    if ($S.State -ne "open") { $refusal = @(2, "the PR is $($S.State)") }
    elseif ($S.R.Verdict -eq "RATE_LIMITED") { $refusal = @(3, "the review limit is reached; -Action Retry waits it out") }
    elseif ($S.R.Verdict -eq "IN_PROGRESS") { $refusal = @(5, "a review is running or a request is unanswered; -Action Wait") }
    if (-not $Forced -and $refusal) {
        Write-CrState $S
        Write-Line "NOT POSTED: $($refusal[1])"
        return $refusal[0]
    }
    $command = if ($Full) { "@coderabbitai full review" } else { "@coderabbitai review" }
    $r = Invoke-GhCommand @("pr", "comment", "$Pr", "--repo", "$Owner/$Repo", "--body", $command)
    if ($r.ExitCode -ne 0) {
        # It may still have been posted: Status shows the last request
        [Console]::Error.WriteLine("[coderabbit-review] gh pr comment failed: $($r.Message)")
        return 1
    }
    Write-Line "TRIGGERED: '$command' at $(Format-Local ([datetime]::UtcNow))"
    return 0
}

function Invoke-CrWait {
    $deadline = [datetime]::UtcNow.AddMinutes($TimeoutMinutes)
    $lastShown = ""
    while ($true) {
        $S = Get-CrStateRetrying
        if ($null -eq $S) { return 1 }
        if ($S.R.Verdict -ne "IN_PROGRESS") {
            Write-CrState $S
            if ($S.R.Verdict -eq "REVIEWED") {
                Write-Line "DONE: read the threads with .agents/skills/github-pr-review/scripts/fetch-pr-threads.ps1 -Pr $Pr"
            }
            return (Get-CrExitCode $S.R.Verdict)
        }
        $status = "waiting: running=$($S.R.Running), request for head=$($S.R.RequestForHead), answer=$($S.R.Answer)"
        if ($status -ne $lastShown) { Write-Line "$(Format-Local ([datetime]::UtcNow)) $status"; $lastShown = $status }
        if ([datetime]::UtcNow -ge $deadline) {
            Write-CrState $S
            Write-Line "TIMEOUT after $TimeoutMinutes min (still in progress)"
            return 8
        }
        Start-Sleep -Seconds $PollSeconds
    }
}

function Invoke-CrRetry {
    $posted = 0
    while ($true) {
        $S = Get-CrStateRetrying
        if ($null -eq $S) { return 1 }
        if ($S.State -ne "open") { Write-CrState $S; Write-Line "NOT POSTED: the PR is $($S.State)"; return 2 }
        # (if/elseif, not switch: "continue" inside a PowerShell switch does not reach the loop)
        $verdict = $S.R.Verdict
        if ($verdict -eq "REVIEWED") { Write-CrState $S; return 0 }
        if ($verdict -eq "FAILED") { Write-CrState $S; return 4 }
        if ($verdict -eq "IN_PROGRESS") {
            $w = Invoke-CrWait
            if ($w -ne 3 -and $w -ne 6 -and $w -ne 7) { return $w }
            continue
        }
        if ($verdict -eq "RATE_LIMITED") {
            # +60 s covers small clock skew between this machine and GitHub's timestamps
            $sleep = [math]::Max(0, [math]::Ceiling(($S.R.AvailableAt - [datetime]::UtcNow).TotalSeconds)) + 60
            Write-Line "Rate limited until $(Format-Local $S.R.AvailableAt); sleeping $([math]::Ceiling($sleep / 60)) min"
            Start-Sleep -Seconds $sleep
            continue
        }
        # NEEDS_TRIGGER or NO_ANSWER
        if ($posted -ge $MaxAttempts) {
            Write-CrState $S
            Write-Line "GAVE UP: $MaxAttempts requests posted, head still not reviewed"
            return (Get-CrExitCode $S.R.Verdict)
        }
        $t = Invoke-CrTrigger $false
        if ($t -eq 0) { $posted++ } elseif ($t -ne 3 -and $t -ne 5) { return $t }
    }
}

Enter-Utf8Output
try {
    Assert-GhAuth
    if ([string]::IsNullOrWhiteSpace($Owner) -or [string]::IsNullOrWhiteSpace($Repo)) {
        $remote = Invoke-NativeCommand "git" @("remote", "get-url", "origin")
        $remoteUrl = if ($remote.ExitCode -eq 0) { $remote.Output.Trim() } else { "" }
        if ($remoteUrl -match 'github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?/?$') {
            if ([string]::IsNullOrWhiteSpace($Owner)) { $Owner = $Matches[1] }
            if ([string]::IsNullOrWhiteSpace($Repo)) { $Repo = $Matches[2] }
        } else {
            [Console]::Error.WriteLine("[coderabbit-review] Could not infer owner/repo from origin. Pass -Owner and -Repo.")
            exit 1
        }
    }
    switch ($Action) {
        "Status" { Write-CrState (Get-CrState); $code = 0 }
        "Trigger" { $code = Invoke-CrTrigger ([bool]$Force) }
        "Wait" { $code = Invoke-CrWait }
        "Retry" { $code = Invoke-CrRetry }
    }
    exit $code
} finally {
    Exit-Utf8Output
}
