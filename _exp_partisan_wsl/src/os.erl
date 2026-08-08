%% Extend AtomVM os with getenv/2 (Partisan calls os:getenv(Key, Default)).
%% Pack before atomvmlib so this module wins.
-module(os).
-export([getenv/1, getenv/2, system_time/0, system_time/1]).

getenv(VarName) ->
    erlang:nif_error(undefined).

getenv(VarName, Default) ->
    case getenv(VarName) of
        false ->
            Default;
        "" ->
            Default;
        Value ->
            Value
    end.

system_time() ->
    erlang:nif_error(undefined).

system_time(TimeUnit) ->
    erlang:nif_error(undefined).
