%% Small experiment driver for partisan.avm on AtomVM (Linux + Windows).
%%
%% Load order (first pack wins module lookup):
%%   AtomVM partisan_exp.avm partisan.avm atomvmlib.avm
%%
%% Env:
%%   GOSSIP_NAME, GOSSIP_PORT, GOSSIP_SEED, GOSSIP_RUN_MS
-module(partisan_exp).

-export([start/0]).

start() ->
    io:format("~n=== partisan_exp on AtomVM ===~n", []),
    io:format("env: GOSSIP_NAME=~p PORT=~p SEED=~p RUN_MS=~p~n", [
        os:getenv("GOSSIP_NAME"),
        os:getenv("GOSSIP_PORT"),
        os:getenv("GOSSIP_SEED"),
        os:getenv("GOSSIP_RUN_MS")
    ]),
    inventory(),
    configure(),
    case try_partisan_start() of
        {ok, Info} ->
            io:format("PARTISAN_START: ok ~p~n", [Info]),
            post_start(),
            hold();
        {error, Why} ->
            io:format("PARTISAN_START: failed ~p~n", [Why]),
            io:format("Falling back to mini TCP membership.~n", []),
            fallback_membership()
    end.

inventory() ->
    Mods = [
        partisan,
        partisan_app,
        partisan_config,
        partisan_sup,
        partisan_peer_service,
        partisan_pluggable_peer_service_manager,
        partisan_gen_server,
        partisan_gen_statem,
        partisan_gen_supervisor,
        uuid,
        telemetry,
        backoff,
        application,
        persistent_term
    ],
    io:format("-- module inventory --~n", []),
    lists:foreach(
        fun(M) ->
            R = code:ensure_loaded(M),
            io:format("  ~p -> ~p~n", [M, R])
        end,
        Mods
    ).

