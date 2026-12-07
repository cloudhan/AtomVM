"""AtomVM packaging and self-contained execution rules."""

load(":providers.bzl", "AvmBundleInfo", "BeamLibInfo")

def _avm_bundle_impl(ctx):
    out_avm = ctx.actions.declare_file(ctx.label.name + ".avm")

    # Collect direct and transitive beams and avms
    direct_beams = ctx.files.beams
    direct_avms = ctx.files.avm_libs

    trans_beams = []
    trans_avms = []
    for dep in ctx.attr.deps:
        if BeamLibInfo in dep:
            trans_beams.append(dep[BeamLibInfo].beams)
            trans_avms.append(dep[BeamLibInfo].archives)

    all_beams = depset(direct = direct_beams, transitive = trans_beams).to_list()
    all_avms = depset(direct = direct_avms, transitive = trans_avms).to_list()

    # Deduplicate beams by basename (deps earlier take priority)
    deduped_beams = {}
    for b in all_beams:
        if b.basename not in deduped_beams:
            deduped_beams[b.basename] = b

    inputs = list(deduped_beams.values()) + all_avms

    args = ctx.actions.args()
    args.add(ctx.file._packbeam)
    args.add("create")
    if ctx.attr.start_module:
        args.add("-s", ctx.attr.start_module)
    if ctx.attr.strip_lines:
        args.add("--remove_lines")
    args.add(out_avm)
    args.add_all(inputs)

    ctx.actions.run(
        inputs = inputs + [ctx.file._packbeam],
        outputs = [out_avm],
        executable = ctx.executable._escript,
        arguments = [args],
        use_default_shell_env = True,
        mnemonic = "PackBEAM",
        progress_message = "Packaging AVM bundle %{output}",
    )

    return [
        DefaultInfo(files = depset([out_avm])),
        AvmBundleInfo(
            avm = out_avm,
            start_module = ctx.attr.start_module,
        ),
        BeamLibInfo(
            beams = depset([]),
            archives = depset([out_avm]),
        ),
    ]

avm_bundle = rule(
    implementation = _avm_bundle_impl,
    attrs = {
        "start_module": attr.string(default = "", doc = "Entry point module (start/0 or main/1)"),
        "beams": attr.label_list(allow_files = [".beam"], doc = "Individual .beam files"),
        "avm_libs": attr.label_list(allow_files = [".avm"], doc = "Subordinate .avm library archives"),
        "deps": attr.label_list(providers = [BeamLibInfo], doc = "Dependencies providing BeamLibInfo"),
        "strip_lines": attr.bool(default = False, doc = "Remove line number debug information"),
        "_packbeam": attr.label(
            default = Label("//tools/packbeam:packbeam"),
            allow_single_file = True,
        ),
        "_escript": attr.label(
            default = Label("@system_erlang//:escript"),
            executable = True,
            allow_single_file = True,
            cfg = "exec",
        ),
    },
    doc = "Packs .beam files and .avm archives into a single AtomVM .avm file using packbeam.",
)

