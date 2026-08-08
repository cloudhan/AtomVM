# Experiment Report: AtomVM Cross-OS Membership (Gossip + Partisan Pack)

**Dates:** 2026-07-28 (native gossip), 2026-08-08 (Partisan pack + experiment app)  
**Host:** Windows 11 + WSL2 Linux (mirrored networking)  
**Branch:** `temp/gossip-membership-exp`  
**Base commit:** `0220c78e` (main tip at experiment start)  
**Authors / operator:** AtomVM Windows host workstream  

---

## 1. Goal

Assess whether **membership** can run on **AtomVM on Windows and Linux together**, including:

1. A practical **epidemic / push-pull gossip** membership over TCP (N=2).
2. Whether stock **[lasp-lang/partisan](https://github.com/lasp-lang/partisan)** can be **compiled with the OTP toolchain and packed into an AVM**, then exercised on AtomVM.
3. A **small experiment app** that uses the Partisan pack and runs on **both** host OSes.

“Sparse overlay” is not meaningful at N=2; the target property is **membership convergence over TCP**, with or without full Partisan.

---

## 2. Environment

| Component | Path / version |
|-----------|----------------|
| OTP (Windows tools) | Erlang/OTP **28** (`C:\Program Files\Erlang OTP`) |
| OTP (WSL build) | Erlang/OTP **27.3** via `mise` (system WSL was OTP 25 — too old for Partisan 6) |
| rebar3 (WSL) | Bootstrapped under OTP 27 (`~/ .local/bin/rebar3`) |
| AtomVM Windows | `…/build-win/src/AtomVM.exe` |
| AtomVM Linux (WSL) | `…/build-wsl/src/AtomVM` |
| Stdlib pack | `build-win/libs/atomvmlib.avm` — **portable**; used by both OS binaries |
| Packbeam | `build-wsl` / `build-win` tools, v0.8.2 |
| Network | WSL mirrored networking: Win ↔ WSL share `127.0.0.1` |

Worktree roots:

- `_exp_gossip/` — native gossip demo  
- `_exp_partisan_wsl/` — Partisan AVM + `partisan_exp` app (primary pack/run artifacts)  
- `/home/cloud/atomvm-exp/` on WSL — Linux-side build tree  

---

## 3. Hypotheses

| # | Hypothesis | Outcome |
|---|------------|---------|
| H1 | Stock Partisan compiles + packs to AVM with OTP toolchain | **Yes on WSL**; blocked on Windows rebar Hex hang |
| H2 | Packed Partisan runs `partisan:start()` on AtomVM without ports | **No** — OTP surface gaps (`os:getenv/2`, …) |
| H3 | AtomVM `gen_tcp` Win + Linux can exchange ETF membership | **Yes** |
| H4 | Minimal push-pull gossip converges two nodes | **Yes** |
| H5 | Same Partisan + exp AVMs run on Win and Linux AtomVM | **Yes** (load + fallback membership) |

---

## 4. Phase A — Native gossip (no Partisan)

### 4.1 Design

Module: `_exp_gossip/gossip_membership.erl`

| Piece | Choice |
|-------|--------|
| Transport | `gen_tcp` |
| Options | `[binary, {active, true}]` only (no `{packet,4}`) |
| Framing | Manual `<<Len:32, "GM1", term_to_binary(Msg)/binary>>` |
| Protocol | SYN/ACK join + periodic GOSSIP / GOSSIP_ACK |
| Config | `GOSSIP_NAME`, `GOSSIP_PORT`, `GOSSIP_SEED`, `GOSSIP_RUN_MS` |

### 4.2 Bugs found on AtomVM

| Issue | Fix |
|-------|-----|
| `packbeam create -i` wrong CLI | `create --start Module out.avm in.beam` |
| `string:split(List, ":", trailing)` | `case_clause, trailing` — use `binary:split` |
| `init:get_plain_arguments/0` | Always `[]` — use env vars |

### 4.3 Results

| Setup | Result |
|-------|--------|
| 2× Windows AtomVM (`127.0.0.1`) | Both exit 0; `members=[peer,win]` |
| Windows + WSL AtomVM | Both exit 0; `members=[linux,win]` |

Logs: `win_node.log`, `peer_node.log`, `x_win.log`, `x_linux.log`.

**Conclusion A:** Cross-OS AtomVM TCP membership is **proven** with a tiny native service.

---

## 5. Phase B — Stock Partisan on Windows (failed compile path)

### 5.1 Method

```text
git clone --depth 1 https://github.com/lasp-lang/partisan.git _exp_partisan
escript rebar3 compile   # full and slim rebar.config
```

### 5.2 Verbose diagnosis of Hex hang

With `DEBUG=1`:

```text
Fetching backoff v1.1.6
Version cached at .../backoff-1.1.6.tar is up to date, reusing it
<<< hang forever >>>
```

| Finding | Detail |
|---------|--------|
| Not a missing tarball | Package already in `~/.cache/rebar3/hex/hexpm/packages/` |
| OTP `httpc` / curl | Can download the same Hex tarball when called directly |
| rebar | Stuck **after** cache reuse (registry/verify or follow-up HTTP); no practical timeout |
| Offline mode | Still hangs after “using cached file” in some paths |
| Control | `_checkouts` + `REBAR_OFFLINE=1` compiles **immediately** |

**Conclusion B:** On this Windows host, **rebar3 Hex install hangs after a cache hit** — tooling issue, not “Partisan cannot compile.”

---

## 6. Phase C — Partisan pack on WSL (success)

### 6.1 Method

```bash
# WSL
mise install erlang@27.3
# bootstrap rebar3 under OTP 27
cd /home/cloud/atomvm-exp/partisan
# minimal rebar.config (no project_plugins)
rebar3 compile
escript packbeam create --lib partisan.avm \
  $(find _build/default/lib -path '*/ebin/*.beam' | sort)
```

Hex **works** under WSL OTP 27 rebar (unlike the Windows rebar hang above).

### 6.2 Pack result

| Metric | Value |
|--------|--------|
| Beams packed | **155** (partisan + generated `partisan_gen_*` + uuid, telemetry, backoff, types, otel, …) |
| AVM size | **~875 KB** |
| Artifact | `_exp_partisan_wsl/partisan.avm` (also `/home/cloud/atomvm-exp/partisan.avm`) |
| Mode | Library (`--lib`, no start module) |

### 6.3 First load smoke (no app)

```text
code:ensure_loaded(partisan) -> {module,partisan}
… uuid, telemetry, backoff, partisan_gen_server OK
partisan:start() -> error:undef  (application:ensure_all_started/1)
```

**Conclusion C:** **Pack-only goal met on Linux.** AVM is portable to Windows AtomVM for load tests.

---

## 7. Phase D — Experiment app `partisan_exp`

### 7.1 Purpose

A small starter that:

1. Lives **on top of** `partisan.avm`.
2. Supplies minimal stubs so more of Partisan’s entry path is reachable.
3. Runs on **Windows and Linux** AtomVM with the **same AVM files**.
4. Falls back to mini TCP membership if `partisan:start()` fails (keeps experiment useful).

### 7.2 Contents of `partisan_exp.avm`

| Module | Role |
|--------|------|
| `partisan_exp` | Start module: inventory → configure → try start → fallback |
| `application` | ETS-backed `get_env` / `set_env` / `ensure_all_started` (overrides estdlib stub) |
| `persistent_term` | ETS-backed `get` / `put` / `erase` |

**Load order (first pack wins module lookup):**

```text
AtomVM partisan_exp.avm partisan.avm atomvmlib.avm
```

### 7.3 Important pitfalls

| Pitfall | Lesson |
|---------|--------|
| Packing a full replacement `os.beam` | Steals `os:getenv/1` NIF binding → `undef` on real getenv; **do not pack os override** |
| `ets:info/1`, `ets:tab2list/1` | Missing on AtomVM — create tables with try/catch + process dict |
| `os:getenv/2` | Missing; Partisan `partisan_config:init` still fails |
| Supervisor init crash | Run `partisan:start()` under `spawn_monitor` so experiment can fall back |

### 7.4 Runtime behavior (current)

1. Inventory: all key Partisan modules `{module, …}`.
2. `application:set_env(partisan, name | peer_port | listen_addrs | …)` succeeds via stub.
3. `partisan:start()` → child crash in `partisan_config:init` (`undef`, still OTP surface).
4. Fallback: mini TCP hello/members ETF over `gen_tcp`.

### 7.5 Verification matrix

| Run | Result |
|-----|--------|
| WSL single (`GOSSIP_NAME=linux`) | PARTISAN fail → fallback `members=[linux]` exit 0 |
| Win single (`GOSSIP_NAME=win`) | Same AVMs → fallback `members=[win]` exit 0 |
| Win two-node seed+peer | Both converge **`members=[peer,seed]`** |

Logs: `smoke_wsl_single.log`, `smoke_win_single.log`, `two_seed.log`, `two_peer.log`.

### 7.6 Commands

```powershell
# Windows
$atom = "...\build-win\src\AtomVM.exe"
$lib  = "...\build-win\libs\atomvmlib.avm"
cd _exp_partisan_wsl
$env:GOSSIP_NAME="win"; $env:GOSSIP_PORT="19100"; $env:GOSSIP_RUN_MS="8000"
& $atom .\partisan_exp.avm .\partisan.avm $lib
```

```bash
# WSL
ATOMVM=.../build-wsl/src/AtomVM
LIB=.../build-win/libs/atomvmlib.avm
export GOSSIP_NAME=linux GOSSIP_PORT=19100 GOSSIP_RUN_MS=8000
$ATOMVM partisan_exp.avm partisan.avm $LIB
```

Rebuild on WSL: `bash _exp_partisan_wsl/build_exp.sh` (starter), `bash _exp_partisan_wsl/build.sh` (partisan.avm).

---

## 8. AtomVM surface used vs still missing

### Used successfully

- `gen_tcp` listen/connect/accept/send/active  
- `inet:parse_address`, `inet:peername`  
- `term_to_binary` / `binary_to_term`  
- `code:ensure_loaded` for OTP-built Partisan beams  
- `ets:new` / `lookup` / `insert` / `delete` (subset)  
- `os:getenv/1` (from atomvmlib NIFs)  
- Cross-OS AVM + ETF portability  

### Missing / painful for full Partisan

| API / feature | Impact |
|---------------|--------|
| `application:ensure_all_started` (native) | Need stub or real app controller |
| Real `application` env lifecycle | Stubbed for experiment only |
| `persistent_term` (native) | Stubbed |
| `os:getenv/2` | Blocks `partisan_config:init` |
| `{packet, N}` on gen_tcp | Partisan peer framing may need work later |
| Full OTP logger / telemetry / SSL options | Partial or stub |

---

## 9. Artifacts committed with this experiment

### `_exp_gossip/`

| Path | Role |
|------|------|
| `EXPERIMENT-REPORT.md` | This report |
| `gossip_membership.erl` / `.avm` | Native gossip demo |
| `*.log` | Win↔Win and Win↔WSL gossip runs |
| `README.md`, `compile.escript` | Rebuild/runbook |

### `_exp_partisan_wsl/`

| Path | Role |
|------|------|
| `partisan.avm` | Packed Partisan + deps |
| `partisan_exp.avm` | Experiment starter + stubs |
| `src/*.erl` | Exp app + stubs |
| `build.sh`, `build_exp.sh` | WSL rebuild scripts |
| `smoke_*.log`, `two_*.log` | Verification |
| `README.md` | Short runbook |

**Not committed:** full `_exp_partisan/` clone, `erl_crash.dump`, host `build-*` trees, Hex checkouts under Windows.

---

## 10. Conclusions

| Question | Answer |
|----------|--------|
| Can AtomVM Win + Linux do membership together? | **Yes** (native gossip; also exp fallback). |
| Can we pack stock Partisan to AVM with Erlang toolchain? | **Yes on WSL** (OTP 27 + rebar3 + packbeam). |
| Can that AVM run full Partisan on AtomVM today? | **No** without further OTP stubs/ports. |
| Can the same Partisan AVM be used on Windows? | **Yes** for load + experiment app. |
| Fight Windows rebar Hex hang? | **No** — build on WSL; copy AVMs to Windows. |
| Best near-term membership path | Native gossip / exp fallback; Partisan pack is a **research artifact** and future port base. |

**Verdict:**  

1. **Networking and cross-OS AtomVM clustering (membership) work.**  
2. **Partisan packing works as a Linux build step.**  
3. **Partisan runtime on AtomVM is incomplete**; the experiment app documents the gap and keeps a working membership fallback for verification on Win and Linux.

---

## 11. Suggested follow-ups

1. Implement `os:getenv/2` in AtomVM estdlib (small, unblocks Partisan config).  
2. Continue stubbing/porting until `partisan_sup` stays up; then try static two-node Partisan join.  
3. Three-node native gossip + failure/rejoin.  
4. Keep WSL as the **only** Hex/rebar host for heavy OTP deps; Windows consumes AVMs only.  
5. Optional: CI job on Linux that builds `partisan.avm` + runs `partisan_exp` smoke.

---

## 12. Timeline summary

| When | What |
|------|------|
| 2026-07-28 | Native gossip Win↔Win and Win↔WSL green |
| 2026-08-08 | Windows rebar Hex hang diagnosed (verbose) |
| 2026-08-08 | WSL OTP 27: Partisan compile + `partisan.avm` pack |
| 2026-08-08 | `partisan_exp` app + stubs; Win + WSL smoke; Win 2-node fallback membership |
