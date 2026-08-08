%
% Minimal epidemic (push-pull) gossip membership for AtomVM host experiments.
% Framing: 4-byte big-endian length + ETF payload (AtomVM has no {packet,4}).
%
% Env:
%   GOSSIP_NAME  atom name as string (default "node")
%   GOSSIP_PORT  listen port (default "9100")
%   GOSSIP_SEED  optional "ip:port" of a peer to join
%   GOSSIP_RUN_MS how long to run before exit (default "15000")
%

-module(gossip_membership).

-export([start/0, start/3]).

-define(TICK_MS, 1000).
-define(PRINT_MS, 2000).
-define(MAGIC, <<"GM1">>).

-record(state, {
    name :: atom(),
    port :: integer(),
    members :: map(),
    listen :: term(),
    %% PeerKey => Sock  (PeerKey = atom name | pending | {seed,Ip,Port})
    socks :: map(),
    %% Sock => leftover binary
    bufs :: map(),
    deadline :: integer()
}).

start() ->
    Name = list_to_atom(env_or("GOSSIP_NAME", "node")),
    Port = list_to_integer(env_or("GOSSIP_PORT", "9100")),
    Seed =
        case env_or("GOSSIP_SEED", "") of
            "" -> undefined;
            S -> parse_seed(S)
        end,
    start(Name, Port, Seed).

start(Name, Port, Seed) ->
    RunMs = list_to_integer(env_or("GOSSIP_RUN_MS", "15000")),
    io:format("gossip: starting name=~p port=~p seed=~p run_ms=~p~n", [Name, Port, Seed, RunMs]),
    {ok, Listen} = gen_tcp:listen(Port, [binary, {active, true}]),
    SelfIp = {127, 0, 0, 1},
    Now = now_ms(),
    Members0 = #{Name => {SelfIp, Port, Now}},
    State0 = #state{
        name = Name,
        port = Port,
        members = Members0,
        listen = Listen,
        socks = #{},
        bufs = #{},
        deadline = Now + RunMs
    },
    Parent = self(),
    spawn(fun() -> accept_loop(Listen, Parent) end),
    State1 =
        case Seed of
            undefined -> State0;
            {SeedIp, SeedPort} -> connect_seed(State0, SeedIp, SeedPort)
        end,
    loop(State1, Now, Now),
    ok.

env_or(Key, Default) ->
    case os:getenv(Key) of
        false -> Default;
        "" -> Default;
        V -> V
    end.

parse_seed(S0) ->
    %% AtomVM string:split/3 has no list+trailing path; use binary split.
    S = unicode:characters_to_binary(S0),
    case binary:split(S, <<":">>) of
        [HostBin, PortBin] ->
            Host = unicode:characters_to_list(HostBin),
            PortStr = unicode:characters_to_list(PortBin),
            {ok, Ip} = inet:parse_address(Host),
            {Ip, list_to_integer(PortStr)};
        _ ->
            error({bad_seed, S0})
    end.

now_ms() ->
    erlang:system_time(millisecond).

accept_loop(Listen, Parent) ->
    case gen_tcp:accept(Listen) of
        {ok, Sock} ->
            ok = gen_tcp:controlling_process(Sock, Parent),
            Parent ! {accepted, Sock},
            accept_loop(Listen, Parent);
        {error, closed} ->
            ok;
        {error, _} = E ->
            Parent ! {accept_error, E},
            timer:sleep(200),
            accept_loop(Listen, Parent)
    end.

