# Minecraft protocol

After the initial TCP connection to our server (default port `25565`), the official client and server exchange Minecraft Java Edition 1.21.1 packets (protocol 767). The server expects Minecraft framing from the first byte and reads the TCP stream as frames of `[body length: VarInt] [packet ID: VarInt] [payload bytes]`. The connection state determines which packets each side can send and what their IDs mean. The server maintains game state and applies the game rules. In Play, client-to-server frames carry packets that report actions such as movement and mining. Server-to-client frames carry packets with updates such as chunk data, block changes, and wallet balances. The client uses those updates to display the world and keep its view in sync.

## Connection state machine

```mermaid
stateDiagram-v2
    state "Waiting for Status Request" as StatusRequest
    state "Waiting for Ping" as StatusPing
    state "Waiting for Login Start" as LoginStart
    state "Waiting for Login Acknowledged" as LoginAck
    state "Waiting for Known Packs reply" as ConfigPacks
    state "Waiting for Finish Configuration ACK" as ConfigAck

    [*] --> Handshaking : TCP connection accepted

    Handshaking --> StatusRequest : Handshake with next_state = 1
    StatusRequest --> StatusPing : Receive Status Request / send server info
    StatusPing --> [*] : Receive Ping / send Pong and close

    Handshaking --> LoginStart : Handshake with next_state = 2 and version = 767
    Handshaking --> [*] : next_state = 2 and version != 767 / send Login Disconnect and close
    LoginStart --> LoginAck : Receive username and UUID / send Login Success
    LoginAck --> ConfigPacks : Receive Login ACK / send flags and Known Packs offer
    ConfigPacks --> ConfigAck : Client selects core pack / send registries and Finish Configuration
    ConfigAck --> Play : Receive Configuration ACK / send spawn and chunk
    Play --> Play : Spawn and chunk ACKs, keep-alive, movement, mining
    Play --> [*] : Disconnect or keep-alive timeout
```

