# Local Windows CI for AtomVM (MSVC + CMake + Ninja).
# No Visual Studio generator; no PR workflow required.
#
# Usage (from repo root, or any cwd):
#   powershell -ExecutionPolicy Bypass -File tools/dev/windows-ci.ps1
#   powershell -ExecutionPolicy Bypass -File tools/dev/windows-ci.ps1 -BuildDir build-win -Config Release -SkipTests
#
# Prerequisites:
#   - Visual Studio 2022 (or Build Tools) with MSVC + C++ CMake tools
#   - Ninja (bundled with VS CMake tools is fine)
#   - gperf on PATH (winget install oss-winget.gperf) — GNU perfect hash, not a profiler
#   - Erlang/OTP erlc/erl/escript on PATH
#   - rebar3 escript: tools/dev/rebar3 or %USERPROFILE%\Downloads\rebar3
#     (tools/dev/rebar3.cmd wraps escript; optional if -RuntimeOnly)

[CmdletBinding()]
param(
    [string]$BuildDir = "build-win",
    [ValidateSet("Debug", "Release", "RelWithDebInfo", "MinSizeRel")]
    [string]$Config = "Release",
    [switch]$RuntimeOnly,
    [switch]$SkipTests,
    [switch]$SkipConfigure,
    [string]$Arch = "x64"
)

$ErrorActionPreference = "Stop"

$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..\..")
Set-Location $RepoRoot

# Prefer project rebar3 wrapper; allow predownloaded escript in Downloads.
$devTools = Join-Path $RepoRoot "tools\dev"
$extraPaths = @($devTools)
if (-not (Get-Command escript -ErrorAction SilentlyContinue)) {
    if (Test-Path "C:\Program Files\Erlang OTP\bin") {
        $extraPaths = @("C:\Program Files\Erlang OTP\bin") + $extraPaths
    }
}
if (-not (Get-Command elixir -ErrorAction SilentlyContinue)) {
    if (Test-Path "C:\Program Files\Elixir\bin") {
        $extraPaths = @("C:\Program Files\Elixir\bin") + $extraPaths
    }
}
$env:Path = ($extraPaths -join ";") + ";" + $env:Path
$downloadsRebar = Join-Path $env:USERPROFILE "Downloads\rebar3"
$localRebar = Join-Path $devTools "rebar3"
if ((-not (Test-Path $localRebar)) -and (Test-Path $downloadsRebar)) {
    Write-Host "Using rebar3 from $downloadsRebar"
    Copy-Item $downloadsRebar $localRebar -Force
}

function Find-VsDevCmd {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        throw "vswhere.exe not found. Install Visual Studio 2022 or Build Tools."
    }
    $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $installPath) {
        throw "No VS install with MSVC tools found."
    }
    $devCmd = Join-Path $installPath "Common7\Tools\VsDevCmd.bat"
    if (-not (Test-Path $devCmd)) {
        throw "VsDevCmd.bat not found under $installPath"
    }
    return $devCmd
}

function Ensure-Tool {
    param([string]$Name, [string]$Hint)
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if (-not $cmd) {
        throw "Required tool '$Name' not on PATH. $Hint"
    }
    return $cmd.Source
}

Write-Host "AtomVM local Windows CI (MSVC + Ninja)" -ForegroundColor Green
Write-Host "Repo: $RepoRoot"
Write-Host "BuildDir: $BuildDir  Config: $Config  Arch: $Arch"

# Load MSVC env first so cl/cmake/ninja from VS are visible.
$vsDevCmd = Find-VsDevCmd
$temp = [System.IO.Path]::GetTempFileName()
cmd.exe /c "`"$vsDevCmd`" -arch=$Arch -host_arch=$Arch >nul && set > `"$temp`""
Get-Content $temp | ForEach-Object {
    if ($_ -match '^(.*?)=(.*)$') {
        Set-Item -Path "Env:$($matches[1])" -Value $matches[2]
    }
}
Remove-Item $temp -Force

