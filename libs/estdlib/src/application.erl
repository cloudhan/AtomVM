%
% This file is part of AtomVM.
%
% Copyright 2025 Paul Guyot <pguyot@kallisys.net>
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

-module(application).
-export([
    ensure_all_started/1,
    ensure_all_started/2,
    get_all_env/1,
    get_env/2,
    get_env/3,
    get_key/2,
    load/1,
    loaded_applications/0,
    set_env/3,
    set_env/4,
    start/1,
    start/2,
    unset_env/2
]).
-export_type([start_type/0]).

-type start_type() :: normal | {takeover, Node :: node()} | {failover, Node :: node()}.

-define(ENV_TABLE, '$atomvm_application_env').

%%-----------------------------------------------------------------------------
%% @param   Application application to get the parameter value of
%% @param   Parameter parameter to get the value of
%% @returns `{ok, Value}' if set, or `undefined' if not found.
%% @doc     Retrieve the value of the configuration parameter `Parameter' for
%%          application `Application' or `undefined' if not found.
%% @end
%%-----------------------------------------------------------------------------
-spec get_env(Application :: atom(), Parameter :: atom()) -> {ok, any()} | undefined.
get_env(Application, Parameter) ->
    case table_exists() of
        false ->
            undefined;
        true ->
            case ets:lookup(?ENV_TABLE, {Application, Parameter}) of
                [{_, Value}] -> {ok, Value};
                [] -> undefined
            end
    end.

%%-----------------------------------------------------------------------------
%% @param   Application application to get the parameter value of
%% @param   Parameter parameter to get the value of
%% @param   Default default value if parameter is not found
%% @returns parameter value or default value
%% @doc     Retrieve the value of the configuration parameter `Parameter' for
%%          application `Application' or `Default' if not found.
%% @end
%%-----------------------------------------------------------------------------
-spec get_env(Application :: atom(), Parameter :: atom(), Default :: any()) -> any().
get_env(Application, Parameter, Default) ->
    case get_env(Application, Parameter) of
        {ok, Value} -> Value;
        undefined -> Default
    end.

%%-----------------------------------------------------------------------------
%% @doc Set configuration parameter `Par' for `Application'.
%% @end
%%-----------------------------------------------------------------------------
-spec set_env(Application :: atom(), Par :: atom(), Val :: any()) -> ok.
set_env(Application, Par, Val) ->
    set_env(Application, Par, Val, []).

-spec set_env(Application :: atom(), Par :: atom(), Val :: any(), Opts :: list()) -> ok.
set_env(Application, Par, Val, _Opts) ->
    ensure_table(),
    ets:insert(?ENV_TABLE, {{Application, Par}, Val}),
    ok.

-spec unset_env(Application :: atom(), Par :: atom()) -> ok.
unset_env(Application, Par) ->
    case table_exists() of
        false ->
            ok;
        true ->
            ets:delete(?ENV_TABLE, {Application, Par}),
            ok
    end.

-spec get_all_env(Application :: atom()) -> [{atom(), any()}].
get_all_env(Application) ->
    case table_exists() of
        false ->
            [];
        true ->
            [
                {Par, Val}
             || {{App, Par}, Val} <- ets:tab2list(?ENV_TABLE),
                App =:= Application
            ]
    end.

-spec ensure_all_started(Application :: atom()) -> {ok, [atom()]}.
ensure_all_started(Application) ->
    ensure_all_started(Application, temporary).

-spec ensure_all_started(Application :: atom(), Type :: atom()) -> {ok, [atom()]}.
ensure_all_started(Application, _Type) when is_atom(Application) ->
    {ok, [Application]}.

-spec start(Application :: atom()) -> ok.
start(_Application) ->
    ok.

-spec start(Application :: atom(), Type :: atom()) -> ok.
start(_Application, _Type) ->
    ok.

-spec load(Application :: atom()) -> ok.
load(_Application) ->
    ok.

-spec get_key(Application :: atom(), Key :: atom()) -> {ok, any()} | undefined.
get_key(_Application, vsn) ->
    {ok, "0.0.0"};
get_key(_Application, _Key) ->
    undefined.

-spec loaded_applications() -> [{atom(), string(), string()}].
loaded_applications() ->
    [{kernel, "AtomVM kernel", "0.0.0"}, {stdlib, "AtomVM estdlib", "0.0.0"}].

%% @private
table_exists() ->
    case ets:info(?ENV_TABLE, size) of
        undefined -> false;
        _ -> true
    end.

%% @private
ensure_table() ->
    case table_exists() of
        true ->
            ok;
        false ->
            Parent = self(),
            Ref = make_ref(),
            spawn(fun() ->
                try ets:new(?ENV_TABLE, [named_table, public, set]) of
                    _ ->
                        Parent ! {Ref, ok},
                        receive
                            stop -> ok
                        end
                catch
                    error:badarg ->
                        Parent ! {Ref, ok}
                end
            end),
            receive
                {Ref, ok} -> ok
            end
    end.
