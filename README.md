# ESP32 ESP-NOW Based Offline Multi-Hop Messaging System

An infrastructure-independent, peer-to-peer wireless text messaging network built on **ESP32** microcontrollers and Espressif's **ESP-NOW** protocol. Designed to operate without Wi-Fi routers, cellular towers, or internet access, the system progresses from static MAC-based multi-hop forwarding to dynamic neighbor discovery (`HELLO`), on-demand route establishment (`RREQ`/`RREP`), end-to-end reliable delivery (`ACK`/retransmission/duplicate filtering), and physical **4x4 matrix keypad** multi-tap text entry.

> **Academic Minor Project** — Department of Information and Communication Technology, School of Technology, Pandit Deendayal Energy University (PDEU), Gandhinagar (AY 2026–2027)  
> **Authors:** Hemang Shreemali & Mihir Aadki | **Guide:** Dr. Kirti Kant Sharma  
> **Documentation:** [Project Report (PDF)](docs/Project_Report.pdf) · [Report Summary (MD)](docs/project_report.md) · [Protocol Spec](docs/protocol.md)

---

## Table of Contents

- [System Overview](#system-overview)
- [Hardware & Software Stack](#hardware--software-stack)
- [Development Phases & Repository Structure](#development-phases--repository-structure)
- [Protocol & Packet Architecture](#protocol--packet-architecture)
- [Hardware Setup & Keypad Wiring](#hardware-setup--keypad-wiring)
- [Getting Started & Flashing Guide](#getting-started--flashing-guide)
- [Experimental Results](#experimental-results)
- [Known Limitations & Future Scope](#known-limitations--future-scope)

---

## System Overview

Standard digital messaging depends on centralized routers, base stations, or cloud servers. In remote locations, disaster zones, or isolated industrial sites, those links may be unavailable. This project implements an application-layer routing and reliability stack directly on top of connectionless 2.4 GHz ESP-NOW frames across three ESP32 nodes (`NODE_01`, `NODE_02`, `NODE_03`):

- **Zero-Infrastructure Operation:** Nodes run in `WIFI_STA` mode on Wi-Fi Channel 1 without associating with any access point.
- **Dynamic Role Assignment:** Any node can act as source, intermediate relay, or destination depending on topology and discovered routes.
- **On-Demand Route Discovery:** Periodic `HELLO` beacons maintain active 1-hop neighbor tables, while `RREQ` (Route Request) and `RREP` (Route Reply) packets build forward and reverse routing paths on demand.
- **End-to-End Reliability:** Application-layer `ACK` packets traverse the reverse path back to the origin node, backed by bounded retransmissions, TTL hop limits, and duplicate packet suppression.
- **Physical Text Composition:** `NODE_01` and `NODE_03` integrate 4x4 matrix membrane keypads with Nokia-style multi-tap character entry so users can select destinations and compose messages without typing on a laptop.

<p align="center">
  <img src="assets/architecture/system_architecture.png" alt="System Architecture" width="760"/>
</p>

---

## Hardware & Software Stack

### Hardware Components

| Component | Qty | Role in System |
| :--- | :---: | :--- |
| **ESP32 Dev Module** | 3 | Wireless node (`NODE_01`, `NODE_02`, `NODE_03`), routing, and packet processing |
| **4x4 Matrix Membrane Keypad** | 2 | Physical text entry and destination selection on `NODE_01` and `NODE_03` |
| **USB Data/Power Cables** | 3 | Firmware flashing, Serial Monitor I/O, and power |
| **Jumper Wires (F-F / M-F)** | As req. | Interfacing 8-pin keypad headers to ESP32 GPIOs |
| **Laptops** | 2 | Programming and Serial Monitor display (115200 baud) |
| **Portable Power Bank** | 1 | Standalone power supply for mobile relay/field node placement |

### Software & Libraries

- **IDEs / Toolchains:** Arduino IDE `2.3.10` and PlatformIO ([`platformio.ini`](platformio.ini))
- **Core / Wireless:** ESP32 Arduino Core (`WiFi.h`, `esp_now.h`, `esp_wifi.h`, compatible with IDF v4 & v5)
- **RTOS Concurrency:** FreeRTOS queues (`QueueHandle_t`, `xQueueCreate`, `xQueueSend`, `xQueueReceive`) decoupling ESP-NOW receive callbacks from `loop()` packet processing
- **Input Scanning:** `Keypad.h` (Arduino Keypad library; required only when `ENABLE_KEYPAD == 1`)

---

## Development Phases & Repository Structure

All firmware sketches are organized inside [`firmware/`](firmware/). The four original phase-by-phase sketches are preserved alongside the unified modular firmware ([`firmware/esp32_multihop_mesh/`](firmware/esp32_multihop_mesh/)):

| Phase / Version | Firmware Folder | Milestone | Key Implemented Capabilities |
| :--- | :--- | :--- | :--- |
| **Phase 1** | [`firmware/Static_Routing_Multihop_Messaging/`](firmware/Static_Routing_Multihop_Messaging/Static_Routing_Multihop_Messaging.ino) | Static Routing | Hardcoded MAC addresses (`NODE_01 <-> NODE_02 <-> NODE_03`), static next-hop forwarding, `DATA`/`ACK` packets, `TTL = 5`, `1200 ms` ACK timeout, `3` retries, circular duplicate cache |
| **Phase 2** | [`firmware/Dynamic_Node_Discovery_and_Routing/`](firmware/Dynamic_Node_Discovery_and_Routing/Dynamic_Node_Discovery_and_Routing.ino) | Dynamic Discovery (`PHASE 5.3 - RREP`) | Broadcast `HELLO` discovery (`2000 ms` interval, `6000 ms` timeout), `RREQ` flooding with duplicate suppression, unicast `RREP` along reverse paths, forward & reverse routing tables |
| **Phase 3** | [`firmware/Reliable_Multihop_Messaging_between_nodes/`](firmware/Reliable_Multihop_Messaging_between_nodes/Reliable_Multihop_Messaging_between_nodes.ino) | Dynamic Messaging (`PHASE 5.5`) | Combines Phase 2 dynamic routing with reliable multi-hop `DATA` (`119`-char payload) & end-to-end `ACK` over reverse routes, `1500 ms` timeout, `3` retries, duplicate re-ACKing |
| **Phase 4** | [`firmware/Reliable_Multihop_Messaging_between_nodes_with_keypad_integrated/`](firmware/Reliable_Multihop_Messaging_between_nodes_with_keypad_integrated/Reliable_Multihop_Messaging_between_nodes_with_keypad_integrated.ino) | Keypad Integrated (`PHASE 6`) | Adds 4x4 matrix keypad multi-tap text entry (`750 ms` commit timeout, `35 ms` debounce) on `NODE_01` and `NODE_03` with automatic `DISCOVER` on destination selection |
| **Unified (Recommended)** | [`firmware/esp32_multihop_mesh/`](firmware/esp32_multihop_mesh/esp32_multihop_mesh.ino) | Modular Production Firmware | Single configurable codebase (`ENABLE_KEYPAD`, `NODE_ID`), auto-discovery on `SEND`, stale multi-hop route cleanup, oldest-slot cache eviction, non-blocking CLI (`STATUS`, `CLEAR`, `HELP`), PlatformIO support |

```text
ESP32-ESP-NOW_Multihop-Messaging/
├── firmware/
│   ├── esp32_multihop_mesh/                                          # Unified modular firmware (recommended)
│   │   ├── esp32_multihop_mesh.ino
│   │   ├── config.h / protocol.h
│   │   ├── routing.h / routing.cpp
│   │   ├── mesh_node.h / mesh_node.cpp
│   │   ├── keypad_ui.h / keypad_ui.cpp
│   │   └── serial_cli.h / serial_cli.cpp
│   ├── Static_Routing_Multihop_Messaging/                            # Phase 1 standalone sketch
│   ├── Dynamic_Node_Discovery_and_Routing/                           # Phase 2 standalone sketch
│   ├── Reliable_Multihop_Messaging_between_nodes/                    # Phase 3 standalone sketch
│   └── Reliable_Multihop_Messaging_between_nodes_with_keypad_integrated/ # Phase 4 standalone sketch
├── assets/
│   ├── architecture/
│   ├── circuits/
│   ├── hardware/
│   └── results/
├── docs/
│   ├── Project_Report.pdf
│   ├── project_report.md
│   └── protocol.md
├── platformio.ini
├── .gitignore
└── README.md
```

---

## Protocol & Packet Architecture

### Static vs. Dynamic Routing Evolution

<p align="center">
  <img src="assets/architecture/static_vs_dynamic_routing.png" alt="Static vs Dynamic Routing Comparison" width="760"/>
</p>

<details>
<summary><strong>Phase 1 — Static Routing Mechanism & Parameters</strong></summary>

- Preconfigured MAC addresses for `NODE_01`, `NODE_02`, and `NODE_03` with fixed linear relay rules (`NODE_01 <-> NODE_02 <-> NODE_03`).
- Single `MessagePacket` struct carrying `packetType` (`PACKET_DATA = 1`, `PACKET_ACK = 2`), `source[10]`, `destination[10]`, `messageID`, `ttl` (`DEFAULT_TTL = 5`), and `payload[170]`.
- Retransmits up to `MAX_RETRIES = 3` after `ACK_TIMEOUT = 1200 ms`; circular `seenCache` (`20` entries) suppresses duplicate displays while still returning `ACK`s for lost-ACK retries.

<p align="center">
  <img src="assets/architecture/static_routing_mechanism.png" alt="Static Routing Mechanism" width="640"/>
</p>

</details>

### Dynamic Route Discovery & Multi-Hop Forwarding (Phases 2–4)

In Phases 2–4, all ESP32s operate on `WIFI_CHANNEL = 1` with packed (`#pragma pack(push, 1)`) application-layer frames:

| Packet Type | Code | Transport | Key Fields | Purpose |
| :--- | :---: | :--- | :--- | :--- |
| **`PACKET_HELLO`** | `3` | Broadcast (`FF:FF:FF:FF:FF:FF`) | `nodeId[10]`, `sequence` | Sent every `2000 ms`; builds 1-hop `neighbors` table (`MAX_NEIGHBORS = 5`, expires at `6000 ms`) |
| **`PACKET_RREQ`** | `4` | Broadcast | `source`, `destination`, `lastHop`, `requestId`, `hopCount`, `ttl` (`5`) | Flooded on demand; establishes `reverseRoutes` (`MAX_REVERSE_ROUTES = 10`) and filters duplicates (`MAX_SEEN = 20`, `20 s` TTL) |
| **`PACKET_RREP`** | `5` | Unicast (reverse path) | `origin`, `destination`, `lastHop`, `requestId`, `hopCount` | Returned by destination along `reverseRoutes`; populates forward `routes` (`MAX_ROUTES = 10`) |
| **`PACKET_DATA`** | `1` | Unicast (forward path) | `source`, `destination`, `lastHop`, `messageID`, `hopCount`, `ttl` (`5`), `payload[120]` | Carries up to `119` chars (+ null terminator) across hops; total packed size `157` bytes |
| **`PACKET_ACK`** | `2` | Unicast (reverse path) | `origin`, `destination`, `lastHop`, `messageID`, `hopCount`, `ttl` (`5`) | Confirms end-to-end delivery at destination; retried up to `3` times (`4` attempts total) with `1500 ms` timeout |

<p align="center">
  <img src="assets/architecture/dynamic_node_discovery_flow.png" alt="Dynamic Node Discovery Flow" width="620"/>
</p>

<p align="center">
  <img src="assets/architecture/dynamic_transmission_ack_flow.png" alt="Dynamic Message Transmission and ACK Flow" width="620"/>
</p>

---

## Hardware Setup & Keypad Wiring

`NODE_01` and `NODE_03` share identical 8-pin GPIO wiring for their 4x4 matrix membrane keypads, while `NODE_02` runs without a keypad (`keypadEnabled` evaluates to `false` based on `NODE_ID`).

| Keypad Signal | ESP32 GPIO |
| :--- | :--- |
| **Rows (R1–R4)** | `GPIO 13`, `GPIO 12`, `GPIO 14`, `GPIO 27` |
| **Columns (C1–C4)** | `GPIO 26`, `GPIO 25`, `GPIO 33`, `GPIO 32` |

> [!WARNING]
> **`GPIO 12` (`MTDI`) is an ESP32 strapping pin.** Ensure no key connected to Row 2 (`GPIO 12`) is held down during power-on or reset.

<p align="center">
  <img src="assets/circuits/keypad_esp32_wiring_diagram.png" alt="4x4 Keypad to ESP32 Wiring Diagram" width="640"/>
</p>

### Prototype Hardware Photographs

<p align="center">
  <img src="assets/hardware/hardware_prototype_overview.jpg" alt="Hardware Prototype Overview" width="760"/>
</p>

### Keypad Controls & Multi-Tap Mapping (Phase 4)

| Key(s) | Function |
| :--- | :--- |
| **`A` / `B` / `C`** | Select `NODE_01` / `NODE_02` / `NODE_03` as destination and immediately trigger `RREQ` route discovery |
| **`1`–`9`** | Nokia-style multi-tap text entry (`750 ms` auto-commit timeout): `1: . , ! ? 1`, `2: ABC2`, `3: DEF3`, `4: GHI4`, `5: JKL5`, `6: MNO6`, `7: PQRS7`, `8: TUV8`, `9: WXYZ9` |
| **`0` / `#`** | Insert space (commits any pending multi-tap character) |
| **`*`** | Backspace (cancels pending character first, or deletes last character in draft) |
| **`D`** | Send composed message draft (up to `119` bytes) over the active ESP-NOW route |

---

## Getting Started & Flashing Guide

### Option A: PlatformIO (Recommended — Unified Firmware)

[`platformio.ini`](platformio.ini) defines ready-to-flash environments for all three nodes without editing source files:

```bash
pio run -e node_01 -t upload        # NODE_01 (with keypad)
pio run -e node_02_relay -t upload  # NODE_02 (headless relay)
pio run -e node_03 -t upload        # NODE_03 (with keypad)
pio device monitor                  # Serial Monitor at 115200 baud
```

### Option B: Arduino IDE

1. Install **Arduino IDE** (tested on `2.3.10`) with the **ESP32 board package** (`ESP32 Dev Module`).
2. Install the **Keypad** library (by Mark Stanley, Alexander Brevig) via Arduino Library Manager (only needed when `ENABLE_KEYPAD` is `1`).
3. Open [`firmware/esp32_multihop_mesh/esp32_multihop_mesh.ino`](firmware/esp32_multihop_mesh/esp32_multihop_mesh.ino) (or any standalone phase sketch under `firmware/`).
4. In [`firmware/esp32_multihop_mesh/config.h`](firmware/esp32_multihop_mesh/config.h), set `NODE_ID` (`"NODE_01"`, `"NODE_02"`, `"NODE_03"`) and `ENABLE_KEYPAD` (`1` or `0`) per board.
   *(Note: In Phase 1 static routing, also verify `MAC_NODE_01`, `MAC_NODE_02`, and `MAC_NODE_03` match your physical ESP32 STA MAC addresses.)*
5. Select **ESP32 Dev Module**, upload to all three boards, and open Serial Monitor at **`115200` baud** (`Newline` line ending).

### Serial Monitor Commands

```text
NEIGHBORS            # List active 1-hop neighbors and MAC addresses
DISCOVER NODE_03     # Broadcast RREQ to establish a route to NODE_03
ROUTES               # Print forward routing table (destination, next hop, hop count, MAC)
REVERSE              # Print reverse routing table (source, next hop, hop count)
SEND NODE_03:Hello   # Transmit a message (unified firmware auto-discovers if no route is cached)
STATUS               # Print node info, uptime, free heap, and packet counters (unified firmware)
CLEAR                # Clear cached forward and reverse routes (unified firmware)
HELP                 # Print CLI command summary (unified firmware)
```

*(Phase 1 uses `<NODE_ID>:<message>`, e.g., `NODE_03:Hello`; Phase 2 supports `DISCOVER`, `ROUTES`, `REVERSE`, and `NEIGHBORS`.)*

---

## Experimental Results

### 1. Static Multi-Hop & Bounded Retry Verification (Phase 1)

`NODE_01` sends `"HELLO NODE 3"` via `NODE_02` to `NODE_03` and receives end-to-end delivery confirmation (`Message ID: 2`). When acknowledgements are absent (`NODE_02 -> NODE_01`, `Message ID: 3`), the sender retries 3 times at `1200 ms` intervals before reporting `DELIVERY FAILED`.

| End-to-End Multi-Hop Forwarding (`NODE_01 -> NODE_02 -> NODE_03`) | Bounded Timeout & Retry Failure |
| :---: | :---: |
| ![Static Multi-Hop End-to-End](assets/results/phase1_static_multihop_end_to_end.jpg) | ![Static Retry Failure](assets/results/phase1_static_ack_timeout_retry.jpg) |

### 2. Dynamic Neighbor Discovery & Two-Hop Route Establishment (Phases 2 & 3)

Nodes automatically discover neighbors via `HELLO` beacons and establish forward/reverse paths via `RREQ`/`RREP`. In two-hop tests (`NODE_02 -> NODE_01 -> NODE_03`), `NODE_03` received message `"96"` with `HOPS: 2` and returned an `ACK` along the learned reverse path.

| `RREQ` & Reverse Route Learning (`NODE_03`) | Two-Hop Delivery (`HOPS: 2`) | End-to-End `ACK` Confirmation |
| :---: | :---: | :---: |
| ![RREQ Reverse Route](assets/results/phase3_dynamic_rreq_reverse_route.png) | ![Two-Hop Delivery](assets/results/phase3_dynamic_two_hop_delivery.png) | ![ACK Confirmed](assets/results/phase3_dynamic_ack_confirmed.png) |

### 3. Observed Timing & Controlled Retry Behavior (Phase 3)

- **Individual Transaction Timing (`NODE_03 -> NODE_01 -> NODE_02`, Message ID `4`, `"HI"`):**
  - `DATA` sent: `15:07:21.496`
  - `ACK` received: `15:07:21.528` (**`32 ms`** send-to-ACK interval)
  - Delivery confirmation printed: `15:07:21.570` (**`74 ms`** total confirmation interval)
  *(Single-transaction Serial Monitor timestamp observation; not a statistical average across trials.)*
- **Bounded Retransmission Test (`NODE_02 -> NODE_01`, Message ID `3`):**
  - 4 total send attempts spaced by `~1500 ms` (`14:10:31.345` → `14:10:37.377`, `~6 s` total) terminating cleanly with `MESSAGE DELIVERY FAILED / MAXIMUM RETRIES EXCEEDED`.

<p align="center">
  <img src="assets/results/phase3_ack_timeout_annotated_retries.jpg" alt="Annotated ACK Timeout and Retries" width="700"/>
</p>

### 4. Keypad Messaging & Outdoor Range Test (Phase 4)

Keypad input on `NODE_01` and `NODE_03` successfully triggered `RREQ` discovery, multi-tap text composition (`"3"`, `"CAA"`), `DATA` transmission, and `ACK` confirmation. In low-obstruction outdoor testing, communication was reported over an approximate range of **500–600 m** (annotated test link **510–530 m**).

| Keypad Initialization & Commands | Keypad Send & ACK Confirmed | Outdoor Field Test (`510–530 m` Annotated) |
| :---: | :---: | :---: |
| ![Keypad Ready](assets/results/phase4_keypad_ready_commands.jpg) | ![Keypad Send ACK](assets/results/phase4_keypad_send_ack_confirmed.jpg) | ![Outdoor Range Test](assets/hardware/outdoor_range_test_510_530m.png) |

---

## Known Limitations & Future Scope

### Current Technical Limitations

- **Serial Monitor Output Dependency:** While message composition is physical via 4x4 keypads, received messages and routing logs are still displayed on a laptop Serial Monitor.
- **Small-Scale Prototype Validation:** Verified on 3 ESP32 nodes (`MAX_NEIGHBORS = 5`, `MAX_ROUTES = 10`); larger multi-hop topologies and quantitative multi-trial Packet Delivery Ratio (PDR) statistics remain to be benchmarked.
- **Unencrypted Traffic:** ESP-NOW peer encryption is disabled (`peer.encrypt = false`) and no application-layer encryption/authentication is implemented.
- **Stop-and-Wait & Manual Route Recovery:** Only one unacknowledged message (`pending.active`) can be in flight per sender at a time, and broken multi-hop paths require re-running route discovery (`DISCOVER` or pressing `A`/`B`/`C`).
- **Payload Cap:** Dynamic sketches restrict text payloads to `119` characters (`char payload[120]`).

### Future Scope

- Integrate local **OLED / LCD displays** on every node for fully standalone handheld operation without laptops.
- Add **AES-128 / authenticated encryption** and node identity verification.
- Implement **automatic route error detection (`RERR`) and link-quality-aware route selection**.
- Add **power-saving sleep scheduling**, rechargeable battery management, and **GPS coordinate sharing** for disaster-relief and remote industrial deployments.