connect_seed(State, Ip, Port) ->
    case gen_tcp:connect(Ip, Port, [binary, {active, true}]) of
        {ok, Sock} ->
            io:format("gossip: connected to seed ~p:~p~n", [Ip, Port]),
            State1 = State#state{
                socks = maps:put(pending, Sock, State#state.socks),
                bufs = maps:put(Sock, <<>>, State#state.bufs)
            },
            send_term(State1, Sock, {syn, State1#state.name, State1#state.port, members_view(State1)});
        {error, Reason} ->
            io:format("gossip: seed connect failed ~p:~p -> ~p (retry on tick)~n", [Ip, Port, Reason]),
            State#state{socks = maps:put({seed, Ip, Port}, undefined, State#state.socks)}
    end.

members_view(#state{members = M}) ->
    maps:fold(
        fun(Name, {Ip, Port, _Seen}, Acc) ->
            [{Name, Ip, Port} | Acc]
        end,
        [],
        M
    ).

loop(State, LastTick, LastPrint) ->
    Now = now_ms(),
    case Now >= State#state.deadline of
        true ->
            print_members(State),
            io:format("gossip[~p]: done members=~p~n", [
                State#state.name, lists:sort(maps:keys(State#state.members))
            ]),
            ok;
        false ->
            Timeout = max(
                50,
                min(?TICK_MS - (Now - LastTick), min(?PRINT_MS - (Now - LastPrint), State#state.deadline - Now))
            ),
            receive
                {accepted, Sock} ->
                    io:format("gossip: inbound connection~n", []),
                    StateA = State#state{bufs = maps:put(Sock, <<>>, State#state.bufs)},
                    StateB = send_term(
                        StateA, Sock, {syn, StateA#state.name, StateA#state.port, members_view(StateA)}
                    ),
                    loop(StateB, LastTick, LastPrint);
                {tcp, Sock, Data} when is_binary(Data) ->
                    State1 = ingest(State, Sock, Data),
                    loop(State1, LastTick, LastPrint);
                {tcp_closed, Sock} ->
                    io:format("gossip: peer closed~n", []),
                    loop(drop_sock(State, Sock), LastTick, LastPrint);
                {tcp_error, Sock, Reason} ->
                    io:format("gossip: tcp_error ~p~n", [Reason]),
                    loop(drop_sock(State, Sock), LastTick, LastPrint);
                {accept_error, E} ->
                    io:format("gossip: accept_error ~p~n", [E]),
                    loop(State, LastTick, LastPrint)
            after Timeout ->
                Now2 = now_ms(),
                {StateT, LastTick2} =
                    case Now2 - LastTick >= ?TICK_MS of
                        true -> {tick(State), Now2};
                        false -> {State, LastTick}
                    end,
                LastPrint2 =
                    case Now2 - LastPrint >= ?PRINT_MS of
                        true ->
                            print_members(StateT),
                            Now2;
                        false ->
                            LastPrint
                    end,
                loop(StateT, LastTick2, LastPrint2)
            end
    end.

%% ---- framing: <<Len:32, Payload/binary>> ----

send_term(State, Sock, Term) ->
    Payload = <<?MAGIC/binary, (term_to_binary(Term))/binary>>,
    Packet = <<(byte_size(Payload)):32, Payload/binary>>,
    case gen_tcp:send(Sock, Packet) of
        ok ->
            State;
        {error, Reason} ->
            io:format("gossip: send error ~p~n", [Reason]),
            drop_sock(State, Sock)
    end.

ingest(State, Sock, Data) ->
    Buf0 = maps:get(Sock, State#state.bufs, <<>>),
    Buf1 = <<Buf0/binary, Data/binary>>,
    drain_frames(State#state{bufs = maps:put(Sock, Buf1, State#state.bufs)}, Sock).

drain_frames(State, Sock) ->
    Buf = maps:get(Sock, State#state.bufs, <<>>),
    case Buf of
        <<Len:32, Rest/binary>> when byte_size(Rest) >= Len ->
            <<Payload:Len/binary, Rest2/binary>> = Rest,
            State1 = State#state{bufs = maps:put(Sock, Rest2, State#state.bufs)},
            State2 = handle_payload(State1, Sock, Payload),
            drain_frames(State2, Sock);
        _ ->
            State
    end.

handle_payload(State, Sock, <<"GM1", ETF/binary>>) ->
    handle_msg(State, Sock, binary_to_term(ETF));
handle_payload(State, _Sock, Other) ->
    io:format("gossip: bad payload ~p~n", [Other]),
    State.

handle_msg(State, Sock, {syn, PeerName, PeerPort, View}) ->
    io:format("gossip: SYN from ~p port=~p view=~p~n", [PeerName, PeerPort, View]),
    PeerIp = peer_ip(Sock),
    State1 = merge_view(State, [{PeerName, PeerIp, PeerPort} | View]),
    Socks1 = maps:put(PeerName, Sock, maps:remove(pending, State1#state.socks)),
    State2 = State1#state{socks = Socks1},
    send_term(State2, Sock, {ack, State2#state.name, State2#state.port, members_view(State2)});
handle_msg(State, Sock, {ack, PeerName, PeerPort, View}) ->
    io:format("gossip: ACK from ~p port=~p view=~p~n", [PeerName, PeerPort, View]),
    PeerIp = peer_ip(Sock),
    State1 = merge_view(State, [{PeerName, PeerIp, PeerPort} | View]),
    Socks1 = maps:put(PeerName, Sock, maps:remove(pending, State1#state.socks)),
    State1#state{socks = Socks1};
handle_msg(State, Sock, {gossip, From, View}) ->
    io:format("gossip: GOSSIP from ~p (~p entries)~n", [From, length(View)]),
    State1 = merge_view(State, View),
    %% reply with our view (push-pull)
    send_term(State1, Sock, {gossip_ack, State1#state.name, members_view(State1)});
handle_msg(State, _Sock, {gossip_ack, From, View}) ->
    io:format("gossip: GOSSIP_ACK from ~p (~p entries)~n", [From, length(View)]),
    merge_view(State, View);
handle_msg(State, _Sock, Other) ->
    io:format("gossip: unknown msg ~p~n", [Other]),
    State.

peer_ip(Sock) ->
    case inet:peername(Sock) of
        {ok, {Ip, _Port}} -> Ip;
        _ -> {0, 0, 0, 0}
    end.

merge_view(#state{members = M0} = State, View) ->
    Now = now_ms(),
    M1 = lists:foldl(
        fun
            ({Name, Ip, Port}, Acc) when is_atom(Name), is_integer(Port) ->
                maps:put(Name, {Ip, Port, Now}, Acc);
            (_, Acc) ->
                Acc
        end,
        M0,
        View
    ),
    State#state{members = M1}.

drop_sock(#state{socks = Socks, bufs = Bufs} = State, Sock) ->
    Socks1 = maps:filter(fun(_K, V) -> V =/= Sock end, Socks),
    Bufs1 = maps:remove(Sock, Bufs),
    catch gen_tcp:close(Sock),
    State#state{socks = Socks1, bufs = Bufs1}.

tick(State) ->
    gossip_once(retry_seeds(State)).

retry_seeds(#state{socks = Socks} = State) ->
    maps:fold(
        fun
            ({seed, Ip, Port}, undefined, Acc) ->
                connect_seed(Acc, Ip, Port);
            (_, _, Acc) ->
                Acc
        end,
        State,
        Socks
    ).

gossip_once(#state{socks = Socks, name = Name} = State) ->
    View = members_view(State),
    maps:fold(
        fun(Peer, Sock, Acc) ->
            case Peer of
                pending ->
                    Acc;
                {seed, _, _} ->
                    Acc;
                _ when Sock =:= undefined ->
                    Acc;
                _ ->
                    send_term(Acc, Sock, {gossip, Name, View})
            end
        end,
        State,
        Socks
    ).

print_members(#state{name = Name, members = M, socks = Socks}) ->
    Names = lists:sort(maps:keys(M)),
    Live = lists:sort([
        K
     || {K, V} <- maps:to_list(Socks),
        is_atom(K),
        K =/= pending,
        V =/= undefined
    ]),
    io:format("gossip[~p]: members=~p connections=~p~n", [Name, Names, Live]).
