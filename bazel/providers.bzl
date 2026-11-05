"""Providers for AtomVM, Erlang, and Elixir rules."""

BeamLibInfo = provider(
    doc = "Propagates compiled .beam files and .avm archives",
    fields = {
        "beams": "depset of File: compiled .beam files",
        "archives": "depset of File: .avm library archives",
    },
)

AvmBundleInfo = provider(
    doc = "Provides a packaged AtomVM application (.avm)",
    fields = {
        "avm": "File: the final .avm archive",
        "start_module": "string: entrypoint module name",
    },
)
