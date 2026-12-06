# Minimal Minecraft Java Server in C++

This is a deliberately small C++20 implementation of the Minecraft Java Edition
**server-list status protocol** for version 1.21.1 (protocol 767). It listens on
`127.0.0.1:25565`, parses a handshake, returns a hard-coded status response, and
echoes the client's 64-bit ping timestamp in a pong. It does not implement login
or a playable world.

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
`localhost:25565`, and refresh the server list. The server deliberately closes a
connection whose handshake asks for Login instead of Status.

Use `--hex-dump` to print bytes received and sent:

```sh
./build/minecraft_server --hex-dump
```

The process handles one connection at a time. Stop it with Ctrl-C.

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

Packet IDs only have meaning in the current state and direction. This server
starts in Handshaking, accepts packet `0x00`, and only transitions when its
`next state` is Status (`1`). In Status, serverbound `0x00` is the empty status
request and `0x01` is ping; clientbound IDs `0x00` and `0x01` are status response
and pong. Login (`2`) is intentionally unsupported.

The ping contains a client timestamp. Returning the identical signed 64-bit value
lets the client compare send and receive times to display round-trip latency.

Packet definitions were checked against the Minecraft Wiki's protocol packet and
server-list-ping documentation for protocol 767:

- <https://minecraft.wiki/w/Java_Edition_protocol/Packets>
- <https://minecraft.wiki/w/Java_Edition_protocol/Server_List_Ping>

## What the automated tests prove

The tests cover VarInts (including negative and malformed encodings), big-endian
unsigned-short and long values, UTF-8 strings, framing, one-byte-at-a-time packet
fragmentation, coalesced packets, invalid and oversized lengths, and the ping/pong
payload round trip.

They do **not** prove compatibility with the official Minecraft client. That final
check requires running the 1.21.1 client locally; until it has been performed,
client compatibility should be treated as expected rather than confirmed.
