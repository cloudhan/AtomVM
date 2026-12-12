%
% This file is part of AtomVM.
%
% Copyright 2018-2022 Davide Bettio <davide@uninstall.it>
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

-module(inet).

-export([port/1, close/1, sockname/1, peername/1, getaddr/2]).
-export([ntoa/1, parse_address/1, parse_ipv4_address/1, parse_ipv4strict_address/1]).
-export([parse_ipv6_address/1, parse_ipv6strict_address/1]).

-include("inet-priv.hrl").

-type moniker() :: ?GEN_TCP_MONIKER | ?GEN_UDP_MONIKER.
-type socket_impl() :: any().
-type socket() :: {moniker(), socket_impl(), module()}.
-type port_number() :: 0..65535.
-type ip_address() :: ip4_address() | ip6_address().
-type ip4_address() :: {0..255, 0..255, 0..255, 0..255}.
-type ip6_address() ::
    {0..65535, 0..65535, 0..65535, 0..65535, 0..65535, 0..65535, 0..65535, 0..65535}.
-type hostname() :: atom() | string().
-type address_family() :: inet | inet6.

-export_type([socket/0, port_number/0, ip_address/0, ip4_address/0, ip6_address/0, hostname/0, address_family/0]).

%%-----------------------------------------------------------------------------
%% @param   Socket the socket from which to obtain the port number
%% @returns the port number associated with the local socket
%% @doc     Retrieve the actual port number to which the socket is bound.
%%          This function is useful if the port assignment is done by the
%%          operating system.
%% @end
%%-----------------------------------------------------------------------------
-spec port(Socket :: socket()) -> port_number().
port({Moniker, Socket, Module}) when
    Moniker =:= ?GEN_TCP_MONIKER orelse Moniker =:= ?GEN_UDP_MONIKER
->
    Module:port(Socket).

%%-----------------------------------------------------------------------------
%% @param   Socket the socket to close
%% @returns ok.
%% @doc     Close the socket.
%% @end
%%-----------------------------------------------------------------------------
-spec close(Socket :: socket()) -> ok.
close({Moniker, Socket, Module}) when
    Moniker =:= ?GEN_TCP_MONIKER orelse Moniker =:= ?GEN_UDP_MONIKER
->
    Module:close(Socket).

%%-----------------------------------------------------------------------------
%% @param   Socket the socket
%% @returns The address and port of the local end of an established connection.
%% @doc     The address and port representing the "local" end of a connection.
%%          This function should be called on a running socket instance.
%% @end
%%-----------------------------------------------------------------------------
-spec sockname(Socket :: socket()) ->
    {ok, {ip_address(), port_number()}} | {error, Reason :: term()}.
sockname({Moniker, Socket, Module}) when
    Moniker =:= ?GEN_TCP_MONIKER orelse Moniker =:= ?GEN_UDP_MONIKER
->
    Module:sockname(Socket).

%%-----------------------------------------------------------------------------
%% @param   Socket the socket
%% @returns The address and port of the remote end of an established connection.
%% @doc     The address and port representing the "remote" end of a connection.
%%          This function should be called on a running socket instance.
%% @end
%%-----------------------------------------------------------------------------
-spec peername(Socket :: socket()) ->
    {ok, {ip_address(), port_number()}} | {error, Reason :: term()}.
peername({?GEN_TCP_MONIKER, Socket, Module}) ->
    Module:peername(Socket).

%%-----------------------------------------------------------------------------
%% @param   Name the name to resolve
%% @param   Family the family to resolve it to
%% @returns The address or an error tuple.
%% @doc     Get the IP address associated with a given name.
%% @end
%%-----------------------------------------------------------------------------
-spec getaddr(Name :: ip_address() | hostname(), Family :: address_family()) ->
    {ok, ip_address()} | {error, Reason :: term()}.
getaddr({A, B, C, D} = Name, Family) when
    is_integer(A) andalso A >= 0 andalso A < 256 andalso
        is_integer(B) andalso B >= 0 andalso B < 256 andalso
        is_integer(C) andalso C >= 0 andalso C < 256 andalso
        is_integer(D) andalso D >= 0 andalso D < 256
->
    case Family of
        inet -> {ok, Name};
        inet6 -> {error, einval};
        _ -> {error, einval}
    end;
