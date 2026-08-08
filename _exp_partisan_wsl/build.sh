#!/usr/bin/env bash
# Build Partisan and pack a library AVM entirely inside WSL/Linux.
# Requires: mise erlang@27.3, rebar3 on PATH (see README).
set -euo pipefail

export PATH="${HOME}/.local/share/mise/installs/erlang/27.3/bin:${HOME}/.local/bin:${PATH}"

EXP="${EXP:-${HOME}/atomvm-exp}"
PART_DIR="${EXP}/partisan"
PACKBEAM="${PACKBEAM:-/mnt/c/Users/cloud/workspaces/AtomVM/build-wsl/tools/packbeam/packbeam}"
AVM_OUT="${EXP}/partisan.avm"

mkdir -p "${EXP}"
if [[ ! -d "${PART_DIR}/.git" ]]; then
  git clone --depth 1 https://github.com/lasp-lang/partisan.git "${PART_DIR}"
fi

cd "${PART_DIR}"
cat > rebar.config <<'EOF'
{minimum_otp_vsn, "27"}.
{pre_hooks, [
    {compile, "escript priv/generate_otp_sources.escript"}
]}.
{deps, [
    {uuid, "2.0.5", {pkg, uuid_erl}},
    {types, "~> 0.1.8"},
    {opentelemetry_api, "1.2.1"},
    telemetry,
    {backoff, "1.1.6"}
]}.
{erl_opts, [debug_info]}.
{project_plugins, []}.
{plugins, []}.
EOF

rebar3 compile
mapfile -t BEAMS < <(find _build/default/lib -path '*/ebin/*.beam' | sort)
echo "packing ${#BEAMS[@]} beams -> ${AVM_OUT}"
escript "${PACKBEAM}" create --lib "${AVM_OUT}" "${BEAMS[@]}"
escript "${PACKBEAM}" list "${AVM_OUT}" | wc -l
ls -la "${AVM_OUT}"
echo "OK: ${AVM_OUT}"