The tables use the state names from the diagram and list payload fields in wire order. Replies are shown in the state that sends them, before the server advances to the next state. Example frames use `[body length in bytes] [packet ID] [decoded payload values]`. `[]` means an empty payload. [Connection handler](../src/server.cpp#L218)

## Field types on the wire

- **VarInt** uses seven value bits per byte, least significant group first. The high bit says whether another byte follows. `FF 05` encodes `767`. Ordinary VarInts use up to five bytes, and the frame length uses up to three.
- **Byte and Boolean** each use one byte. A Boolean is `00` for false or `01` for true.
- **Unsigned short, Int, and Long** use 2, 4, and 8 bytes in big-endian order. The port `25565` is `63 DD` as an unsigned short.
- **Float and Double** use 4 and 8 big-endian IEEE 754 bytes. The Float `8.0` is `41 00 00 00`.
- **String** starts with a VarInt UTF-8 byte count, then the text bytes. `02 68 69` encodes `hi`. **UUID** uses 16 bytes.
- **Block Position** packs signed X, Z, and Y into one 64-bit value using 26, 26, and 12 bits from high to low. `(x=8, y=-60, z=11)` is `00 00 02 00 00 00 BF C4`.
- **Network NBT** carries structured data. A plain chat message in this server uses an unnamed string tag (`08`), a two-byte big-endian length, and the text bytes.

## Handshake and Status

| State | Direction | Packet | Payload | Example frame |
| --- | --- | --- | --- | --- |
| Handshaking | Client → Server | `0x00` Handshake | Version VarInt, address String, port unsigned short, `next_state` VarInt | `[16]` `[0x00]` `[767, "localhost", 25565, 2]` |
| Waiting for Status Request | Client → Server | `0x00` Status Request | Empty | `[1]` `[0x00]` `[]` |
| Waiting for Status Request | Server → Client | `0x00` Status Response | Server-list JSON String | `[140]` `[0x00]` `[{"version":{"name":"1.21.1","protocol":767},"players":{"max":20,"online":0},"description":{"text":"Hello from my C++ Minecraft server!"}}]` |
| Waiting for Ping | Client → Server | `0x01` Ping | Long | `[9]` `[0x01]` `[42]` |
| Waiting for Ping | Server → Client | `0x01` Pong | Same Long | `[9]` `[0x01]` `[42]` |

`next_state = 1` enters Status with any version. `2` enters Login with version `767`. Other Login versions receive a disconnect. `3` requests Transfer, which closes the connection on this server. The Status connection closes after Pong.

[Handshake and Status code](../src/status.cpp)

## Login and Configuration

Feature Flags is a Configuration packet listed under **Waiting for Login Acknowledged** because the server sends it while handling that acknowledgement.

| State | Direction | Packet | Payload | Example frame |
| --- | --- | --- | --- | --- |
| Waiting for Login Start | Client → Server | `0x00` Login Start | Username String, UUID | `[24]` `[0x00]` `["Tester", "00010203-0405-0607-0809-0a0b0c0d0e0f"]` |
| Waiting for Login Start | Server → Client | `0x02` Login Success | UUID, username String, property count VarInt (`0`), strict error handling Boolean | `[26]` `[0x02]` `["00010203-0405-0607-0809-0a0b0c0d0e0f", "Tester", 0, true]` |
| Waiting for Login Acknowledged | Client → Server | `0x03` Login ACK | Empty | `[1]` `[0x03]` `[]` |
| Waiting for Login Acknowledged | Server → Client | `0x0C` Feature Flags | Count VarInt, flag Strings | `[20]` `[0x0C]` `[1, ["minecraft:vanilla"]]` |
| Waiting for Login Acknowledged | Server → Client | `0x0E` Known Packs offer | Count VarInt, namespace/ID/version String triples | `[24]` `[0x0E]` `[1, [("minecraft", "core", "1.21.1")]]` |
| Waiting for Known Packs reply | Client → Server | `0x07` Known Packs reply | Count VarInt, selected pack triples | `[24]` `[0x07]` `[1, [("minecraft", "core", "1.21.1")]]` |
| Waiting for Known Packs reply | Server → Client | `0x07` Registry Data | Registry name String, entry count VarInt, then entry ID String and data-present Boolean per entry | `[48]` `[0x07]` `["minecraft:dimension_type", 1, [("minecraft:overworld", false)]]` |
| Waiting for Known Packs reply | Server → Client | `0x03` Finish Configuration | Empty | `[1]` `[0x03]` `[]` |
| Waiting for Finish Configuration ACK | Client → Server | `0x03` Finish Configuration ACK | Empty | `[1]` `[0x03]` `[]` |

The server accepts client settings and brand messages during Configuration. It offers `minecraft:core` version `1.21.1` and uses the client's built-in pack for the registry definitions. [Login and Configuration code](../src/login.cpp)

## Play

On entry the server sends Play Login, health, chunk center, world border, default spawn, player position, and the loading event. Chunk Batch Start, one Chunk Data and Light packet, and Chunk Batch Finished follow in that order. [World entry packets](../src/world.cpp#L251)

| Direction | Packet | Payload | Example frame |
| --- | --- | --- | --- |
| Client → Server | `0x00` Teleport Confirmation | Teleport ID VarInt | `[2]` `[0x00]` `[1]` |
| Client → Server | `0x08` Chunk Batch Received | Desired chunks per tick Float | `[5]` `[0x08]` `[8.0]` |
| Server → Client | `0x26` Keep Alive | ID Long | `[9]` `[0x26]` `[1]` |
| Client → Server | `0x18` Keep Alive reply | Matching ID Long | `[9]` `[0x18]` `[1]` |
| Client → Server | `0x1A` Position | X/Y/Z Doubles, on-ground Boolean | `[26]` `[0x1A]` `[8.5, -60.0, 9.5, true]` |
| Client → Server | `0x1B` Position and rotation | X/Y/Z Doubles, yaw/pitch Floats, on-ground Boolean | `[34]` `[0x1B]` `[8.5, -60.0, 9.5, 0.0, 15.0, true]` |
| Client → Server | `0x1C` Rotation | Yaw/pitch Floats, on-ground Boolean | `[10]` `[0x1C]` `[90.0, 10.0, true]` |
| Client → Server | `0x1D` Ground status | On-ground Boolean | `[2]` `[0x1D]` `[false]` |
| Client → Server | `0x24` Player Action | Action VarInt, Block Position, face Byte, sequence VarInt | `[12]` `[0x24]` `[2, (8, -60, 11), 1, 7]` |
| Client → Server | `0x38` Use Item On | Hand VarInt, Block Position, face VarInt, three cursor Floats, inside-block Boolean, sequence VarInt | `[25]` `[0x38]` `[0, (8, -60, 11), 1, (0.5, 1.0, 0.5), false, 8]` |
| Server → Client | `0x09` Block Update | Block Position, block state VarInt | `[10]` `[0x09]` `[(8, -60, 11), 10]` |
| Server → Client | `0x05` Acknowledge Block Change | Sequence VarInt | `[2]` `[0x05]` `[7]` |
| Server → Client | `0x6C` System Chat | Network NBT text component, overlay Boolean (`false` for chat) | `[19]` `[0x6C]` `["Clay unlocked!", false]` |

Mining and upgrades require both spawn and chunk acknowledgements. Player Action values `0`, `1`, and `2` mean start, abort, and finish. The server sends the block update before acknowledging a finish. Use Item On requests an upgrade. The sidebar uses packets `0x5E`, `0x57`, and `0x61`. [Java tycoon adapter](../src/tycoon_java.cpp)

[Java 1.21.1 packet definitions](https://github.com/PrismarineJS/minecraft-data/blob/master/data/pc/1.21.1/protocol.json) · [Framing tests](../tests/protocol_tests.cpp#L94) · [Connection tests](../tests/connection_tests.py)
