# C++ Mining Tycoon — Project Vision

## Project objective

My goal is to build a single-player mining tycoon in modern C++ and publish a playable browser demo on my Netlify portfolio. Start in the existing bordered 16-by-16 world. The player mines a block at a designated spot, earns money, and uses that money to unlock the next block tier. Keep the first version small enough to complete that loop with one mining spot and a few tiers.

Keep the existing Minecraft Java Edition 1.21.1 server and offline login working. For now, I want to join with the official client to test terrain, movement, and gameplay as it is implemented. The browser demo is the primary deliverable. Multiplayer synchronization, network chunk streaming, Bedrock support, and online account authentication are outside the current roadmap.

## Architecture

- Keep terrain and tycoon rules in C++ code that both builds can use. The gameplay code owns block tiers, payouts, balances, and unlock decisions.
- The native server adapts Java Edition packets to gameplay actions and sends results back to the client. Preserve the existing handshake, offline login, configuration, and Play flow while using it as a local test harness.
- The browser build compiles the shared C++ code to WebAssembly. React provides the page, menus, and HUD. A browser 3D renderer draws the world and updates the camera using local player input and simulation state. Use my portfolio's poker calculator as a reference for the React and WebAssembly integration.
- Each browser visitor gets their own game. Netlify serves the static build, and the browser stores local progress. The demo does not require a running Minecraft server or an external database.

## Learning objectives

I have a strong computer science background and professional software engineering experience, but I am relatively new to C++ systems programming. I want to develop practical experience with:

- Modern C++, explicit ownership, and memory management.
- The JavaScript and WebAssembly boundary, including how data moves between C++ and the browser.
- Game state, first-person movement, collision, and event-driven gameplay.
- Local persistence, testing, and profiling.
- Low-level TCP networking and binary protocols through the existing Java test path.

## Development philosophy

Prioritize the following, in order:

1. Educational value.
2. Correctness.
3. Simplicity and readability.
4. Functional gameplay.
5. Performance.

Use modern C++ practices, including RAII, explicit ownership, and const correctness. Keep gameplay, protocol serialization, rendering, and storage reasonably separated. Introduce architectural complexity only when a concrete feature needs it.

Start with actions that happen when the player mines or buys an upgrade. Use the browser's frame loop for controls and rendering. Add timed gameplay updates when a mechanic such as block respawn delays or passive income calls for them.

## Development roadmap

### Implemented phases

- **Phase 1 — TCP server.** Accept local connections using POSIX sockets with RAII ownership.
- **Phase 2 — Binary protocol and framing.** Read and write Minecraft data types and frame packets over the TCP byte stream.
- **Phase 3 — Handshake and server status.** Support the server-list response and ping/pong.
- **Phase 4 — Concurrent connections.** Give each client session its own worker.
- **Phase 5 — Java login and configuration.** Keep the offline Java Edition 1.21.1 login path for local testing.
- **Phase 6 — Enter the flat world.** Spawn the player in Survival and maintain the Play session with keep-alives.
- **Phase 7 — Bordered world and movement tracking.** Send one flat chunk, set its four world borders, and record in-bounds movement.
- **Phase 8 — Mining and payouts.** Breaking the designated block pays the player and replaces the block.
- **Phase 9 — Block progression.** Spend money to upgrade the mining spot from dirt to clay to wool. The Java sidebar shows the current tier, payout, and balance.

### Planned single-player tycoon

- **Phase 10 — Playable browser build.** Compile the shared C++ terrain and gameplay rules to WebAssembly. Add a React page with a first-person view, movement, collision, mining, and a HUD.
- **Phase 11 — Local saves and deployment.** Restore balance and unlocked tiers from browser storage. Verify that a visitor can open the deployed Netlify page, play, and resume after a refresh.

This roadmap guides future work. Implement only the phases I explicitly request.

## How to work with me

Treat yourself as both a coding collaborator and a technical tutor.

- Explain the problem a change solves and the relevant C++, networking, browser, or game engine concepts.
- Explain significant implementation decisions and alternatives.
- Keep changes small enough for me to understand. Include tests where appropriate and distinguish verified behavior from assumptions.
- Consult version-specific Minecraft Java 1.21.1 protocol documentation when implementing packets for the native test server.
- Explain any incorporated code, preserve its required licenses and attribution, and discuss large dependencies with me first.
- Avoid refactoring working code solely for hypothetical future features.

## Current project status

Local `main` runs a Java Edition 1.21.1 server (protocol 767) on `127.0.0.1:25565` by default. It has RAII ownership of POSIX sockets, concurrent connection workers, binary packet framing, server-list status and ping/pong, offline login and configuration, and Play keep-alives. It sends one bordered flat Survival chunk and tracks each connection's reported movement.

The Java test path supports one mining spot, a per-session wallet, and block upgrades. Progress resets on reconnect. Browser gameplay and local saves are planned work.

The chunk-streaming and Cash Chicken experiments are preserved on their feature branches.
