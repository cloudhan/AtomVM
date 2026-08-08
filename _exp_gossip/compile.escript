#!/usr/bin/env escript
%%! -noshell
main(_) ->
    case compile:file("gossip_membership", [report_errors, report_warnings, {outdir, "."}]) of
        {ok, _} ->
            io:format("compiled ok~n"),
            halt(0);
        error ->
            io:format("compile failed~n"),
            halt(1)
    end.
