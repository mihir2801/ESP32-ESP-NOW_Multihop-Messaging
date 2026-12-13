# Minor Project Report: ESP32-Based Network for Offline Peer-to-Peer Messaging

- **Title:** ESP32-Based Network for Offline Peer-to-Peer Messaging
- **Authors:** Hemang Shreemali (`23BIT140`), Mihir Aadki (`23BIT141`)
- **Supervisor:** Dr. Kirti Kant Sharma (Assistant Professor, Department of ICT)
- **Institution:** Department of Information and Communication Technology, School of Technology, Pandit Deendayal Energy University (PDEU), Gandhinagar
- **Academic Year:** 2026–2027

---

## 1. Abstract & Motivation

Conventional messaging platforms depend on cellular networks, internet backhaul, or centralized Wi-Fi infrastructure. In disaster zones, remote field deployments, or infrastructure-less environments, direct device-to-device wireless links remain limited by single-hop radio range, and static next-hop configurations break whenever node availability changes.

This project designs and validates an offline, decentralized peer-to-peer (P2P) multihop messaging network built on **ESP32** microcontrollers and the **ESP-NOW** protocol. The system combines periodic `HELLO` neighbor discovery, on-demand `RREQ`/`RREP` route establishment, multihop `DATA` forwarding, end-to-end `ACK` reliability with automatic retries and duplicate suppression, and physical **4×4 matrix keypad** multi-tap text entry.

---

## 2. Objectives

1. Establish infrastructure-free wireless communication between ESP32 nodes using ESP-NOW (no router, cellular, or internet).
2. Implement static multi-hop forwarding across three nodes as a baseline (`Phase 1`).
3. Add automatic neighbor discovery via periodic `HELLO` beacons (`Phase 2`).
4. Establish dynamic routes on demand using `RREQ` and `RREP` packets (`Phase 2`).
5. Ensure reliable delivery using end-to-end `ACK`, automatic retransmissions, duplicate packet detection, and TTL bounds (`Phase 3`).
6. Integrate 4×4 matrix keypads with multi-tap text entry alongside Serial Monitor observability (`Phase 4`).
7. Evaluate outdoor communication range, send-to-ACK latency, and multi-hop functional reliability.

---

## 3. System Architecture & Hardware Setup

### 3.1 Node Roles

The experimental prototype consists of **three ESP32 boards** and **two 4×4 matrix membrane keypads**:

- **`NODE_01`** — ESP32 + 4×4 matrix keypad (laptop USB-powered, Serial Monitor enabled).
- **`NODE_02`** — ESP32 relay/endpoint node without keypad (power-bank powered for portable positioning).
- **`NODE_03`** — ESP32 + 4×4 matrix keypad (laptop USB-powered, Serial Monitor enabled).

Roles (source, intermediate relay, destination) are dynamic and shift based on the active route and selected destination.

### 3.2 Hardware & Software Requirements

| Component / Tool | Quantity | Purpose |
| --- | --- | --- |
| ESP32 microcontroller (`esp32dev`) | 3 | Wireless communication, packet processing, routing |
| 4×4 matrix membrane keypad | 2 | Physical multi-tap text message input |
| USB cables & jumper wires | 3 / as req. | Power, flashing, Serial Monitor, keypad GPIO wiring |
| Laptops / Power bank | 2 / 1 | Programming, Serial monitoring, portable relay power |
| Arduino IDE (`2.3.10`) / PlatformIO | — | Firmware build, upload, and Serial Monitor (`115200` baud) |
| ESP-NOW & Wi-Fi libraries | — | Connectionless MAC-layer peer communication (`Wi-Fi STA`, Channel `1`) |
| `Keypad` library | — | Row/column matrix scanning (`35 ms` debounce, `600 ms` hold) |

### 3.3 Keypad GPIO Mapping

| Keypad Line | ESP32 GPIO |
| --- | --- |
| Rows `R1`–`R4` | `13`, `12`, `14`, `27` |
| Columns `C1`–`C4` | `26`, `25`, `33`, `32` |

> [!NOTE]
> `GPIO 12` (`MTDI`) is an ESP32 strapping pin; keep keys wired to Row 2 unpressed during boot/reset.

---

## 4. Development Phases & Unified Codebase

The system was developed incrementally across four phases:

| Phase | Milestone | Capabilities |
| --- | --- | --- |
| **Phase 1** | Static Routing | Predefined MAC addresses, fixed next-hop forwarding, `1200 ms` ACK timeout, 3 retries, `TTL = 5` |
| **Phase 2** | Dynamic Node Discovery | Channel `1` `HELLO` beacons (`2000 ms` interval, `6000 ms` timeout), `RREQ`/`RREP` route setup, neighbor/forward/reverse tables |
| **Phase 3** | Dynamic Messaging (Serial) | Serial CLI (`DISCOVER`, `SEND`, `NEIGHBORS`, `ROUTES`, `REVERSE`), `157 B` `DATA` packet, `1500 ms` ACK timeout, duplicate detection, FreeRTOS RX queue |
| **Phase 4** | Dynamic Messaging (Keypad) | 4×4 matrix keypad multi-tap input (`750 ms` commit timeout), `A`/`B`/`C` destination selection, `D` send, `*` backspace, `0`/`#` space |

### Post-Report Codebase Refactor (`firmware/esp32_multihop_mesh/`)

Following the four-phase prototype, all firmware sketches were organized under `firmware/` (retaining the original standalone phase sketches alongside the consolidated modular firmware `firmware/esp32_multihop_mesh/`):

- **Single unified codebase** supporting both keypad nodes (`ENABLE_KEYPAD = 1`) and headless relays (`ENABLE_KEYPAD = 0`) via `config.h` and `platformio.ini`.
- **Auto-discovery on `SEND`**: sending to an undiscovered destination triggers `RREQ` automatically (`PENDING_DISCOVERING`) and transmits upon `RREP` arrival (`DISCOVERY_TIMEOUT_MS = 3000 ms`).
- **Stale multi-hop route invalidation**: neighbor timeouts now invalidate both 1-hop routes and any multi-hop routes traversing the expired `nextHop`; failed ACK retries also invalidate the cached destination route.
- **Expanded capacities & diagnostics**: `MAX_NEIGHBORS = 8`, `MAX_ROUTES = 16`, `MAX_REVERSE_ROUTES = 16`, `MAX_SEEN = 24` (updated from initial `5`/`10`/`10`/`20` prototype limits), plus non-blocking Serial CLI commands `STATUS`, `CLEAR`, and `HELP`.

---

## 5. Static vs. Dynamic Routing Comparison

| Parameter | Static Routing (Phase 1) | Dynamic Routing (Phases 2–4) |
| --- | --- | --- |
| MAC configuration | Manually hardcoded | Automatically learned via `HELLO` |
| Node discovery | None | Periodic `HELLO` (`2000 ms`) |
| Route establishment | Predefined | On-demand `RREQ` / `RREP` |
| Intermediate-node selection | Fixed | Route-dependent (hop-count metric) |
| Multi-hop forwarding | Supported | Supported |
| End-to-end ACK & retries | Supported (`1200 ms`, 3 retries) | Supported (`1500 ms`, 3 retries) |
| Control overhead | Low | Moderate (`HELLO`, `RREQ`, `RREP`) |
| Topology adaptability | Manual reconfiguration | Automatic re-discovery & timeout cleanup |

---

## 6. Experimental Verification & Performance Evaluation

### 6.1 Summary of Results

| Performance Parameter | Observed Result |
| --- | --- |
| Nodes / Keypads tested | `3` ESP32 nodes / `2` 4×4 matrix keypads |
| Wireless protocol | ESP-NOW (Wi-Fi Channel `1`, no router/internet) |
| Dynamic route discovery | Verified (`RREQ` flooding + `RREP` reverse-path setup) |
| Multi-hop forwarding | Verified over 2 hops (e.g., `NODE_02` → `NODE_01` → `NODE_03`, `Hops: 2`) |
| Outdoor communication range | **~510–530 m** (low-obstruction outdoor test; approx. `500–600 m` range) |
| Observed send-to-ACK interval | **`32 ms`** (`15:07:21.496` → `15:07:21.528`, `NODE_03` → `NODE_01` → `NODE_02`) |
| Observed delivery confirmation interval | **`74 ms`** (`15:07:21.496` → `15:07:21.570`, Serial Monitor confirmation log) |
| Duplicate filtering & retransmission | Implemented & functionally verified |
| Keypad multi-tap composition | Implemented & functionally verified (`NODE_03` → `NODE_01` end-to-end ACK) |
| Statistical Packet Delivery Ratio (PDR) | Quantitative multi-trial PDR benchmark pending |

> [!NOTE]
> The `32 ms` send-to-ACK and `74 ms` confirmation timings represent single recorded Serial Monitor transactions (`NODE_03` → `NODE_02` via `NODE_01`), rather than multi-trial mean latency or one-way propagation delay.

---

## 7. Known Limitations & Future Scope