getaddr({A, B, C, D, E, F, G, H} = Name, Family) when
    is_integer(A) andalso A >= 0 andalso A =< 65535 andalso
        is_integer(B) andalso B >= 0 andalso B =< 65535 andalso
        is_integer(C) andalso C >= 0 andalso C =< 65535 andalso
        is_integer(D) andalso D >= 0 andalso D =< 65535 andalso
        is_integer(E) andalso E >= 0 andalso E =< 65535 andalso
        is_integer(F) andalso F >= 0 andalso F =< 65535 andalso
        is_integer(G) andalso G >= 0 andalso G =< 65535 andalso
        is_integer(H) andalso H >= 0 andalso H =< 65535
->
    case Family of
        inet6 -> {ok, Name};
        inet -> {error, einval};
        _ -> {error, einval}
    end;
getaddr(Name, Family) when is_atom(Name) ->
    getaddr(atom_to_list(Name), Family);
getaddr(Name, Family) when is_list(Name), Family =:= inet orelse Family =:= inet6 ->
    try net:getaddrinfo(Name) of
        {ok, Results} ->
            Filtered = [Addr || #{family := F, addr := #{addr := Addr}} <- Results, F =:= Family],
            case Filtered of
                [] -> {error, nxdomain};
                [IPAddr | _] -> {ok, IPAddr}
            end;
        {error, eainoname} ->
            case string:split(Name, ".") of
                [Name] ->
                    % BEAM succeeds to resolve short names even if gethostbyname(2) fails.
                    % Work around for distribution by trying to add .local suffix.
                    case net:getaddrinfo(Name ++ ".local") of
                        {ok, ResultsLocal} ->
                            FilteredLocal = [
                                Addr
                             || #{family := F, addr := #{addr := Addr}} <- ResultsLocal,
                                F =:= Family,
                                Addr =:= {127, 0, 0, 1} orelse Addr =:= {0, 0, 0, 0, 0, 0, 0, 1}
                            ],
                            case FilteredLocal of
                                [] -> {error, nxdomain};
                                [LocalIPAddr | _] -> {ok, LocalIPAddr}
                            end;
                        _ ->
                            {error, nxdomain}
                    end;
                _ ->
                    {error, nxdomain}
            end;
        {error, -5} ->
            {error, nxdomain};
        {error, _} = Err ->
            Err
    catch
        error:function_clause ->
            {error, einval}
    end;
getaddr(_Name, _Family) ->
    {error, einval}.

%%-----------------------------------------------------------------------------
%% @param   IpAddress an IPv4 or IPv6 address tuple
%% @returns a string representation of the IP address, or `{error, einval}'
%%          if the argument is not a valid address.
%% @doc     Convert an IP address to a string.
%%
%%          IPv4 uses dotted-decimal form. IPv6 uses lowercase hex hextets with
%%          a single `::' compression of the longest zero run (OTP-compatible
%%          enough for common addresses).
%% @end
%%-----------------------------------------------------------------------------
-spec ntoa(IpAddress :: ip_address()) -> string() | {error, einval}.
ntoa({A, B, C, D} = Addr) ->
    case is_ipv4_address(Addr) of
        true ->
            integer_to_list(A) ++ "." ++ integer_to_list(B) ++ "." ++ integer_to_list(C) ++ "." ++
                integer_to_list(D);
        false ->
            {error, einval}
    end;
ntoa({A, B, C, D, E, F, G, H} = Addr) ->
    case is_ipv6_address(Addr) of
        true ->
            ntoa_ipv6([A, B, C, D, E, F, G, H]);
        false ->
            {error, einval}
    end;
ntoa(_) ->
    {error, einval}.

%%-----------------------------------------------------------------------------
%% @param   Address a string representation of an IPv4 or IPv6 address
%% @returns `{ok, Address}' if the string is valid, or `{error, einval}'.
%% @doc     Parse an IP address string to an `ip_address()'.
%%
%%          Tries strict IPv4 first, then IPv6 (with `::' compression).
%% @end
%%-----------------------------------------------------------------------------
-spec parse_address(Address :: string()) -> {ok, ip_address()} | {error, einval}.
parse_address(AddrString) ->
    case parse_ipv4strict_address(AddrString) of
        {ok, _} = Ok ->
            Ok;
        {error, einval} ->
            parse_ipv6strict_address(AddrString)
    end.