configure() ->
    Name =
        case os:getenv("GOSSIP_NAME") of
            false ->
                list_to_atom("atomvm@" ++ ip_string());
            "" ->
                list_to_atom("atomvm@" ++ ip_string());
            S ->
                list_to_atom(S ++ "@" ++ ip_string())
        end,
    Port =
        case os:getenv("GOSSIP_PORT") of
            false -> 18000;
            "" -> 18000;
            PS -> list_to_integer(PS)
        end,
    application:set_env(partisan, name, Name),
    application:set_env(partisan, peer_port, Port),
    application:set_env(partisan, listen_addrs, [#{ip => {0, 0, 0, 0}, port => Port}]),
    application:set_env(partisan, peer_service_manager, partisan_pluggable_peer_service_manager),
    application:set_env(partisan, connect_disterl, false),
    application:set_env(partisan, tls, false),
    io:format("configured name=~p peer_port=~p~n", [Name, Port]),
    ok.

ip_string() ->
    "127.0.0.1".

try_partisan_start() ->
    %% Run in a monitored child so supervisor/init crashes do not kill the experiment.
    Parent = self(),
    {Pid, Ref} = spawn_monitor(fun() ->
        Result =
            try
                case partisan:start() of
                    ok ->
                        {ok, started};
                    {ok, Apps} ->
                        {ok, Apps};
                    Other ->
                        {error, Other}
                end
            catch
                C:E:S ->
                    {error, {C, E, lists:sublist(S, 8)}}
            end,
        Parent ! {partisan_start_result, self(), Result}
    end),
    receive
        {partisan_start_result, Pid, Result} ->
            demonitor(Ref, [flush]),
            Result;
        {'DOWN', Ref, process, Pid, Reason} ->
            {error, {exit, Reason}}
    after 15000 ->
        demonitor(Ref, [flush]),
        exit(Pid, kill),
        {error, timeout}
    end.

post_start() ->
    try
        io:format("partisan:nodes() -> ~p~n", [partisan:nodes()])
    catch
        C:E ->
            io:format("partisan:nodes() failed ~p:~p~n", [C, E])
    end,
    try
        io:format("partisan:node() -> ~p~n", [partisan:node()])
    catch
        C2:E2 ->
            io:format("partisan:node() failed ~p:~p~n", [C2, E2])
    end.

hold() ->
    Ms = run_ms(8000),
    io:format("holding ~p ms (PARTISAN path)~n", [Ms]),
    timer:sleep(Ms),
    io:format("partisan_exp done~n", []),
    ok.

run_ms(Default) ->
    case os:getenv("GOSSIP_RUN_MS") of
        false -> Default;
        "" -> Default;
        S -> list_to_integer(S)
    end.

%% ------------------------------------------------------------------
%% Fallback membership if Partisan cannot start on AtomVM
%% ------------------------------------------------------------------
fallback_membership() ->
    Name =
        case os:getenv("GOSSIP_NAME") of
            false -> fallback;
            "" -> fallback;
            S -> list_to_atom(S)
        end,
    Port =
        case os:getenv("GOSSIP_PORT") of
            false -> 9100;
            "" -> 9100;
            PS -> list_to_integer(PS)
        end,
    Seed =
        case os:getenv("GOSSIP_SEED") of
            false -> undefined;
            "" -> undefined;
            SeedS -> parse_seed(SeedS)
        end,
    RunMs = run_ms(12000),
    io:format("fallback: name=~p port=~p seed=~p run_ms=~p~n", [Name, Port, Seed, RunMs]),
    {ok, Listen} = gen_tcp:listen(Port, [binary, {active, true}]),
    Parent = self(),
    spawn(fun() -> accept_loop(Listen, Parent) end),
    case Seed of
        {Ip, Sp} ->
            case gen_tcp:connect(Ip, Sp, [binary, {active, true}]) of
                {ok, Sock} ->
                    io:format("fallback: connected seed~n", []),
                    send_term(Sock, {hello, Name, Port}),
                    loop(Name, #{Name => true}, Sock, now_ms() + RunMs);
                {error, R} ->
                    io:format("fallback: seed failed ~p, listening only~n", [R]),
                    loop(Name, #{Name => true}, undefined, now_ms() + RunMs)
            end;
        undefined ->
            loop(Name, #{Name => true}, undefined, now_ms() + RunMs)
    end.

parse_seed(S0) ->
    S = unicode:characters_to_binary(S0),
    case binary:split(S, <<":">>) of
        [H, P] ->
            {ok, Ip} = inet:parse_address(unicode:characters_to_list(H)),
            {Ip, list_to_integer(unicode:characters_to_list(P))};
        _ ->
            error({bad_seed, S0})
    end.

accept_loop(L, Parent) ->
    case gen_tcp:accept(L) of
        {ok, Sock} ->
            ok = gen_tcp:controlling_process(Sock, Parent),
            Parent ! {accepted, Sock},
            accept_loop(L, Parent);
        _ ->
            ok
    end.

loop(Name, Members, Peer, Deadline) ->
    Now = now_ms(),
    case Now >= Deadline of
        true ->
            io:format("fallback done members=~p~n", [lists:sort(maps:keys(Members))]),
            ok;
        false ->
            receive
                {accepted, Sock} ->
                    io:format("fallback: inbound~n", []),
                    send_term(Sock, {hello, Name, 0}),
                    loop(Name, Members, Sock, Deadline);
                {tcp, Sock, Data} ->
                    Members1 = handle_bin(Name, Members, Sock, Data),
                    loop(Name, Members1, Peer, Deadline);
                {tcp_closed, _} ->
                    loop(Name, Members, undefined, Deadline);
                {tcp_error, _, _} ->
                    loop(Name, Members, undefined, Deadline)
            after 1000 ->
                case Peer of
                    undefined ->
                        ok;
                    Sock ->
                        send_term(Sock, {members, Name, maps:keys(Members)})
                end,
                io:format("fallback[~p]: members=~p~n", [Name, lists:sort(maps:keys(Members))]),
                loop(Name, Members, Peer, Deadline)
            end
    end.

handle_bin(Name, Members, Sock, Bin) ->
    try binary_to_term(Bin) of
        {hello, PeerName, _Port} ->
            io:format("fallback: hello from ~p~n", [PeerName]),
            send_term(Sock, {members, Name, maps:keys(Members)}),
            maps:put(PeerName, true, Members);
        {members, PeerName, List} ->
            M1 = maps:put(PeerName, true, Members),
            lists:foldl(fun(N, Acc) -> maps:put(N, true, Acc) end, M1, List);
        Other ->
            io:format("fallback: msg ~p~n", [Other]),
            Members
    catch
        _:_ ->
            Members
    end.

send_term(Sock, Term) ->
    catch gen_tcp:send(Sock, term_to_binary(Term)),
    ok.

now_ms() ->
    erlang:system_time(millisecond).
