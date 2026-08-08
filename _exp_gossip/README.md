# Gossip membership experiment (AtomVM Win + Linux)

Tiny push-pull epidemic membership over `gen_tcp` (not stock Partisan).

**Full write-up:** [EXPERIMENT-REPORT.md](EXPERIMENT-REPORT.md)

## Why not lasp-lang/partisan

Tried compiling Partisan 6.x with rebar3 on OTP 28: dep fetch (`backoff` / hex plugins) hung in this environment.
Even when compiled, Partisan needs OTP 27+ app lifecycle, generated `partisan_gen_*` modules, and deps (`uuid`, `telemetry`, …) that do not load as-is on AtomVM.

## What worked

Two AtomVM nodes (Windows `AtomVM.exe` + WSL Linux `AtomVM`) exchange SYN/ACK then periodic GOSSIP frames; both converge to `members=[linux,win]`.

Wire format: `<<Len:32, "GM1", term_to_binary(Msg)/binary>>` (manual framing; AtomVM has no `{packet,4}`).

## Run (same host Win + Win)

```powershell
$avm  = "C:\Users\cloud\workspaces\AtomVM\build-win\libs\atomvmlib.avm"
$atom = "C:\Users\cloud\workspaces\AtomVM\build-win\src\AtomVM.exe"
$g    = "$PWD\gossip_membership.avm"

$env:GOSSIP_NAME="win"; $env:GOSSIP_PORT="9100"; $env:GOSSIP_RUN_MS="15000"
Start-Process $atom -ArgumentList @($g,$avm) -NoNewWindow
Start-Sleep 1
$env:GOSSIP_NAME="peer"; $env:GOSSIP_PORT="9101"; $env:GOSSIP_SEED="127.0.0.1:9100"; $env:GOSSIP_RUN_MS="12000"
& $atom $g $avm
```

## Run Win + WSL Linux

Seed on Windows (port 9100), peer in WSL with `GOSSIP_SEED=127.0.0.1:9100` (works with mirrored networking).

Rebuild:

```powershell
escript compile.escript
packbeam create --start gossip_membership gossip_membership.avm gossip_membership.beam
```
