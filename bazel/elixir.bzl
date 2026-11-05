"""Elixir compilation rules for AtomVM Bazel workspace."""

load(":providers.bzl", "BeamLibInfo")

def _elixir_library_impl(ctx):
    out_beams = []
    
    # If modules explicitly given, use them; otherwise infer from source basenames
    modules = list(ctx.attr.modules)
    if not modules:
        for src in ctx.files.srcs:
            if src.basename.endswith(".ex"):
                mod_name = src.basename[:-3]
                modules.append(mod_name)

    for mod in modules:
        beam_file = ctx.actions.declare_file("Elixir." + mod + ".beam")
        out_beams.append(beam_file)

    if out_beams:
        out_dir = out_beams[0].dirname
        args = ctx.actions.args()
        args.add("--no-docs")
        args.add("--ignore-module-conflict")
        args.add("-o", out_dir)
        for flag in ctx.attr.elixirc_flags:
            args.add(flag)
        args.add_all(ctx.files.srcs)

        ctx.actions.run(
            inputs = ctx.files.srcs,
            outputs = out_beams,
            executable = ctx.executable._elixirc,
            arguments = [args],
            use_default_shell_env = True,
            mnemonic = "ElixirCompile",
            progress_message = "Compiling Elixir sources %{input}",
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

elixir_library = rule(
    implementation = _elixir_library_impl,
    attrs = {
        "srcs": attr.label_list(allow_files = [".ex"], doc = "Elixir source files"),
        "modules": attr.string_list(default = [], doc = "Explicit Elixir module names produced (e.g. 'HelloWorld')"),
        "deps": attr.label_list(providers = [BeamLibInfo], doc = "Library dependencies"),
        "elixirc_flags": attr.string_list(default = []),
        "_elixirc": attr.label(
            default = Label("@system_elixir//:elixirc"),
            executable = True,
            allow_single_file = True,
            cfg = "exec",
        ),
    },
    doc = "Compiles Elixir .ex sources into Elixir.<Module>.beam files.",
)
