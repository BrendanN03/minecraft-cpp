# Minimal Minecraft Java Server in C++

This C++20 server targets Minecraft Java Edition 1.21.1 (protocol 767). It
listens on `127.0.0.1:25565` and handles server-list status, ping/pong, local
offline Login and Configuration, and movement-driven chunk streaming in a flat world.

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Warnings are enabled for Clang and GCC. To add AddressSanitizer and
UndefinedBehaviorSanitizer on a supported compiler:

```sh
cmake -S . -B build-sanitize -DCMAKE_BUILD_TYPE=Debug \
  -DMINECRAFT_ENABLE_SANITIZERS=ON
cmake --build build-sanitize
ctest --test-dir build-sanitize --output-on-failure
```

## Run

```sh
./build/minecraft_server
```

Then open Minecraft Java Edition 1.21.1, choose Multiplayer, add
`127.0.0.1:25565`, and refresh the server list. Join the server to enter the
flat world in Survival mode with full hearts and hunger. The expected spawn
is at `(8.5, -60, 8.5)`, in the middle of the first chunk. Each 16-by-16 chunk
has one layer of bedrock at Y=-64, two layers of dirt, and one layer of grass
blocks on top. Walk past an X or Z coordinate that is a multiple of 16 to
cross a chunk boundary.

Use `--hex-dump` to print bytes received and sent:

```sh
./build/minecraft_server --hex-dump
```

The server handles up to eight sessions concurrently. At capacity it closes
new connections. Idle connections outside Play close after a five-second
receive timeout. In Play, the worker uses that timeout to check its keep-alive
timer. Stop the process with Ctrl-C.

### Echo mode and netcat

The Phase 1 byte-stream echo server remains available as a command-line mode.
Run it on a non-default port:

```sh
./build/minecraft_server --echo --port 25566
```

In a second terminal:

```sh
nc 127.0.0.1 25566
```

Every byte typed into `nc` is sent back. This exercises the same listening,
accepted-socket, partial-read, partial-write, and RAII close paths as the protocol
server.

## Networking model

`socket()` asks the kernel for a TCP endpoint. `bind()` assigns the local IPv4
address and port, `listen()` turns it into a queue for incoming connections, and
`accept()` removes one connection from that queue and returns a **new** socket.
The listening socket stays open to accept later clients; the accepted socket is
the connected byte stream used with `recv()` and `send()`. `close()` releases a
descriptor. Here a small move-only RAII class calls `close()` automatically,
including on exceptions.

The accept loop moves each connected socket into a worker thread. Each worker
owns its packet buffer and protocol state, so a stalled read only holds up that
session. The accept loop joins finished workers before reusing their slots.
Socket reads and writes use five-second I/O timeouts.

TCP is a byte stream, not a message transport. A single `recv()` can contain part
of a packet, exactly one packet, or several packets. `PacketStreamDecoder` keeps
incomplete bytes until it can decode `[length VarInt][packet ID VarInt][payload]`,
then leaves any following bytes buffered for the next packet. `send_all()` loops
because `send()` is also allowed to consume only part of its input.

## Encoding notes

Multi-byte fixed-width integers use network byte order (most-significant byte
first). A Minecraft VarInt stores seven value bits per byte and uses the high bit
as a continuation flag. Unlike a normal fixed-width 32-bit integer, it takes one
to five bytes. Unlike Protocol Buffers' signed ZigZag encoding, negative Minecraft
VarInts are encoded as their two's-complement bit pattern and always take five
bytes.

Strings have a VarInt byte length followed by UTF-8 bytes. Supplementary Unicode
characters count as two UTF-16 code units, matching the protocol's Java-oriented
length rule. The reader checks buffer bounds, UTF-8 validity, byte and character
limits, overlong VarInts, and oversized packets before copying packet payloads.

## Protocol state

Packet IDs depend on the current state and direction. Handshake `0x00` accepts
Status (`1`) or Login (`2`). In Status, serverbound `0x00` is the empty status
request and `0x01` is ping. Clientbound IDs `0x00` and `0x01` are status response
and pong respectively.

The ping contains a client timestamp. Returning the identical signed 64-bit value
lets the client compare send and receive times to display round-trip latency.

For Login, the server requires protocol 767 and reads the username and UUID
from Login Start. It echoes this unverified profile in Login Success, then
waits for Login Acknowledged before sending Configuration packets. The
listener is local only, and sessions use offline login with unencrypted,
uncompressed frames.

In Configuration the server offers the built-in `minecraft:core` pack for
1.21.1. Once the client selects it, the server sends the identifiers needed
by the static world. The client gets the definitions from its own pack. The
server accepts client settings and plugin messages during this exchange.
After the client acknowledges Finish Configuration, the connection enters Play.

Play Login names the world and its dimension type and selects Survival mode.
The server sends the initial health and food values, the spawn position, the
client loading event, and a first batch containing the spawn chunk. The bottom
section uses a four-entry block palette for air, bedrock, dirt, and grass. The upper
sections contain only air, and every section uses the plains biome. The chunk
includes heightmaps and light data for the flat grass surface.

After acknowledging spawn, the client can report position, look direction, and
whether it is on the ground. The worker keeps the latest movement state for
that connection. It divides X and Z by 16 and rounds down to find the current
chunk, including at negative coordinates. Each client gets a 5-by-5 view of
chunks around that center. Crossing into another chunk keeps the overlapping
chunks, unloads the ones outside the new view, and streams the missing ones.
The worker sends up to eight chunks per batch and waits for the client's
acknowledgement before sending another batch. Keep-alives continue in Play.

Movement reports drive chunk streaming. Server-side collision checks, seeing
other players, mining, and block placement are future work.

Packet definitions were checked against the Minecraft Wiki's protocol packet and
server-list-ping documentation for protocol 767:

- <https://wikivg.angelic.industries/content/wikivg/Protocol>
- <https://minecraft.wiki/w/Java_Edition_protocol/Server_List_Ping>

## What the automated tests prove

The tests cover VarInts (including negative and malformed encodings), big-endian
unsigned-short and long values, UTF-8 strings, framing, one-byte-at-a-time packet
fragmentation, coalesced packets, invalid and oversized lengths, and the ping/pong
payload round trip.

When Python 3 is available at configure time, CTest also runs
`tests/connection_tests.py` against the built server. This test checks that a
second client can finish while the first has sent only part of a handshake. It
also verifies the session limit, idle disconnects, reuse of worker slots, and
the Login and Configuration exchange, the Play spawn and lit chunk, the initial
chunk view, updates across X and Z chunk boundaries, and two successive
keep-alives. It checks wrong protocol versions, incomplete UUIDs, a missing
core pack, out-of-order configuration, and nonfinite movement coordinates.
It can be run directly with
`python3 tests/connection_tests.py ./build/minecraft_server`.

They do **not** prove compatibility with the official Minecraft client. That final
check requires running the 1.21.1 client locally; until it has been performed,
client compatibility should be treated as expected rather than confirmed.
