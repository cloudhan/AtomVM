# Partisan experiment app (WSL build, Win + Linux run)

Small starter **on top of** the packed `partisan.avm`, runnable on **AtomVM Windows and Linux**.

**Full experiment report:** [`../_exp_gossip/EXPERIMENT-REPORT.md`](../_exp_gossip/EXPERIMENT-REPORT.md)

## Layout

| File | Role |
|------|------|
| `partisan.avm` | Full Partisan + deps (library pack from WSL `rebar3`) |
| `partisan_exp.avm` | Start module + stubs (`application`, `persistent_term`) |
| `src/partisan_exp.erl` | Experiment driver |
| `src/application.erl` | Env storage + `ensure_all_started/1` |
| `src/persistent_term.erl` | ETS-backed stub |
| `build_exp.sh` | Rebuild starter on WSL |
| `build.sh` | Rebuild partisan.avm on WSL |
| `smoke_*.log` | Verification logs |

## Run (same AVMs on both OSes)

**Load order matters** (first pack wins for duplicate module names):

```text
AtomVM partisan_exp.avm partisan.avm atomvmlib.avm
```

### Windows

```powershell
cd ...\_exp_partisan_wsl
$atom = "C:\Users\cloud\workspaces\AtomVM\build-win\src\AtomVM.exe"
$lib  = "C:\Users\cloud\workspaces\AtomVM\build-win\libs\atomvmlib.avm"

$env:GOSSIP_NAME="win"; $env:GOSSIP_PORT="19100"; $env:GOSSIP_RUN_MS="8000"
& $atom .\partisan_exp.avm .\partisan.avm $lib
```

### WSL / Linux

```bash
export PATH="$HOME/.local/share/mise/installs/erlang/27.3/bin:$HOME/.local/bin:$PATH"
ATOMVM=/mnt/c/Users/cloud/workspaces/AtomVM/build-wsl/src/AtomVM
LIB=/mnt/c/Users/cloud/workspaces/AtomVM/build-win/libs/atomvmlib.avm
export GOSSIP_NAME=linux GOSSIP_PORT=19100 GOSSIP_RUN_MS=8000
$ATOMVM partisan_exp.avm partisan.avm $LIB
```

### Two-node (fallback membership)

```powershell
# seed
$env:GOSSIP_NAME="seed"; $env:GOSSIP_PORT="19200"; $env:GOSSIP_RUN_MS="15000"
Start-Process $atom -ArgumentList @(".\partisan_exp.avm",".\partisan.avm",$lib)
# peer
$env:GOSSIP_NAME="peer"; $env:GOSSIP_PORT="19201"
$env:GOSSIP_SEED="127.0.0.1:19200"; $env:GOSSIP_RUN_MS="12000"
& $atom .\partisan_exp.avm .\partisan.avm $lib
```

## What it does

1. **Inventory** — `code:ensure_loaded` for Partisan + stubs (shows pack is usable).
2. **Configure** — `application:set_env(partisan, …)` via stub.
3. **Try `partisan:start()`** in a monitored process.
4. **Today:** start fails (e.g. `os:getenv/2` / further OTP gaps in `partisan_config:init`).
5. **Fallback** — mini TCP membership (hello/members ETF), so the experiment still verifies **Win/Linux AtomVM networking + shared AVMs**.

## Verified

| Host | Result |
|------|--------|
| WSL AtomVM | Modules load; PARTISAN_START failed; fallback `members=[linux]` OK |
| Win AtomVM | Same AVMs; fallback `members=[win]` OK |
| Win two-node | seed + peer via `GOSSIP_SEED` (see `two_*.log`) |

## Rebuild

```bash
# WSL: full partisan.avm
bash build.sh

# WSL: starter only
bash build_exp.sh
```

## Notes

- Do **not** pack a replacement `os` module — it steals `os:getenv/1` NIF binding.
- Stubs are experimental, not a full OTP port.
- Goal of this app: **exercise partisan.avm on both platforms** and keep a working membership path for the experiment.
