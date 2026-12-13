# Multihop Protocol Specification

This document describes the wire format, routing behavior, and reliability mechanisms implemented in `firmware/esp32_multihop_mesh/`.

## 1. Packet Types & Wire Format

All structs are packed (`#pragma pack(push, 1)`) and transmitted over ESP-NOW on `WIFI_CHANNEL` (default `1`). String fields use fixed-width null-terminated buffers (`NODE_ID_LEN = 10`, `MAX_PAYLOAD_LEN = 120`).

| `packetType` | Constant | Size | Transport | Purpose |
| --- | --- | --- | --- | --- |
| `1` | `PACKET_DATA` | 157 B | Unicast | Application message payload |
| `2` | `PACKET_ACK` | 37 B | Unicast | End-to-end delivery acknowledgment |
| `3` | `PACKET_HELLO` | 15 B | Broadcast | Periodic 1-hop neighbor beacon |
| `4` | `PACKET_RREQ` | 37 B | Broadcast | Route request flood |
| `5` | `PACKET_RREP` | 36 B | Unicast | Route reply along reverse path |

### `HelloPacket` (15 bytes)

| Field | Type | Bytes | Description |
| --- | --- | --- | --- |
| `packetType` | `uint8_t` | 1 | `PACKET_HELLO` (`3`) |
| `nodeId` | `char[10]` | 10 | Sender node ID |
| `sequence` | `uint32_t` | 4 | Monotonic beacon counter |

### `RreqPacket` (37 bytes)

| Field | Type | Bytes | Description |
| --- | --- | --- | --- |
| `packetType` | `uint8_t` | 1 | `PACKET_RREQ` (`4`) |
| `source` | `char[10]` | 10 | Originating node ID |
| `destination` | `char[10]` | 10 | Target node ID |
| `lastHop` | `char[10]` | 10 | Previous hop node ID |
| `requestId` | `uint32_t` | 4 | Per-source request sequence |
| `hopCount` | `uint8_t` | 1 | Hops traversed so far |
| `ttl` | `uint8_t` | 1 | Remaining hop budget (default `REQUEST_TTL = 5`) |

### `RrepPacket` (36 bytes)

| Field | Type | Bytes | Description |
| --- | --- | --- | --- |
| `packetType` | `uint8_t` | 1 | `PACKET_RREP` (`5`) |
| `origin` | `char[10]` | 10 | Original RREQ source |
| `destination` | `char[10]` | 10 | Target node ID |
| `lastHop` | `char[10]` | 10 | Previous hop node ID |
| `requestId` | `uint32_t` | 4 | Matching RREQ ID |
| `hopCount` | `uint8_t` | 1 | Hops from target back toward origin |

### `DataPacket` (157 bytes)

| Field | Type | Bytes | Description |
| --- | --- | --- | --- |
| `packetType` | `uint8_t` | 1 | `PACKET_DATA` (`1`) |
| `source` | `char[10]` | 10 | Originating node ID |
| `destination` | `char[10]` | 10 | Final target node ID |
| `lastHop` | `char[10]` | 10 | Previous hop node ID |
| `messageID` | `uint32_t` | 4 | Per-source message sequence |
| `hopCount` | `uint8_t` | 1 | Hops traversed so far |
| `ttl` | `uint8_t` | 1 | Remaining hop budget (default `DATA_TTL = 5`) |
| `payload` | `char[120]` | 120 | Null-terminated UTF-8/ASCII message text |

### `AckPacket` (37 bytes)

| Field | Type | Bytes | Description |
| --- | --- | --- | --- |
| `packetType` | `uint8_t` | 1 | `PACKET_ACK` (`2`) |
| `origin` | `char[10]` | 10 | Original `DataPacket.source` |
| `destination` | `char[10]` | 10 | Confirming destination node ID |
| `lastHop` | `char[10]` | 10 | Previous hop node ID |
| `messageID` | `uint32_t` | 4 | Confirmed message ID |
| `hopCount` | `uint8_t` | 1 | Hops traversed by ACK |
| `ttl` | `uint8_t` | 1 | Remaining hop budget (`DATA_TTL = 5`) |

## 2. Routing & Reliability Flow

```mermaid
sequenceDiagram
  participant N1 as NODE_01 (Source)
  participant N2 as NODE_02 (Relay)
  participant N3 as NODE_03 (Destination)

  Note over N1,N3: Periodic HELLO beacons every 2000 ms build 1-hop neighbor tables
  N1->>N2: RREQ (src=NODE_01, dst=NODE_03, reqId=1)
  N2->>N3: RREQ forwarded (hops=1, ttl=4)
  N3-->>N2: RREP unicast (origin=NODE_01, dst=NODE_03)
  N2-->>N1: RREP unicast (forward route learned: NODE_03 -> via NODE_02)
  N1->>N2: DATA (msgId=1, "HELLO")
  N2->>N3: DATA forwarded (hops=2)
  N3-->>N2: ACK unicast (msgId=1)
  N2-->>N1: ACK forwarded -> Delivery Confirmed
```

## 3. Key Protocol Behaviors

1. **Neighbor Discovery & Stale-Link Cleanup**:
   - Every node broadcasts `HelloPacket` every `HELLO_INTERVAL_MS` (`2000 ms`).
   - Neighbors unseen for `NEIGHBOR_TIMEOUT_MS` (`6000 ms`) are marked inactive, and any forward or reverse routes using that neighbor as `nextHop` are invalidated.
2. **On-Demand & Auto-Discovery Routing**:
   - `SEND` checks the forward routing table first. If no route is cached, `MeshNode` queues the message in `PENDING_DISCOVERING`, broadcasts an `RREQ`, and automatically transmits once the matching `RREP` arrives (within `DISCOVERY_TIMEOUT_MS = 3000 ms`).
3. **Hop-Count Route Preference**:
   - Forward and reverse routes are only replaced by an alternate `nextHop` if the new path has an equal or smaller hop count.
4. **Duplicate Suppression & End-to-End ACK Retries**:
   - Sources retransmit unacknowledged `DATA` packets every `ACK_TIMEOUT_MS` (`1500 ms`) up to `MAX_RETRIES` (`3` retries, 4 total attempts).
   - Intermediate nodes forward retries along the forward route while refreshing reverse paths.
   - The destination suppresses duplicate delivery notifications using `seenMessages` (`SEEN_TTL_MS = 20000 ms`) while still re-sending `ACK` if an earlier `ACK` was lost.
   - If all retries fail, the cached forward route to that destination is invalidated so the next send triggers fresh discovery.
