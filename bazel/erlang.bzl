"""Erlang compilation rules for AtomVM Bazel workspace."""

load(":providers.bzl", "BeamLibInfo")

def _erlang_library_impl(ctx):
    out_beams = []
    include_dirs = {}
    for inc in ctx.files.includes:
        include_dirs[inc.dirname] = True

    for src in ctx.files.srcs:
        if not src.basename.endswith(".erl"):
            continue
        beam_name = src.basename[:-4] + ".beam"
        beam_file = ctx.actions.declare_file(beam_name)
        out_beams.append(beam_file)

        args = ctx.actions.args()
        args.add("+debug_info")
        args.add("-o", beam_file.dirname)
        for inc_dir in include_dirs.keys():
            args.add("-I", inc_dir)
        for flag in ctx.attr.erlc_flags:
            args.add(flag)
        args.add(src)

        ctx.actions.run(
            inputs = [src] + ctx.files.includes,
            outputs = [beam_file],
            executable = ctx.executable._erlc,
            arguments = [args],
            use_default_shell_env = True,
            mnemonic = "ErlangCompile",
            progress_message = "Compiling Erlang module %{input}",
        )

    transitive_beams = [depset(out_beams)]
    transitive_avms = []

    for dep in ctx.attr.deps:
        if BeamLibInfo in dep:
            transitive_beams.append(dep[BeamLibInfo].beams)
            transitive_avms.append(dep[BeamLibInfo].archives)

    return [
        DefaultInfo(files = depset(out_beams)),
        BeamLibInfo(
            beams = depset(transitive = transitive_beams),
            archives = depset(transitive = transitive_avms),
        ),
    ]

erlang_library = rule(
    implementation = _erlang_library_impl,
    attrs = {
        "srcs": attr.label_list(allow_files = [".erl"], doc = "Erlang source files"),
        "includes": attr.label_list(allow_files = [".hrl"], doc = "Header files"),
        "deps": attr.label_list(providers = [BeamLibInfo], doc = "Erlang/Elixir library dependencies"),
        "erlc_flags": attr.string_list(default = []),
        "_erlc": attr.label(
            default = Label("@system_erlang//:erlc"),
            executable = True,
            allow_single_file = True,
            cfg = "exec",
        ),
    },
    doc = "Compiles Erlang .erl sources into .beam files.",
)
