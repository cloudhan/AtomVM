%
% This file is part of AtomVM.
%
% Copyright 2026 AtomVM contributors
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

%%-----------------------------------------------------------------------------
%% @doc An ETS-backed implementation of the Erlang/OTP `persistent_term' module.
%% @end
%%-----------------------------------------------------------------------------
-module(persistent_term).

-export([
    erase/1,
    get/0,
    get/1,
    get/2,
    info/0,
    put/2
]).

-define(TABLE, '$atomvm_persistent_term').

-spec get() -> [{term(), term()}].
get() ->
    case ensure_table_readonly() of
        false -> [];
        true -> ets:tab2list(?TABLE)
    end.

-spec get(Key :: term()) -> term().
get(Key) ->
    case ensure_table_readonly() of
        false ->
            erlang:error(badarg);
        true ->
            case ets:lookup(?TABLE, Key) of
                [{_, Value}] -> Value;
                [] -> erlang:error(badarg)
            end
    end.

-spec get(Key :: term(), Default :: term()) -> term().
get(Key, Default) ->
    case ensure_table_readonly() of
        false ->
            Default;
        true ->
            case ets:lookup(?TABLE, Key) of
                [{_, Value}] -> Value;
                [] -> Default
            end
    end.

-spec put(Key :: term(), Value :: term()) -> ok.
put(Key, Value) ->
    ensure_table(),
    ets:insert(?TABLE, {Key, Value}),
    ok.

-spec erase(Key :: term()) -> boolean().
erase(Key) ->
    case ensure_table_readonly() of
        false ->
            false;
        true ->
            case ets:member(?TABLE, Key) of
                true ->
                    ets:delete(?TABLE, Key),
                    true;
                false ->
                    false
            end
    end.

-spec info() -> #{count => non_neg_integer(), memory => non_neg_integer()}.
info() ->
    case ensure_table_readonly() of
        false ->
            #{count => 0, memory => 0};
        true ->
            Count = length(ets:tab2list(?TABLE)),
            #{count => Count, memory => 0}
    end.

%% @private
ensure_table_readonly() ->
    case ets:info(?TABLE, size) of
        undefined -> false;
        _ -> true
    end.

%% @private
ensure_table() ->
    case ensure_table_readonly() of
        true ->
            ok;
        false ->
            Parent = self(),
            Ref = make_ref(),
            spawn(fun() ->
                try ets:new(?TABLE, [named_table, public, set]) of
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
