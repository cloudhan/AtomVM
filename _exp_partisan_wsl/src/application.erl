%% Enriched application stub for AtomVM + Partisan experiment.
%% Provides get/set_env storage and ensure_all_started/1.
%% Pack before atomvmlib so this overrides estdlib's no-op get_env.
-module(application).
-export([
    get_env/1,
    get_env/2,
    get_env/3,
    set_env/2,
    set_env/3,
    ensure_all_started/1,
    ensure_all_started/2,
    start/1,
    start/2,
    stop/1,
    which_applications/0,
    get_application/0,
    get_application/1,
    load/1,
    unload/1
]).
-export_type([start_type/0]).

-type start_type() :: normal | {takeover, node()} | {failover, node()}.

-define(TAB, application_env).

%% AtomVM ets has no info/1 — create once via try/catch + process dict.
ensure() ->
    case erlang:get({?TAB, ready}) of
        true ->
            ok;
        _ ->
            try
                ets:new(?TAB, [named_table, public, set])
            catch
                _:_ ->
                    ok
            end,
            erlang:put({?TAB, ready}, true),
            ok
    end.

get_env(Parameter) ->
    get_env(partisan, Parameter, undefined).

get_env(Application, Parameter) ->
    get_env(Application, Parameter, undefined).

get_env(Application, Parameter, Default) ->
    ensure(),
    case ets:lookup(?TAB, {Application, Parameter}) of
        [{{Application, Parameter}, Val}] ->
            Val;
        [] ->
            Default
    end.

set_env(Application, Pairs) when is_list(Pairs) ->
    lists:foreach(fun({K, V}) -> set_env(Application, K, V) end, Pairs),
    ok.

set_env(Application, Parameter, Value) ->
    ensure(),
    true = ets:insert(?TAB, {{Application, Parameter}, Value}),
    ok.

ensure_all_started(App) ->
    ensure_all_started(App, temporary).

ensure_all_started(App, _Type) when is_atom(App) ->
    ensure(),
    case App of
        partisan ->
            start_partisan();
        kernel ->
            {ok, [kernel]};
        stdlib ->
            {ok, [stdlib]};
        _ ->
            start_generic(App)
    end.

start_partisan() ->
    case erlang:whereis(partisan_sup) of
        undefined ->
            case partisan_app:start(normal, []) of
                {ok, _Pid} ->
                    {ok, [partisan]};
                {error, {already_started, _}} ->
                    {ok, [partisan]};
                {error, Reason} ->
                    {error, {partisan, Reason}};
                Other ->
                    {error, {partisan, Other}}
            end;
        _Pid ->
            {ok, [partisan]}
    end.

start_generic(App) ->
    Mod = list_to_atom(atom_to_list(App) ++ "_app"),
    case code:ensure_loaded(Mod) of
        {module, Mod} ->
            case Mod:start(normal, []) of
                {ok, _} ->
                    {ok, [App]};
                {error, {already_started, _}} ->
                    {ok, [App]};
                Other ->
                    {error, {App, Other}}
            end;
        {error, _} ->
            {error, {not_loaded, App}}
    end.

start(App) ->
    ensure_all_started(App).

start(App, _Type) ->
    ensure_all_started(App).

stop(App) when is_atom(App) ->
    Mod = list_to_atom(atom_to_list(App) ++ "_app"),
    case code:ensure_loaded(Mod) of
        {module, Mod} ->
            catch Mod:stop([]),
            ok;
        _ ->
            ok
    end.

which_applications() ->
    [].

get_application() ->
    undefined.

get_application(_Pid) ->
    undefined.

load(_App) ->
    ok.

unload(_App) ->
    ok.
