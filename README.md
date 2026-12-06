# C++ Mining Tycoon

A single-player mining tycoon in C++20. The current build runs a local Minecraft Java Edition 1.21.1 server (protocol 767) with offline login. The browser demo is the next phase.

## Build and test

Requires CMake 3.20 or newer and a C++20 compiler. CTest includes the loopback integration suite when Python 3 is available.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Pass `-DMINECRAFT_ENABLE_SANITIZERS=ON` at configure time to enable AddressSanitizer and UndefinedBehaviorSanitizer on Clang or GCC.

## Run and play

```sh
./build/minecraft_server
```

In Minecraft Java Edition 1.21.1, open **Multiplayer** and join `127.0.0.1:25565`. You spawn in Survival on a bordered 16×16 platform. Hold left-click on the raised block at `(8, -60, 11)` to mine it, earn money, and see it reappear. Right-click it with an empty hand to buy the next tier. The sidebar shows your balance and chat reports upgrade prices and unlocks.

| Block | Payout per break | Unlock price |
| --- | ---: | ---: |
| Dirt | $1 | Starting block |
| Clay | $3 | $10 |
| Wool | $8 | $30 |

Progress resets when you disconnect. Use `--port PORT` to change the listening port or `--hex-dump` to log incoming and outgoing bytes. Stop the server with Ctrl-C.

## How it fits together

The Java server uses one worker per connection and reads Minecraft frames from the TCP byte stream. Each connection has its own tycoon run. Terrain and economy rules live in C++ code that the future WebAssembly build can reuse.

- [Protocol guide](docs/minecraft-protocol.md) covers connection states, packet schemas, and example frames.
- [Project roadmap](AGENTS.md) covers the planned browser demo and local saves.
- [Protocol unit tests](tests/protocol_tests.cpp) cover field encoding and framing. [Loopback tests](tests/connection_tests.py) cover login, world entry, mining, upgrades, and keep-alives. Use the official client to verify the in-game behavior.