### Current Limitations
- Tested on a 3-node prototype; large-scale dense mesh behavior has not yet been benchmarked.
- No application-layer payload encryption or node authentication (ESP-NOW peers run unencrypted).
- Fixed `119`-character payload ceiling per `DataPacket` (`120`-byte buffer including null terminator).
- Incoming messages and status still rely on the Serial Monitor (no standalone OLED/LCD screen yet).
- No battery/deep-sleep power profiling or multi-trial statistical PDR study completed yet.

### Future Improvements
1. **Standalone Display**: Add an I2C OLED/LCD display so keypad nodes operate completely untethered from a laptop.
2. **Security**: Add AES-128/ChaCha20 payload encryption, replay protection, and peer authentication.
3. **Power Optimization**: Battery management, compact handheld enclosure, and synchronized sleep scheduling.
4. **Link-Quality Routing & GPS**: Incorporate RSSI/link-quality metrics into route selection and optional GPS coordinate sharing for disaster/field use.
5. **Statistical Benchmarking**: Automated multi-trial PDR, throughput, and latency measurements across indoor and outdoor topologies.

---

## 8. References

1. R. Pasic, I. Kuzmanov, and K. Atanasovski, "ESP-NOW communication protocol with ESP32," *Challenges of the Future*, vol. 6, no. 1, pp. 53–60, 2021, doi: `10.37886/ip.2021.019`.
2. M. S. Abdul, S. M. Sam, N. Mohamed, N. H. Hassan, A. Azizan, and Y. M. Yusof, "Peer to peer communication for the Internet of Things using ESP32 microcontroller for indoor environments," in *Proc. 13th Int. Conf. on Information and Communication Technology Convergence (ICTC)*, 2022, doi: `10.1109/ICTC55196.2022.9952832`.
3. D. Urazayev, A. Eduard, M. Ahsan, and D. Zorbas, "Indoor performance evaluation of ESP-NOW," in *Proc. IEEE Int. Conf. on Smart Information Systems and Technologies (SIST)*, Astana, Kazakhstan, 2023.
4. Y. Magzym, A. Eduard, D. Urazayev, X. Fafoutis, and D. Zorbas, "Synchronized ESP-NOW for improved energy efficiency," in *Proc. 11th IEEE Int. Black Sea Conf. on Communications and Networking (BlackSeaCom)*, pp. 57–62, 2023, doi: `10.1109/BlackSeaCom58138.2023.10299761`.
5. B. Becker, C. Oberli, J. Zobel, R. Steinmetz, and T. Meuser, "ESP-NOW performance in outdoor environments: Field experiments and analysis," in *Proc. 20th IEEE/IFIP Wireless On-Demand Network Systems and Services Conf. (WONS)*, 2025.
6. A. Mardamsyah, G. W. Saragih, A. F. Zhafran, I. R. Simanjuntak, and M. F. Riadi, "Implementation of ESP-NOW communication with mesh network topology as a form of interoperability in the network-centric warfare concept," *Journal of Education, Humaniora and Social Sciences (JEHSS)*, vol. 7, no. 2, pp. 707–727, 2024, doi: `10.34007/jehss.v7i2.2374`.
7. S. M. T. S. Senaratna et al., "LifeBeacon: Offline emergency communication and victim detection system for disaster areas," in *Proc. 16th Int. Conf. on Ubiquitous and Future Networks (ICUFN)*, 2025, doi: `10.1109/ICUFN65838.2025.11170028`.
8. S. Padwekar, S. Patil, S. Ransing, and P. Pawar, "Smart healthcare monitoring via peer-to-peer communication in resource-constrained environments," in *Proc. 3rd Int. Conf. on Microwave, Antenna and Communication (MAC)*, 2025, doi: `10.1109/MAC64480.2025.11140586`.
9. P. Vishnu Kumar, V. Ganesh Chandra, S. G. Nandan Kumar, K. Shiva Kumar, and J. V. Deekshith, "IoT-based P2P / end-to-end secure communication device using ESP32," in *Proc. 9th Int. Conf. on Trends in Electronics and Informatics (ICOEI)*, 2026, doi: `10.1109/ICOEI68323.2026.11541320`.
10. A. D. Margale, P. S. Mankar, and B. G. Waghmare, "Offline mesh-based wireless communication system using ESP32 and OLED display with ESP-NOW protocol," *Int. Journal for Research in Applied Science & Engineering Technology (IJRASET)*, vol. 14, no. 6, Jun. 2026, doi: `10.22214/ijraset.2026.83455`.
11. I. F. de Vito, A. de Sousa Tacca, G. P. Aquino, and E. C. Vilas Boas, "A novel secure communication scheme for Bluetooth Low Energy devices," in *Proc. IEEE Int. Conf. on Internet of Things and Intelligence Systems (IoTaIS)*, 2024, doi: `10.1109/IoTaIS64014.2024.10799446`.