%%-----------------------------------------------------------------------------
%% @param   Address a string representation of an IPv4 address
%% @returns `{ok, IPv4Address}' if the string is a valid strict IPv4 address,
%%          or `{error, einval}' otherwise.
%% @doc     Parse an IPv4 address string to an `ip4_address()'.
%%
%%          This function is an alias for `parse_ipv4strict_address/1'.
%%
%%          <b>Note:</b> Unlike Erlang/OTP, this function behaves like
%%          `parse_ipv4strict_address/1' and only accepts strict dotted-decimal
%%          IPv4 addresses with exactly four fields.  Short form addresses such
%%          as `"127.1"' or `"0x7f000001"' are not supported. Leading zeros are
%%          not supported as well, so `"127.0.0.001"' is not allowed.
%% @end
%%-----------------------------------------------------------------------------
-spec parse_ipv4_address(Address :: string()) -> {ok, ip4_address()} | {error, einval}.
parse_ipv4_address(AddrString) ->
    parse_ipv4strict_address(AddrString).

%%-----------------------------------------------------------------------------
%% @param   Address a string representation of a strict IPv4 address
%% @returns `{ok, IPv4Address}' if the string is a valid strict IPv4 address,
%%          or `{error, einval}' otherwise.
%% @doc     Parse a strict IPv4 address string to an `ip4_address()'.
%%
%%          Requires an IPv4 address string containing exactly four decimal
%%          fields separated by dots, where each field is in the range 0-255.
%%          For example: `"192.168.0.1"' or `"127.0.0.1"'.
%%
%%          Short form addresses such as `"127.1"' or hexadecimal notation
%%          such as `"0x7f000001"' are not accepted.
%% @end
%%-----------------------------------------------------------------------------
-spec parse_ipv4strict_address(Address :: string()) -> {ok, ip4_address()} | {error, einval}.
parse_ipv4strict_address(AddrString) ->
    case string:split(AddrString, ".", all) of
        [A, B, C, D] ->
            try
                has_no_leading_zeros(A),
                has_no_leading_zeros(B),
                has_no_leading_zeros(C),
                has_no_leading_zeros(D),
                MaybeAddr = {
                    list_to_integer(A), list_to_integer(B), list_to_integer(C), list_to_integer(D)
                },
                case is_ipv4_address(MaybeAddr) of
                    true -> {ok, MaybeAddr};
                    false -> {error, einval}
                end
            catch
                error:badarg -> {error, einval}
            end;
        _ ->
            {error, einval}
    end.

has_no_leading_zeros([$0]) ->
    ok;
has_no_leading_zeros([H | _T]) when H =/= $0 ->
    ok;
has_no_leading_zeros(_) ->
    error(badarg).

is_ipv4_address({A, B, C, D}) when
    is_integer(A) andalso A >= 0 andalso A < 256 andalso
        is_integer(B) andalso B >= 0 andalso B < 256 andalso
        is_integer(C) andalso C >= 0 andalso C < 256 andalso
        is_integer(D) andalso D >= 0 andalso D < 256
->
    true;
is_ipv4_address(_) ->
    false.

%%-----------------------------------------------------------------------------
%% @param   Address a string representation of an IPv6 address
%% @returns `{ok, IPv6Address}' or `{error, einval}'.
%% @doc     Parse an IPv6 address string (alias of parse_ipv6strict_address/1).
%% @end
%%-----------------------------------------------------------------------------
-spec parse_ipv6_address(Address :: string()) -> {ok, ip6_address()} | {error, einval}.
parse_ipv6_address(AddrString) ->
    parse_ipv6strict_address(AddrString).

