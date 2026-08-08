%% Minimal persistent_term for AtomVM experiment (ETS-backed).
%% Pack in partisan_exp.avm *before* atomvmlib so this module wins lookup.
-module(persistent_term).
-export([get/0, get/1, get/2, put/2, erase/1]).

%% AtomVM ets has no info/1 or tab2list/1 — create once via try/catch.
ensure() ->
    case erlang:get({?MODULE, ready}) of
        true ->
            ok;
        _ ->
            try
                ets:new(?MODULE, [named_table, public, set])
            catch
                _:_ ->
                    ok
            end,
            erlang:put({?MODULE, ready}, true),
            ok
    end.

get() ->
    %% Full dump not available without ets:tab2list; experiment does not need it.
    [].

get(Key) ->
    get(Key, undefined).

get(Key, Default) ->
    ensure(),
    case ets:lookup(?MODULE, Key) of
        [{Key, Val}] ->
            Val;
        [] ->
            Default
    end.

put(Key, Value) ->
    ensure(),
    true = ets:insert(?MODULE, {Key, Value}),
    ok.

erase(Key) ->
    ensure(),
    ets:delete(?MODULE, Key).
