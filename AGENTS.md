# Minecraft C++ Server — Long-Term Project Vision

## Project objective

My ultimate goal is to build a functional, lightweight Minecraft Java Edition server in modern C++ that is compatible with the official, unmodified Minecraft client.

This is a long-term personal project intended to be both educational and enjoyable. I want to eventually connect to my server, explore a world, play with friends, and implement custom gameplay features.

The project is not intended to completely recreate the official Minecraft server or achieve full vanilla feature parity.

## Learning objectives

I want to develop practical experience with:

- Modern C++ and memory management.
- Operating system abstractions and resource ownership.
- Low-level TCP networking.
- Binary protocols and serialization.
- Multithreading and asynchronous I/O.
- Concurrency and synchronization.
- Event-driven architecture.
- Performance optimization and profiling.
- Game server architecture.
- Persistent storage and world management.

I have a strong computer science background and professional software engineering experience, but I am relatively new to C++ systems programming.

## Long-term functional goals

Eventually, the server should support:

### Networking and protocol

- Minecraft Java Edition 1.21.1 compatibility (protocol 767).
- Multiple concurrent client connections.
- Minecraft connection state management.
- Player login and authentication.
- Packet compression and encryption where required.
- Keep-alive messages.
- Efficient packet serialization and deserialization.
- Graceful connection and disconnection handling.

### World management

- Loading and generating Minecraft worlds.
- Chunk representation and serialization.
- Chunk loading and unloading.
- Sending relevant chunks to connected players.
- Block placement and destruction.
- Persistent world storage.

### Game engine

- A server-side game tick loop.
- Player movement and position tracking.
- Entity management.
- Basic collision detection.
- Inventory management.
- Synchronization of game state between clients.
- Server-authoritative game logic.

### Multiplayer

- Multiple players occupying the same world.
- Players being able to see each other.
- Broadcasting relevant world and entity updates.
- Interest management based on player location.
- Chat and basic commands.

### Custom gameplay

Once the foundational server works, I want to experiment with features such as:

- Procedural world generation.
- Custom game modes.
- Custom mobs and AI behavior.
- Dungeons and encounters.
- Player abilities.
- Economy systems.

## Development philosophy

Prioritize the following, in order:

1. Educational value.
2. Correctness.
3. Simplicity and readability.
4. Functional gameplay.
5. Performance and scalability.

Avoid premature optimization and unnecessary abstractions. Introduce architectural complexity only when there is a concrete problem that requires it.

For example, start with blocking networking before introducing concurrent connections, and understand the limitations of each approach before replacing it.

Keep networking, protocol serialization, game logic, and world storage reasonably separated so that individual components can evolve independently.

Use modern C++ practices, including RAII, explicit ownership, const correctness, and appropriate standard library abstractions.

## Development roadmap

The following roadmap describes the intended progression, not a request to implement everything immediately.

- Phase 1: Basic TCP server and echo mode.
- Phase 2: Minecraft binary serialization and packet framing.
- Phase 3: Handshake, server status, and ping/pong.
- Phase 4: Concurrent connections and improved connection management.
- Phase 5: Login and configuration protocol.
- Phase 6: Entering a minimal static world.
- Phase 7: Chunk transmission and player movement.
- Phase 8: Multiplayer player synchronization.
- Phase 9: Block interaction and world persistence.
- Phase 10: Game tick loop, entities, and basic gameplay.
- Phase 11: Performance improvements and custom gameplay features.

Adapt this roadmap as necessary based on protocol requirements and lessons learned.

## Existing implementations

I am open to studying, adapting, or incorporating appropriately licensed code from existing open-source Minecraft server implementations, such as MCppServer and Cuberite.

I do not need to reinvent every component, particularly when implementing complicated Minecraft-specific functionality provides little additional educational value.

However:

- Explain what any incorporated code does.
- Preserve required licenses and attribution.
- Avoid introducing large dependencies without discussing them.
- Prioritize implementing foundational systems programming components myself.

## How to work with me

Treat yourself as both a coding collaborator and a technical tutor.

When implementing a feature:

- Explain the problem it solves.
- Explain the relevant C++, OS, networking, or game engine concepts.
- Explain significant implementation decisions and alternatives.
- Keep changes small enough for me to understand.
- Include tests where appropriate.
- Identify limitations and future improvements.
- Distinguish verified behavior from assumptions.

Do not implement future roadmap phases without my explicit instruction.

Do not refactor working code solely to prepare for hypothetical future features.

Consult version-specific Minecraft protocol documentation when implementing packets. Do not assume protocol definitions are identical across Minecraft versions.

## Current project status

The project currently implements:

- A local TCP server using native POSIX sockets.
- RAII socket ownership.
- Blocking, single-threaded connection handling.
- TCP echo mode.
- Binary serialization and deserialization.
- Minecraft VarInts and packet framing.
- Handshake processing.
- Server-list status responses.
- Ping/pong latency measurement.
- Protocol unit tests.
- Hexadecimal network logging.

The server advertises Minecraft 1.21.1 and listens on 127.0.0.1:25565 by default.

Local TCP protocol testing has passed. Official Minecraft client compatibility still requires manual verification.

Use this document as persistent project context when making future implementation decisions.

Do not implement anything new solely in response to this document.
