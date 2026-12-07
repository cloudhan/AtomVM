#!/usr/bin/env escript
%%! -noshell
%%
%% This file is part of AtomVM.
%%
%% Copyright 2026 AtomVM contributors
%%
%% Licensed under the Apache License, Version 2.0 (the "License");
%% you may not use this file except in compliance with the License.
%% You may obtain a copy of the License at
%%
%%    http://www.apache.org/licenses/LICENSE-2.0
%%
%% Unless required by applicable law or agreed to in writing, software
%% distributed under the License is distributed on an "AS IS" BASIS,
%% WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
%% See the License for the specific language governing permissions and
%% limitations under the License.
%%
%% SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
%%
%% Embeds an AtomVM .avm bundle onto an AtomVM runtime executable using the
%% universal 16-byte Little-Endian AVMPACK! trailer format:
%%   <AtomVM(.exe)> <0..7 zero align pad> <bundle.avm> <<size:64/little, "AVMPACK!">>

main([RuntimePath, AvmPath, OutPath]) ->
    {ok, RuntimeBin} = file:read_file(RuntimePath),
    {ok, AvmBin} = file:read_file(AvmPath),
    PadLen = (8 - (byte_size(RuntimeBin) rem 8)) rem 8,
    Pad = <<0:(PadLen * 8)>>,
    AvmSize = byte_size(AvmBin),
    Trailer = <<AvmSize:64/little-unsigned-integer, "AVMPACK!">>,
    ok = file:write_file(OutPath, [RuntimeBin, Pad, AvmBin, Trailer]),
    case os:type() of
        {unix, _} ->
            _ = file:change_mode(OutPath, 8#755),
            ok;
        _ ->
            ok
    end;
main(_) ->
    io:format(
        standard_error,
        "Usage: embed_avm.escript <runtime_exe> <bundle.avm> <output_exe>~n",
        []
    ),
    halt(1).
