# Stress-run one or more test-erlang cases with a per-run wall-clock timeout.
# Detects hangs (kill after TimeoutSec) and non-zero / missing-Success exits.
#
# Example (prime_smp hang hunt after SMP wake fix):
#   powershell -ExecutionPolicy Bypass -File tools/dev\stress-test-erlang.ps1 `
#     -BuildDir build-win -Tests prime_smp -Iterations 1000 -TimeoutSec 10
#
# Default Config looks for tests\test-erlang.exe under BuildDir (CMake default).

[CmdletBinding()]
param(
    [string]$BuildDir = "build-win",
    [string[]]$Tests = @("prime_smp"),
    [int]$Iterations = 1000,
    [int]$TimeoutSec = 10,
    [string]$TestExe = ""
)

$ErrorActionPreference = "Stop"

if (-not [System.IO.Path]::IsPathRooted($BuildDir)) {
    $BuildDir = Join-Path (Get-Location) $BuildDir
}
$BuildDir = (Resolve-Path $BuildDir).Path

if ([string]::IsNullOrWhiteSpace($TestExe)) {
    $candidates = @(
        (Join-Path $BuildDir "tests\test-erlang.exe"),
        (Join-Path $BuildDir "test-erlang.exe")
    )
    $TestExe = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $TestExe) {
        throw "test-erlang.exe not found under $BuildDir (tried tests\ and root)."
    }
}
$TestExe = (Resolve-Path $TestExe).Path
$argsList = ($Tests -join " ")

Write-Host "exe=$TestExe"
Write-Host "cwd=$BuildDir"
Write-Host "tests=$argsList iterations=$Iterations timeout_sec=$TimeoutSec"
Write-Host ""

$pass = 0
$fail = 0
$hang = 0
$errors = New-Object System.Collections.Generic.List[string]
$maxMs = 0
$minMs = [int]::MaxValue
$sumMs = 0L
$swTotal = [System.Diagnostics.Stopwatch]::StartNew()

function Unregister-ProcEvents([System.Management.Automation.PSEventJob[]]$jobs) {
    foreach ($j in $jobs) {
        if ($null -eq $j) { continue }
        Unregister-Event -SourceIdentifier $j.Name -ErrorAction SilentlyContinue
        Remove-Job -Job $j -Force -ErrorAction SilentlyContinue
    }
}

for ($i = 1; $i -le $Iterations; $i++) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $TestExe
    $psi.Arguments = $argsList
    $psi.WorkingDirectory = $BuildDir
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true

    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    $stdoutBuilder = New-Object System.Text.StringBuilder
    $stderrBuilder = New-Object System.Text.StringBuilder
    $handler = {
        if ($null -ne $EventArgs.Data) {
            [void]$Event.MessageData.AppendLine($EventArgs.Data)
        }
    }
    $outEvent = Register-ObjectEvent -InputObject $p -EventName OutputDataReceived `
        -Action $handler -MessageData $stdoutBuilder
    $errEvent = Register-ObjectEvent -InputObject $p -EventName ErrorDataReceived `
        -Action $handler -MessageData $stderrBuilder

    [void]$p.Start()
    $p.BeginOutputReadLine()
    $p.BeginErrorReadLine()

    if (-not $p.WaitForExit($TimeoutSec * 1000)) {
        try {
            $p.Kill($true)
        } catch {
            try { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } catch {}
        }
        [void]$p.WaitForExit(5000)
        Unregister-ProcEvents @($outEvent, $errEvent)
        $hang++
        $combined = $stdoutBuilder.ToString() + $stderrBuilder.ToString()
        $msg = "HANG #$i after ${TimeoutSec}s. partial=`n$combined"
        $errors.Add($msg) | Out-Null
        Write-Host $msg
        break
    }

    # Let async line handlers drain.
    Start-Sleep -Milliseconds 30
    Unregister-ProcEvents @($outEvent, $errEvent)
    $sw.Stop()

    $ms = [int]$sw.ElapsedMilliseconds
    if ($ms -gt $maxMs) { $maxMs = $ms }
    if ($ms -lt $minMs) { $minMs = $ms }
    $sumMs += $ms

    $combined = $stdoutBuilder.ToString() + "`n" + $stderrBuilder.ToString()
    $code = $p.ExitCode
    # Harness may put banners on either stream; require exit 0 + Success (or per-case OK).
    $ok = ($code -eq 0) -and (
        ($combined -match "Success") -or
        ($combined -match ":\s*OK")
    )
    if (-not $ok) {
        $fail++
        $msg = "FAIL #$i exit=$code ms=$ms`n$combined"
        $errors.Add($msg) | Out-Null
        Write-Host $msg
        break
    }

    $pass++
    if ($i -eq 1 -or $i % 100 -eq 0 -or $i -eq $Iterations) {
        Write-Host ("ok {0}/{1} last_ms={2} max_ms={3} total_s={4:N1}" -f `
            $i, $Iterations, $ms, $maxMs, $swTotal.Elapsed.TotalSeconds)
    }
}

$swTotal.Stop()
$avg = if ($pass -gt 0) { [math]::Round($sumMs / $pass, 1) } else { 0 }
$minOut = if ($pass -gt 0) { $minMs } else { 0 }

Write-Host "==== RESULT ===="
Write-Host ("pass={0} fail={1} hang={2} attempted={3} total_s={4:N1}" -f `
    $pass, $fail, $hang, ($pass + $fail + $hang), $swTotal.Elapsed.TotalSeconds)
Write-Host ("timing_ms min={0} avg={1} max={2}" -f $minOut, $avg, $maxMs)

if ($errors.Count -gt 0) {
    Write-Host "errors:"
    $errors | ForEach-Object { Write-Host $_ }
}

if ($hang -gt 0 -or $fail -gt 0) {
    exit 1
}
exit 0