%%-----------------------------------------------------------------------------
%% @param   Address a string representation of an IPv6 address
%% @returns `{ok, IPv6Address}' or `{error, einval}'.
%% @doc     Parse a strict IPv6 address (hex hextets, optional single `::').
%% @end
%%-----------------------------------------------------------------------------
-spec parse_ipv6strict_address(Address :: string()) -> {ok, ip6_address()} | {error, einval}.
parse_ipv6strict_address(AddrString) when is_list(AddrString) ->
    case string:find(AddrString, ".") of
        nomatch ->
            try
                {ok, list_to_ipv6(AddrString)}
            catch
                error:_ -> {error, einval}
            end;
        _ ->
            %% Dotted (IPv4-mapped) forms not supported in this subset.
            {error, einval}
    end;
parse_ipv6strict_address(_) ->
    {error, einval}.

is_ipv6_address({A, B, C, D, E, F, G, H}) when
    is_integer(A) andalso A >= 0 andalso A =< 65535 andalso
        is_integer(B) andalso B >= 0 andalso B =< 65535 andalso
        is_integer(C) andalso C >= 0 andalso C =< 65535 andalso
        is_integer(D) andalso D >= 0 andalso D =< 65535 andalso
        is_integer(E) andalso E >= 0 andalso E =< 65535 andalso
        is_integer(F) andalso F >= 0 andalso F =< 65535 andalso
        is_integer(G) andalso G >= 0 andalso G =< 65535 andalso
        is_integer(H) andalso H >= 0 andalso H =< 65535
->
    true;
is_ipv6_address(_) ->
    false.

%% @private
ntoa_ipv6(Hextets) ->
    {Start, Len} = longest_zero_run(Hextets),
    case Len >= 2 of
        true ->
            Before =
                case Start of
                    1 -> [];
                    _ -> lists:sublist(Hextets, Start - 1)
                end,
            After = lists:nthtail(Start + Len - 1, Hextets),
            join_hextets(Before) ++ "::" ++ join_hextets(After);
        false ->
            join_hextets(Hextets)
    end.

%% @private Start is 1-based index of run; Len is length. {0,0} if none.
longest_zero_run(Hextets) ->
    longest_zero_run(Hextets, 1, 0, 0, 0, 0).

longest_zero_run([], _Idx, CurStart, CurLen, BestStart, BestLen) ->
    case CurLen > BestLen of
        true -> {CurStart, CurLen};
        false -> {BestStart, BestLen}
    end;
longest_zero_run([0 | T], Idx, 0, 0, BestStart, BestLen) ->
    longest_zero_run(T, Idx + 1, Idx, 1, BestStart, BestLen);
longest_zero_run([0 | T], Idx, CurStart, CurLen, BestStart, BestLen) ->
    longest_zero_run(T, Idx + 1, CurStart, CurLen + 1, BestStart, BestLen);
longest_zero_run([_ | T], Idx, CurStart, CurLen, BestStart, BestLen) ->
    {BS, BL} =
        case CurLen > BestLen of
            true -> {CurStart, CurLen};
            false -> {BestStart, BestLen}
        end,
    longest_zero_run(T, Idx + 1, 0, 0, BS, BL).

%% @private OTP inet:ntoa uses lowercase hex digits.
join_hextets([]) ->
    "";
join_hextets([H | T]) ->
    join_hextets_1(T, hextet_to_list(H)).

%% @private
join_hextets_1([], Acc) ->
    Acc;
join_hextets_1([H | T], Acc) ->
    join_hextets_1(T, Acc ++ [$: | hextet_to_list(H)]).

%% @private
hextet_to_list(H) ->
    [tolower_hex(C) || C <- integer_to_list(H, 16)].

%% @private
tolower_hex(C) when C >= $A, C =< $F ->
    C + ($a - $A);
tolower_hex(C) ->
    C.

%% @private Expand IPv6 textual form to an 8-tuple.
list_to_ipv6(Str) ->
    case string:split(Str, "::", all) of
        [Only] ->
            Parts = split_hextets(Only),
            case length(Parts) of
                8 -> list_to_tuple([parse_hextet(P) || P <- Parts]);
                _ -> error(badarg)
            end;
        [Left, Right] ->
            LParts = split_hextets(Left),
            RParts = split_hextets(Right),
            Need = 8 - (length(LParts) + length(RParts)),
            case Need >= 1 of
                true ->
                    Zeros = lists:duplicate(Need, 0),
                    list_to_tuple(
                        [parse_hextet(P) || P <- LParts] ++ Zeros ++ [parse_hextet(P) || P <- RParts]
                    );
                false ->
                    error(badarg)
            end;
        _ ->
            %% More than one ::
            error(badarg)
    end.

%% @private
split_hextets("") ->
    [];
split_hextets(S) ->
    string:split(S, ":", all).

%% @private
parse_hextet(S) when is_list(S), S =/= "" ->
    case length(S) > 4 of
        true ->
            error(badarg);
        false ->
            V = list_to_integer(S, 16),
            case V >= 0 andalso V =< 65535 of
                true -> V;
                false -> error(badarg)
            end
    end;
parse_hextet(_) ->
    error(badarg).
