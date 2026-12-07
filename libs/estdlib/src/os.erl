%
% This file is part of AtomVM.
%
% Copyright 2025 Jakub Gonet <jakub.gonet@swmansion.com>
%
% Licensed under the Apache License, Version 2.0 (the "License");
% you may not use this file except in compliance with the License.
% You may obtain a copy of the License at
%
%    http://www.apache.org/licenses/LICENSE-2.0
%
% Unless required by applicable law or agreed to in writing, software
% distributed under the License is distributed on an "AS IS" BASIS,
% WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
% See the License for the specific language governing permissions and
% limitations under the License.
%
% SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
%
-module(os).

-export([getenv/1, getenv/2, system_time/0, system_time/1, type/0]).

%%-----------------------------------------------------------------------------
%% @param   Name name of the environment variable
%% @returns the value of environment variable or false if unset
%% @doc     Get an environment variable value if defined
%% @end
%%-----------------------------------------------------------------------------
-spec getenv(Name :: nonempty_string()) -> nonempty_string() | false.
getenv(_VarName) ->
    erlang:nif_error(undefined).

%%-----------------------------------------------------------------------------
%% @param   Name name of the environment variable
%% @param   Default value to return when unset
%% @returns the value of environment variable or Default if unset
%% @doc     Get an environment variable value with a default fallback.
%% @end
%%-----------------------------------------------------------------------------
-spec getenv(Name :: nonempty_string(), Default :: term()) -> string() | term().
getenv(VarName, Default) ->
    case os:getenv(VarName) of
        false -> Default;
        Value -> Value
    end.

%%-----------------------------------------------------------------------------
%% @returns `{Osfamily, Osname}' tuple identifying the host OS.
%% @doc     Return the operating system family and name.
%% @end
%%-----------------------------------------------------------------------------
-spec type() -> {win32, nt} | {unix, atom()} | {atom(), atom()}.
type() ->
    case atomvm:platform() of
        generic_win32 -> {win32, nt};
        generic_unix -> {unix, generic_unix};
        Other -> {Other, atomvm}
    end.

%%-----------------------------------------------------------------------------
%% @returns An integer representing system time.
%% @doc     Returns the current OS system time in native time unit.
%% @end
%%-----------------------------------------------------------------------------
-spec system_time() -> integer().
system_time() ->
    erlang:nif_error(undefined).

%%-----------------------------------------------------------------------------
%% @returns An integer representing system time.
%% @doc     Returns the current OS system time in the time unit.
%% @end
%%-----------------------------------------------------------------------------
-spec system_time(TimeUnit :: erlang:time_unit()) -> integer().
system_time(_TimeUnit) ->
    erlang:nif_error(undefined).