$cmake = Ensure-Tool "cmake" "Install CMake or use VS CMake tools."
# Prefer ninja from PATH; VS ships one under CommonExtensions.
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    $vsNinjaCandidates = @()
    if ($env:VSINSTALLDIR) {
        $vsNinjaCandidates += Join-Path $env:VSINSTALLDIR "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    }
    if (Get-Command cl -ErrorAction SilentlyContinue) {
        $vsNinjaCandidates += Join-Path (Split-Path (Split-Path (Get-Command cl).Source)) "..\..\..\..\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    }
    foreach ($cand in $vsNinjaCandidates) {
        if (Test-Path $cand) {
            $env:PATH = "$(Split-Path $cand);$env:PATH"
            break
        }
    }
}
$null = Ensure-Tool "ninja" "Install Ninja or use the copy bundled with Visual Studio CMake tools."
$null = Ensure-Tool "cl" "MSVC cl.exe missing after VsDevCmd — check VS install."
# gperf = GNU Perfect Hash Function Generator (build-time only; not a profiler).
$null = Ensure-Tool "gperf" "winget install oss-winget.gperf  (then restart shell or refresh PATH)"

$buildPath = Join-Path $RepoRoot $BuildDir
$cmakeArgs = @(
    "-G", "Ninja",
    "-S", $RepoRoot,
    "-B", $buildPath,
    "-DCMAKE_BUILD_TYPE=$Config"
)
if ($RuntimeOnly) {
    $cmakeArgs += "-DAVM_BUILD_RUNTIME_ONLY=ON"
} else {
    # Force-clear cache from prior -RuntimeOnly runs
    $cmakeArgs += "-DAVM_BUILD_RUNTIME_ONLY=OFF"
}

# Prefer a prebuilt packbeam escript (avoids rebar3/Hex hangs on some Windows networks).
$packbeamCandidates = @()
if ($env:AVM_PACKBEAM_ESCRIPT) {
    $packbeamCandidates += $env:AVM_PACKBEAM_ESCRIPT
}
$packbeamCandidates += Join-Path (Split-Path $RepoRoot -Parent) "atomvm_packbeam\_build\default\bin\packbeam"
$packbeamCandidates += Join-Path $env:USERPROFILE "workspaces\atomvm_packbeam\_build\default\bin\packbeam"
$packbeamCmd = Get-Command packbeam -ErrorAction SilentlyContinue
if ($packbeamCmd) {
    $packbeamCandidates += $packbeamCmd.Source
}
foreach ($p in $packbeamCandidates) {
    if ($p -and (Test-Path $p)) {
        $cmakeArgs += "-DPACKBEAM_PREBUILT=$p"
        Write-Host "PACKBEAM_PREBUILT=$p"
        break
    }
}

if (-not $SkipConfigure) {
    Write-Host "==> cmake configure" -ForegroundColor Cyan
    & cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
}

Write-Host "==> cmake build" -ForegroundColor Cyan
$buildTargets = @()
if (-not $RuntimeOnly) {
    # Host MVP + broader coverage artifacts
    $buildTargets = @(
        "--target",
        "AtomVM", "atomvmlib", "hello_world", "logging_example", "code_lock",
        "test-mailbox", "test-structs", "test-heap", "test-enif",
        "test-erlang", "erlang_test_modules",
        "test_estdlib", "test_eavmlib", "test_alisp", "test_etest"
    )
    # Elixir packaging uses cmake -E + elixirc (no shell). Add targets only when
    # configure found elixirc (ELIXIRC_PATH in CMakeCache).
    $elixircCache = Select-String -Path (Join-Path $buildPath "CMakeCache.txt") -Pattern '^ELIXIRC_PATH:FILEPATH=(.+)$' -ErrorAction SilentlyContinue
    $haveElixir = $false
    if ($elixircCache -and $elixircCache.Matches[0].Groups[1].Value -notmatch 'NOTFOUND|^$') {
        $haveElixir = $true
        $buildTargets += @("Tests", "HelloWorld")
        Write-Host "Elixir enabled: ELIXIRC_PATH=$($elixircCache.Matches[0].Groups[1].Value)"
    } else {
        Write-Host "Elixir not configured (no ELIXIRC_PATH); skipping Tests/HelloWorld targets" -ForegroundColor Yellow
    }
}
& cmake --build $buildPath @buildTargets
if ($LASTEXITCODE -ne 0) { throw "cmake build failed" }

# generic_win32 sets RUNTIME_OUTPUT_DIRECTORY to ../../ of the platform binary dir → build-win/src/
$atomvmCandidates = @(
    (Join-Path $buildPath "src\AtomVM.exe"),
    (Join-Path $buildPath "AtomVM.exe")
)
$atomvm = $atomvmCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $atomvm) {
    $found = Get-ChildItem $buildPath -Recurse -Filter AtomVM.exe -ErrorAction SilentlyContinue | Select-Object -First 5 FullName
    $found | ForEach-Object { Write-Host $_ }
    throw "AtomVM.exe not found under $buildPath"
}

