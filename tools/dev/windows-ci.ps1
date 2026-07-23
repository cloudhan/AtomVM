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
$env:Path = "C:\Program Files\Erlang OTP\bin;$devTools;" + $env:Path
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

function Invoke-InMsVcEnv {
    param(
        [string]$CommandLine
    )
    $vsDevCmd = Find-VsDevCmd
    # Import MSVC env into this process via a temporary cmd invocation dumping env.
    $temp = [System.IO.Path]::GetTempFileName()
    cmd.exe /c "`"$vsDevCmd`" -arch=$Arch -host_arch=$Arch >nul && set > `"$temp`""
    Get-Content $temp | ForEach-Object {
        if ($_ -match '^(.*?)=(.*)$') {
            Set-Item -Path "Env:$($matches[1])" -Value $matches[2]
        }
    }
    Remove-Item $temp -Force
    Write-Host "==> $CommandLine" -ForegroundColor Cyan
    Invoke-Expression $CommandLine
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code $LASTEXITCODE : $CommandLine"
    }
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
    $vsNinja = Join-Path (Split-Path (Split-Path (Get-Command cl).Source)) "..\..\..\..\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    $vsNinja = "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    if (Test-Path $vsNinja) {
        $env:PATH = "$(Split-Path $vsNinja);$env:PATH"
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
$packbeamCandidates = @(
    (Join-Path $env:USERPROFILE "workspaces\atomvm_packbeam\_build\default\bin\packbeam"),
    (Join-Path $RepoRoot "..\atomvm_packbeam\_build\default\bin\packbeam"),
    "C:\Users\cloud\workspaces\atomvm_packbeam\_build\default\bin\packbeam"
)
foreach ($p in $packbeamCandidates) {
    if (Test-Path $p) {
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
        "AtomVM", "atomvmlib", "hello_world",
        "test-mailbox", "test-structs", "test-heap", "test-enif",
        "test-erlang", "erlang_test_modules",
        "test_estdlib", "test_eavmlib", "test_alisp", "test_etest"
    )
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

    # Smoke: hello_world (required for full MVP builds)
    $hello = Get-ChildItem $buildPath -Recurse -Filter "hello_world.avm" -ErrorAction SilentlyContinue | Select-Object -First 1
    $atomvmlib = Get-ChildItem $buildPath -Recurse -Filter "atomvmlib.avm" -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($hello -and $atomvmlib) {
        Write-Host "==> smoke hello_world.avm" -ForegroundColor Cyan
        & $atomvm $hello.FullName $atomvmlib.FullName
        if ($LASTEXITCODE -ne 0) {
            throw "hello_world smoke failed"
        }
        Write-Host "hello_world smoke OK" -ForegroundColor Green
    } elseif (-not $RuntimeOnly) {
        throw "hello_world.avm / atomvmlib.avm missing — full MVP requires Erlang libs (rebar3/packbeam, not -RuntimeOnly)"
    } else {
        Write-Host "hello_world.avm / atomvmlib.avm not found; skip AVM smoke (-RuntimeOnly)." -ForegroundColor Yellow
    }

    if (-not $RuntimeOnly) {
        $testErlang = Join-Path $buildPath "tests\test-erlang.exe"
        if (Test-Path $testErlang) {
            Write-Host "==> test-erlang (AtomVM interpreter suite)" -ForegroundColor Cyan
            # Intentional Windows MVP gaps only:
            #   prime_smp          — SMP disabled on Windows host
            #   datetime           — IANA TZ names (Europe/Paris) need a TZ DB; CRT localtime does not
            #   test_binary_to_term — test_encode_resource uses socket:open (no sockets yet)
            $skip = @(
                "prime_smp",
                "datetime",
                "test_binary_to_term"
            ) -join ","
            & $testErlang -s $skip
            $teExit = $LASTEXITCODE
            if ($teExit -eq 0) {
                Write-Host "test-erlang: all executed modules OK" -ForegroundColor Green
            } else {
                # Exit 1 = FAILED modules; negative / large = native crash (e.g. 0xC0000005).
                throw "test-erlang failed with exit code $teExit (expected 0; intentional skips: $skip)"
            }
        } else {
            throw "test-erlang.exe missing"
        }

        # Lib suites under AtomVM.
        # Soft suites may return non-zero for missing sockets/posix modules, but must not crash.
        function Test-IsNativeCrash {
            param([int]$Code)
            # Win32 access violation 0xC0000005 = -1073741819; other NTSTATUS abort codes < -1000000
            return ($Code -eq -1073741819) -or ($Code -lt -1000000) -or ($Code -gt 1000000)
        }

        $libSuites = @(
            @{ Name = "test_alisp"; Soft = $false },
            @{ Name = "test_etest"; Soft = $false },
            @{ Name = "test_estdlib"; Soft = $true },
            @{ Name = "test_eavmlib"; Soft = $true }
        )
        foreach ($suite in $libSuites) {
            $avm = Get-ChildItem $buildPath -Recurse -Filter "$($suite.Name).avm" -ErrorAction SilentlyContinue | Select-Object -First 1
            if (-not $avm) {
                Write-Warning "$($suite.Name).avm not found; skip"
                continue
            }
            if (-not $atomvmlib) {
                $atomvmlib = Get-ChildItem $buildPath -Recurse -Filter "atomvmlib.avm" -ErrorAction SilentlyContinue | Select-Object -First 1
            }
            Write-Host "==> $($suite.Name).avm (Soft=$($suite.Soft))" -ForegroundColor Cyan
            & $atomvm $avm.FullName $atomvmlib.FullName
            $suiteExit = $LASTEXITCODE
            if ($suiteExit -ne 0) {
                if (Test-IsNativeCrash $suiteExit) {
                    throw "$($suite.Name) native crash (exit $suiteExit) — not allowed"
                }
                if ($suite.Soft) {
                    Write-Warning "$($suite.Name) failed with exit code $suiteExit (soft: sockets/posix/ssl not on Windows MVP)"
                } else {
                    throw "$($suite.Name) failed with exit code $suiteExit"
                }
            } else {
                Write-Host "$($suite.Name) OK" -ForegroundColor Green
            }
        }
    }
}

Write-Host "Local Windows CI finished OK." -ForegroundColor Green
