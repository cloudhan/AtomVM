#!/usr/bin/env bash
# Build partisan_exp.avm (stubs + starter) on WSL and smoke-test.
set -euo pipefail

export PATH="${HOME}/.local/share/mise/installs/erlang/27.3/bin:${HOME}/.local/bin:${PATH}"

ROOT="$(cd "$(dirname "$0")" && pwd)"
# Prefer Linux home for builds; sources live next to this script (may be /mnt/c)
SRC="${ROOT}/src"
EXP="${EXP:-${HOME}/atomvm-exp}"
PACKBEAM="${PACKBEAM:-/mnt/c/Users/cloud/workspaces/AtomVM/build-wsl/tools/packbeam/packbeam}"
ATOMVM="${ATOMVM:-/mnt/c/Users/cloud/workspaces/AtomVM/build-wsl/src/AtomVM}"
ATOMVMLIB="${ATOMVMLIB:-/mnt/c/Users/cloud/workspaces/AtomVM/build-win/libs/atomvmlib.avm}"
PARTAVM="${PARTAVM:-${EXP}/partisan.avm}"

mkdir -p "${EXP}/exp_ebin"
# Note: do NOT pack a replacement os.beam — AtomVM NIFs for os:getenv/1
# attach to the atomvmlib module only. getenv/2 is still missing; Partisan
# start may fail and partisan_exp falls back to mini TCP membership.
erlc -o "${EXP}/exp_ebin" \
  "${SRC}/persistent_term.erl" \
  "${SRC}/application.erl" \
  "${SRC}/partisan_exp.erl"

# First modules in the start AVM win over atomvmlib for same names.
escript "${PACKBEAM}" create --start partisan_exp "${EXP}/partisan_exp.avm" \
  "${EXP}/exp_ebin/partisan_exp.beam" \
  "${EXP}/exp_ebin/application.beam" \
  "${EXP}/exp_ebin/persistent_term.beam"

# Mirror into script dir when on /mnt/c worktree
cp -f "${EXP}/partisan_exp.avm" "${ROOT}/partisan_exp.avm"
if [[ -f "${PARTAVM}" ]]; then
  cp -f "${PARTAVM}" "${ROOT}/partisan.avm"
fi

echo "Built ${EXP}/partisan_exp.avm"
escript "${PACKBEAM}" list "${EXP}/partisan_exp.avm"

if [[ -x "${ATOMVM}" && -f "${PARTAVM}" && -f "${ATOMVMLIB}" ]]; then
  echo "=== smoke (single node) ==="
  export GOSSIP_NAME="${GOSSIP_NAME:-linux}"
  export GOSSIP_PORT="${GOSSIP_PORT:-18000}"
  export GOSSIP_RUN_MS="${GOSSIP_RUN_MS:-5000}"
  # First AVM wins for duplicate module names (application, persistent_term).
  timeout 20 "${ATOMVM}" \
    "${EXP}/partisan_exp.avm" \
    "${PARTAVM}" \
    "${ATOMVMLIB}" \
    2>&1 | tee "${ROOT}/smoke_wsl_single.log" || true
fi

echo "OK"