Write-Host "Built: $atomvm" -ForegroundColor Green
& $atomvm -v
if ($LASTEXITCODE -ne 0) { throw "AtomVM -v failed" }

if (-not $SkipTests) {
    # Required C unit tests.
    $requiredTests = @(
        "tests\test-mailbox.exe",
        "tests\test-structs.exe",
        "tests\test-heap.exe",
        "tests\test-enif.exe"
    )
    # Broader suites (may skip network/crypto until host features land).
    $optionalTests = @(
        "tests\test-jit_stream_flash.exe"
    )
    $ranAny = $false
    foreach ($rel in $requiredTests) {
        $exe = Join-Path $buildPath $rel
        if (-not (Test-Path $exe)) {
            throw "Required test missing: $exe"
        }
        $ranAny = $true
        Write-Host "==> $(Split-Path $exe -Leaf)" -ForegroundColor Cyan
        & $exe
        if ($LASTEXITCODE -ne 0) {
            throw "$(Split-Path $exe -Leaf) failed with exit code $LASTEXITCODE"
        }
    }
    foreach ($rel in $optionalTests) {
        $exe = Join-Path $buildPath $rel
        if (Test-Path $exe) {
            $ranAny = $true
            Write-Host "==> $(Split-Path $exe -Leaf) (optional)" -ForegroundColor Cyan
            & $exe
            if ($LASTEXITCODE -ne 0) {
                Write-Warning "$(Split-Path $exe -Leaf) failed with exit code $LASTEXITCODE (optional; not failing CI)"
            }
        }
    }
    if (-not $ranAny) {
        Write-Host "No C unit test executables found; skipping unit tests." -ForegroundColor Yellow
    }

    # Smoke: host-runnable examples (required for full MVP builds)
    $atomvmlib = Get-ChildItem $buildPath -Recurse -Filter "atomvmlib.avm" -ErrorAction SilentlyContinue | Select-Object -First 1
    $smokeExamples = @("hello_world", "logging_example", "code_lock")
    if (Test-Path (Join-Path $buildPath "examples\elixir\HelloWorld.avm")) {
        $smokeExamples += "HelloWorld"
    } else {
        $hw = Get-ChildItem $buildPath -Recurse -Filter "HelloWorld.avm" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($hw) { $smokeExamples += "HelloWorld" }
    }
    if ($atomvmlib) {
        foreach ($name in $smokeExamples) {
            $avm = Get-ChildItem $buildPath -Recurse -Filter "$name.avm" -ErrorAction SilentlyContinue | Select-Object -First 1
            if (-not $avm) {
                if (-not $RuntimeOnly) {
                    throw "$name.avm missing — full MVP requires Erlang libs (rebar3/packbeam, not -RuntimeOnly)"
                }
                Write-Host "$name.avm not found; skip smoke (-RuntimeOnly)." -ForegroundColor Yellow
                continue
            }
            Write-Host "==> smoke $name.avm" -ForegroundColor Cyan
            & $atomvm $avm.FullName $atomvmlib.FullName
            if ($LASTEXITCODE -ne 0) {
                throw "$name smoke failed with exit code $LASTEXITCODE"
            }
            Write-Host "$name smoke OK" -ForegroundColor Green
        }
    } elseif (-not $RuntimeOnly) {
        throw "atomvmlib.avm missing — full MVP requires Erlang libs (rebar3/packbeam, not -RuntimeOnly)"
    } else {
        Write-Host "atomvmlib.avm not found; skip AVM smoke (-RuntimeOnly)." -ForegroundColor Yellow
    }

    if (-not $RuntimeOnly) {
        $testErlang = Join-Path $buildPath "tests\test-erlang.exe"
        if (Test-Path $testErlang) {
            Write-Host "==> test-erlang (AtomVM interpreter suite)" -ForegroundColor Cyan
            # SMP + IANA TZ (mapped Dynamic Time Zones) enabled on Windows host.
            & $testErlang
            $teExit = $LASTEXITCODE
            if ($teExit -eq 0) {
                Write-Host "test-erlang: all executed modules OK" -ForegroundColor Green
            } else {
                # Exit 1 = FAILED modules; negative / large = native crash (e.g. 0xC0000005).
                throw "test-erlang failed with exit code $teExit (expected 0)"
            }

            # Short hang/race stress for modules that historically deadlocked under SMP/IOCP.
            # Full soak stays manual via tools/dev/stress-test-erlang.ps1.
            $stressScript = Join-Path $RepoRoot "tools\dev\stress-test-erlang.ps1"
            if (Test-Path $stressScript) {
                Write-Host "==> stress-test-erlang (prime_smp, short)" -ForegroundColor Cyan
                & powershell -NoProfile -ExecutionPolicy Bypass -File $stressScript `
                    -BuildDir $buildPath `
                    -Tests @("prime_smp") `
                    -Iterations 30 `
                    -TimeoutSec 15
                if ($LASTEXITCODE -ne 0) {
                    throw "stress-test-erlang failed with exit code $LASTEXITCODE"
                }
            } else {
                Write-Warning "stress-test-erlang.ps1 missing; skip short stress"
            }
        } else {
            throw "test-erlang.exe missing"
        }

        # Lib suites under AtomVM.
        # Soft suites may return non-zero for known gaps (subprocess, DNS hijack, flakes).
        # Those often kill the suite process with badmatch → VM "CRASH" dumps on stderr.
        # That is a process dump, not a native crash; Soft=true absorbs exit 1.
        # Soft suite output is redirected to a log so the console stays readable.
        function Test-IsNativeCrash {
            param([int]$Code)
            # Win32 access violation 0xC0000005 = -1073741819; other NTSTATUS abort codes < -1000000
            return ($Code -eq -1073741819) -or ($Code -lt -1000000) -or ($Code -gt 1000000)
        }

        function Write-AvmSuiteLogSummary {
            param(
                [string]$SuiteName,
                [string]$LogPath,
                [int]$ExitCode
            )
            if (-not (Test-Path $LogPath)) {
                Write-Host "  (no log at $LogPath)" -ForegroundColor DarkYellow
                return
            }
            $text = Get-Content -LiteralPath $LogPath -Raw -ErrorAction SilentlyContinue
            if ([string]::IsNullOrEmpty($text)) {
                Write-Host "  (empty log: $LogPath)" -ForegroundColor DarkYellow
                return
            }

            $crashDumpCount = ([regex]::Matches($text, '\*\*End Of Crash Report\*\*')).Count
            $failedModules = [System.Collections.Generic.List[string]]::new()

            # etest:test displays [{test_foo,ok},{test_bar,{exception,...}},...]
            # Do not match stacktrace lines like [{test_gen_server,init,1,[{file,...
            # Results entries are ,ok} or ,{exception... — never ,FunName,Arity.
            $resultsLine = $null
            foreach ($line in ($text -split "`r?`n")) {
                if ($line -match '\{test_[a-zA-Z0-9_]+,(ok[\},]|\{exception|\{fail)') {
                    # Prefer the longest proplist-like line (full suite results).
                    if ($null -eq $resultsLine -or $line.Length -gt $resultsLine.Length) {
                        $resultsLine = $line
                    }
                }
            }
            if ($resultsLine) {
                # Non-ok module results only (unique). Nested stack frames inside exception
                # also mention {test_foo,fun,0,...} — require ,{exception or ,{fail after name.
                foreach ($m in [regex]::Matches($resultsLine, '\{(test_[a-zA-Z0-9_]+),(\{exception|\{fail)')) {
                    $failedModules.Add($m.Groups[1].Value) | Out-Null
                }
            }
            $failedModules = @($failedModules | Select-Object -Unique)

            Write-Host "  exit=$ExitCode  failed_modules=$($failedModules.Count)  vm_crash_dump_markers=$crashDumpCount" -ForegroundColor Yellow
            if ($failedModules.Count -gt 0) {
                Write-Host "  modules: $($failedModules -join ', ')" -ForegroundColor Yellow
            } elseif ($ExitCode -ne 0) {
                Write-Host "  (could not parse module list; see full log)" -ForegroundColor DarkYellow
            }
            if ($crashDumpCount -gt 0) {
                Write-Host "  note: '**End Of Crash Report**' markers are VM process dumps (intentional crash tests + suite fail path), not native CI crashes" -ForegroundColor DarkGray
            }
            Write-Host "  log: $LogPath" -ForegroundColor Cyan
        }

        $ciLogDir = Join-Path $buildPath "ci-logs"
        New-Item -ItemType Directory -Force -Path $ciLogDir | Out-Null
        # Shared stamp for this CI run so soft suite logs group together.
        $ciLogStamp = Get-Date -Format "yyyyMMdd-HHmmss"

        # estdlib/eavmlib are hard-fail: host MVP is green; Soft remains available
        # for temporary re-enable if env flakes need a safety net.
        $libSuites = @(
            @{ Name = "test_alisp"; Soft = $false },
            @{ Name = "test_etest"; Soft = $false },
            @{ Name = "test_estdlib"; Soft = $false },
            @{ Name = "test_eavmlib"; Soft = $false }
        )
        # Elixir suite packs as Tests.avm when elixirc was available at configure.
        if (Get-ChildItem $buildPath -Recurse -Filter "Tests.avm" -ErrorAction SilentlyContinue | Select-Object -First 1) {
            $libSuites += @{ Name = "Tests"; Soft = $false }
        }
        foreach ($suite in $libSuites) {
            $avm = Get-ChildItem $buildPath -Recurse -Filter "$($suite.Name).avm" -ErrorAction SilentlyContinue | Select-Object -First 1
            if (-not $avm) {
                Write-Warning "$($suite.Name).avm not found; skip"
                continue
            }
            if (-not $atomvmlib) {
                $atomvmlib = Get-ChildItem $buildPath -Recurse -Filter "atomvmlib.avm" -ErrorAction SilentlyContinue | Select-Object -First 1
            }

            if ($suite.Soft) {
                $logPath = Join-Path $ciLogDir "$($suite.Name)-$ciLogStamp.log"
                $errPath = Join-Path $ciLogDir "$($suite.Name)-$ciLogStamp.stderr.log"
                Write-Host "==> $($suite.Name).avm (Soft=True; output redirected)" -ForegroundColor Cyan
                # stdout + stderr must be separate files for Start-Process; merge after.
                $p = Start-Process -FilePath $atomvm `
                    -ArgumentList @($avm.FullName, $atomvmlib.FullName) `
                    -NoNewWindow -Wait -PassThru `
                    -RedirectStandardOutput $logPath `
                    -RedirectStandardError $errPath
                if (Test-Path -LiteralPath $errPath) {
                    $stderrPart = Get-Content -LiteralPath $errPath -Raw -ErrorAction SilentlyContinue
                    if (-not [string]::IsNullOrEmpty($stderrPart)) {
                        Add-Content -LiteralPath $logPath -Value "`n----- stderr (VM crash dumps / diagnostics) -----`n$stderrPart"
                    }
                    Remove-Item -LiteralPath $errPath -Force -ErrorAction SilentlyContinue
                }
                $suiteExit = $p.ExitCode
                if ($null -eq $suiteExit) { $suiteExit = -1 }

                if (Test-IsNativeCrash $suiteExit) {
                    Write-Host "  NATIVE CRASH — full log:" -ForegroundColor Red
                    Write-Host "  log: $logPath" -ForegroundColor Red
                    throw "$($suite.Name) native crash (exit $suiteExit) — not allowed (see $logPath)"
                }
                if ($suiteExit -ne 0) {
                    Write-Warning "$($suite.Name) soft-fail exit $suiteExit (known gaps: subprocess/DNS-hijack/timer; not native crash)"
                    Write-AvmSuiteLogSummary -SuiteName $suite.Name -LogPath $logPath -ExitCode $suiteExit
                } else {
                    Write-Host "$($suite.Name) OK" -ForegroundColor Green
                    Write-Host "  log: $logPath" -ForegroundColor DarkGray
                }
            } else {
                Write-Host "==> $($suite.Name).avm (Soft=False)" -ForegroundColor Cyan
                & $atomvm $avm.FullName $atomvmlib.FullName
                $suiteExit = $LASTEXITCODE
                if ($suiteExit -ne 0) {
                    if (Test-IsNativeCrash $suiteExit) {
                        throw "$($suite.Name) native crash (exit $suiteExit) — not allowed"
                    }
                    throw "$($suite.Name) failed with exit code $suiteExit"
                }
                Write-Host "$($suite.Name) OK" -ForegroundColor Green
            }
        }
    }
}

Write-Host "Local Windows CI finished OK." -ForegroundColor Green