def _atomvm_binary_impl(ctx):
    bundle_avm = ctx.attr.bundle[AvmBundleInfo].avm
    atomvm_exe = ctx.executable.atomvm
    is_windows = ctx.target_platform_has_constraint(ctx.attr._windows_constraint[platform_common.ConstraintValueInfo])

    if ctx.attr.mode == "embedded":
        out_name = ctx.label.name + (".exe" if is_windows else "")
        out_bin = ctx.actions.declare_file(out_name)

        args = ctx.actions.args()
        args.add(ctx.file._embed_script)
        args.add(atomvm_exe)
        args.add(bundle_avm)
        args.add(out_bin)

        ctx.actions.run(
            inputs = [ctx.file._embed_script, atomvm_exe, bundle_avm],
            outputs = [out_bin],
            executable = ctx.executable._escript,
            arguments = [args],
            use_default_shell_env = True,
            mnemonic = "AtomVMEmbed",
            progress_message = "Embedding AVM bundle into standalone %{output}",
        )

        return [
            DefaultInfo(
                executable = out_bin,
                files = depset([out_bin]),
            ),
        ]

    atomvm_rel = atomvm_exe.short_path
    bundle_rel = bundle_avm.short_path

    if is_windows:
        script = ctx.actions.declare_file(ctx.label.name + ".bat")
        # Normalize slashes for Windows batch matching
        atomvm_key = atomvm_rel.replace("\\", "/")
        bundle_key = bundle_rel.replace("\\", "/")
        atomvm_win = atomvm_rel.replace("/", "\\")
        bundle_win = bundle_rel.replace("/", "\\")

        content = """@echo off
setlocal enabledelayedexpansion

set ATOMVM_BIN=
set AVM_BUNDLE=

if defined RUNFILES_MANIFEST_FILE (
    for /f "usebackq tokens=1,2*" %%A in ("%RUNFILES_MANIFEST_FILE%") do (
        if "%%A"=="_main/{atomvm_key}" set ATOMVM_BIN=%%B
        if "%%A"=="_main/{bundle_key}" set AVM_BUNDLE=%%B
    )
)

if not defined ATOMVM_BIN (
    set RUNFILES_DIR=%~dp0{target_name}.bat.runfiles
    if exist "!RUNFILES_DIR!\\_main\\{atomvm_win}" (
        set ATOMVM_BIN=!RUNFILES_DIR!\\_main\\{atomvm_win}
        set AVM_BUNDLE=!RUNFILES_DIR!\\_main\\{bundle_win}
    )
)

if not defined ATOMVM_BIN (
    if exist "%~dp0..\\src\\AtomVM.exe" (
        set ATOMVM_BIN=%~dp0..\\src\\AtomVM.exe
    ) else if exist "%~dp0..\\..\\src\\AtomVM.exe" (
        set ATOMVM_BIN=%~dp0..\\..\\src\\AtomVM.exe
    )
    set AVM_BUNDLE=%~dp0{avm_basename}
)

"%ATOMVM_BIN%" "%AVM_BUNDLE%" %*
""".format(
            atomvm_key = atomvm_key,
            bundle_key = bundle_key,
            atomvm_win = atomvm_win,
            bundle_win = bundle_win,
            target_name = ctx.label.name,
            avm_basename = bundle_avm.basename,
        )
    else:
        script = ctx.actions.declare_file(ctx.label.name)
        content = """#!/usr/bin/env bash
set -euo pipefail

ATOMVM_BIN=""
AVM_BUNDLE=""

if [[ -f "${{RUNFILES_MANIFEST_FILE:-}}" ]]; then
    ATOMVM_BIN="$(grep -F "_main/{atomvm} " "$RUNFILES_MANIFEST_FILE" | cut -d' ' -f2-)"
    AVM_BUNDLE="$(grep -F "_main/{bundle} " "$RUNFILES_MANIFEST_FILE" | cut -d' ' -f2-)"
elif [[ -d "$0.runfiles" ]]; then
    ATOMVM_BIN="$0.runfiles/_main/{atomvm}"
    AVM_BUNDLE="$0.runfiles/_main/{bundle}"
elif [[ -f "$(dirname "$0")/../src/AtomVM" ]]; then
    ATOMVM_BIN="$(dirname "$0")/../src/AtomVM"
    AVM_BUNDLE="$(dirname "$0")/{avm_basename}"
fi

if [[ -z "$ATOMVM_BIN" && -n "${{RUNFILES_DIR:-}}" ]]; then
    ATOMVM_BIN="$RUNFILES_DIR/_main/{atomvm}"
    AVM_BUNDLE="$RUNFILES_DIR/_main/{bundle}"
fi

exec "$ATOMVM_BIN" "$AVM_BUNDLE" "$@"
""".format(
            atomvm = atomvm_rel,
            bundle = bundle_rel,
            avm_basename = bundle_avm.basename,
        )

    ctx.actions.write(
        output = script,
        content = content,
        is_executable = True,
    )

    runfiles = ctx.runfiles(files = [atomvm_exe, bundle_avm])
    return [
        DefaultInfo(
            executable = script,
            runfiles = runfiles,
            files = depset([bundle_avm, script]),
        ),
    ]

atomvm_binary = rule(
    implementation = _atomvm_binary_impl,
    executable = True,
    attrs = {
        "bundle": attr.label(mandatory = True, providers = [AvmBundleInfo], doc = "avm_bundle target to run"),
        "mode": attr.string(
            default = "wrapper",
            values = ["wrapper", "embedded"],
            doc = "Execution mode: 'wrapper' emits a runfiles launcher, 'embedded' produces a single portable executable with an AVMPACK! trailer.",
        ),
        "atomvm": attr.label(
            default = Label("//src:AtomVM"),
            executable = True,
            cfg = "target",
            doc = "AtomVM executable",
        ),
        "_embed_script": attr.label(
            default = Label("//bazel:embed_avm.escript"),
            allow_single_file = True,
        ),
        "_escript": attr.label(
            default = Label("@system_erlang//:escript"),
            executable = True,
            allow_single_file = True,
            cfg = "exec",
        ),
        "_windows_constraint": attr.label(
            default = "@platforms//os:windows",
        ),
    },
    doc = "Generates either a runfiles wrapper or a portable single-file standalone executable combining AtomVM and the packed .avm.",
)
