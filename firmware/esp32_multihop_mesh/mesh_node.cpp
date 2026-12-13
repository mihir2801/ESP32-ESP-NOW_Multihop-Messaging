#include "mesh_node.h"

#include <Arduino.h>
#include <WiFi.h>
#if __has_include(<esp_idf_version.h>)
#include <esp_idf_version.h>
#endif
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>

#include "config.h"
#include "protocol.h"
#include "routing.h"

#if LOG_VERBOSE
#define LOG_DBG(...) Serial.printf(__VA_ARGS__)
#else
#define LOG_DBG(...) do {} while (0)
#endif

namespace {

constexpr uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct RxItem {
  uint8_t data[sizeof(DataPacket)];
  uint8_t length;
  uint8_t mac[6];
};

struct PendingTx {
  MeshNode::PendingState state;
  char     destination[NODE_ID_LEN];
  char     payload[MAX_PAYLOAD_LEN];
  uint32_t messageID;
  uint8_t  retries;
  uint32_t timestampMs;
};

QueueHandle_t   g_rxQueue        = nullptr;
PendingTx       g_pending        = {};
MeshNode::Stats g_stats          = {};
uint32_t        g_helloSeq       = 0;
uint32_t        g_requestCounter = 0;
uint32_t        g_messageCounter = 0;
uint32_t        g_lastHelloMs    = 0;

bool ensurePeer(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) {
    return true;
  }

  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = WIFI_CHANNEL;
  peer.ifidx   = WIFI_IF_STA;
  peer.encrypt = false;

  esp_err_t err = esp_now_add_peer(&peer);
  if (err == ESP_OK || err == ESP_ERR_ESPNOW_EXIST) {
    return true;
  }

  Serial.printf("[ERROR] Failed to add ESP-NOW peer: %s\n", esp_err_to_name(err));
  return false;
}

esp_err_t sendPacket(const uint8_t *mac, const void *packet, size_t size) {
  if (!ensurePeer(mac)) {
    return ESP_FAIL;
  }
  return esp_now_send(mac, static_cast<const uint8_t *>(packet), size);
}

void sendHello() {
  HelloPacket pkt = {};
  pkt.packetType = PACKET_HELLO;
  safeCopyStr(pkt.nodeId, sizeof(pkt.nodeId), NODE_ID);
  pkt.sequence = ++g_helloSeq;

  if (sendPacket(BROADCAST_MAC, &pkt, sizeof(pkt)) == ESP_OK) {
    g_stats.txHello++;
  }
}

bool transmitPendingData() {
  if (g_pending.state == MeshNode::PENDING_IDLE) return false;

  int routeIdx = Routing::findForwardRoute(g_pending.destination);
  const RouteEntry *route = Routing::getForwardRoute(routeIdx);
  if (route == nullptr) {
    Serial.printf("[ERROR] No route to %s for transmission.\n", g_pending.destination);
    g_pending.state = MeshNode::PENDING_IDLE;
    g_stats.deliveryFailures++;
    return false;
  }

  DataPacket pkt = {};
  pkt.packetType = PACKET_DATA;
  safeCopyStr(pkt.source, sizeof(pkt.source), NODE_ID);
  safeCopyStr(pkt.destination, sizeof(pkt.destination), g_pending.destination);
  safeCopyStr(pkt.lastHop, sizeof(pkt.lastHop), NODE_ID);
  pkt.messageID = g_pending.messageID;
  pkt.hopCount  = 1;
  pkt.ttl       = DATA_TTL;
  safeCopyStr(pkt.payload, sizeof(pkt.payload), g_pending.payload);

  g_pending.state       = MeshNode::PENDING_WAIT_ACK;
  g_pending.timestampMs = millis();

  Serial.printf("\n[DATA TX] To: %s | NextHop: %s | MsgID: %lu | Attempt: %u/%u\n",
                g_pending.destination, route->nextHop,
                static_cast<unsigned long>(pkt.messageID),
                g_pending.retries + 1, MAX_RETRIES + 1);
  Serial.printf("          Payload: \"%s\"\n", pkt.payload);

  esp_err_t err = sendPacket(route->nextHopMac, &pkt, sizeof(pkt));
  if (err == ESP_OK) {
    g_stats.txData++;
    return true;
  }

  Serial.printf("[ERROR] DATA send failed: %s\n", esp_err_to_name(err));
  return false;
}

void sendAck(const DataPacket &data) {
  int revIdx = Routing::findReverseRoute(data.source);
  const ReverseRouteEntry *rev = Routing::getReverseRoute(revIdx);
  if (rev == nullptr) {
    Serial.printf("[ACK] No reverse route to %s for MsgID %lu.\n",
                  data.source, static_cast<unsigned long>(data.messageID));
    return;
  }

  AckPacket ack = {};
  ack.packetType = PACKET_ACK;
  safeCopyStr(ack.origin, sizeof(ack.origin), data.source);
  safeCopyStr(ack.destination, sizeof(ack.destination), data.destination);
  safeCopyStr(ack.lastHop, sizeof(ack.lastHop), NODE_ID);
  ack.messageID = data.messageID;
  ack.hopCount  = 1;
  ack.ttl       = DATA_TTL;

  LOG_DBG("[ACK TX] Origin: %s | NextHop: %s | MsgID: %lu\n",
          ack.origin, rev->nextHop, static_cast<unsigned long>(ack.messageID));

  esp_err_t err = sendPacket(rev->nextHopMac, &ack, sizeof(ack));
  if (err == ESP_OK) {
    g_stats.txAck++;
  } else {
    Serial.printf("[ERROR] ACK send failed: %s\n", esp_err_to_name(err));
  }
}

void processHello(const HelloPacket &pkt, const uint8_t *mac) {
  if (!isValidFixedStr(pkt.nodeId, sizeof(pkt.nodeId))) return;
  if (strcmp(pkt.nodeId, NODE_ID) == 0) return;

  g_stats.rxHello++;
  uint32_t nowMs = millis();
  bool isNew = false;

  if (!Routing::upsertNeighbor(pkt.nodeId, mac, nowMs, isNew)) return;

  ensurePeer(mac);
  Routing::updateForwardRoute(pkt.nodeId, pkt.nodeId, mac, 1, nowMs);

  if (isNew) {
    char macStr[18];
    formatMac(mac, macStr, sizeof(macStr));
    Serial.printf("[NEIGHBOR] Discovered %s (%s)\n", pkt.nodeId, macStr);
  }
}

void processRreq(RreqPacket pkt, const uint8_t *senderMac) {
  if (!isValidFixedStr(pkt.source, sizeof(pkt.source)) ||
      !isValidFixedStr(pkt.destination, sizeof(pkt.destination)) ||
      !isValidFixedStr(pkt.lastHop, sizeof(pkt.lastHop))) {
    return;
  }

  if (strcmp(pkt.source, NODE_ID) == 0) return;

  uint32_t nowMs = millis();
  if (Routing::isDuplicateRequest(pkt.source, pkt.requestId, nowMs)) {
    LOG_DBG("[RREQ] Duplicate %s#%lu dropped.\n",
            pkt.source, static_cast<unsigned long>(pkt.requestId));
    return;
  }

  Routing::rememberRequest(pkt.source, pkt.requestId, nowMs);
  Routing::updateReverseRoute(pkt.source, pkt.lastHop, senderMac, pkt.hopCount + 1, nowMs);

  LOG_DBG("[RREQ RX] %s -> %s via %s (hops=%u, ttl=%u)\n",
          pkt.source, pkt.destination, pkt.lastHop, pkt.hopCount, pkt.ttl);

  if (strcmp(pkt.destination, NODE_ID) == 0) {
    int revIdx = Routing::findReverseRoute(pkt.source);
    const ReverseRouteEntry *rev = Routing::getReverseRoute(revIdx);
    if (rev == nullptr) return;

    RrepPacket reply = {};
    reply.packetType = PACKET_RREP;
    safeCopyStr(reply.origin, sizeof(reply.origin), pkt.source);
    safeCopyStr(reply.destination, sizeof(reply.destination), pkt.destination);
    safeCopyStr(reply.lastHop, sizeof(reply.lastHop), NODE_ID);
    reply.requestId = pkt.requestId;
    reply.hopCount  = 0;

    LOG_DBG("[RREP TX] Target reached; replying to %s via %s\n",
            reply.origin, rev->nextHop);

    if (sendPacket(rev->nextHopMac, &reply, sizeof(reply)) == ESP_OK) {
      g_stats.rrepSent++;
    }
    return;
  }

  if (pkt.ttl <= 1) {
    LOG_DBG("[RREQ] TTL expired for %s -> %s\n", pkt.source, pkt.destination);
    return;
  }

  pkt.ttl--;
  pkt.hopCount++;
  safeCopyStr(pkt.lastHop, sizeof(pkt.lastHop), NODE_ID);

  LOG_DBG("[RREQ FWD] %s -> %s (hops=%u, ttl=%u)\n",
          pkt.source, pkt.destination, pkt.hopCount, pkt.ttl);
  sendPacket(BROADCAST_MAC, &pkt, sizeof(pkt));
}

void processRrep(RrepPacket pkt, const uint8_t *senderMac) {
  if (!isValidFixedStr(pkt.origin, sizeof(pkt.origin)) ||
      !isValidFixedStr(pkt.destination, sizeof(pkt.destination)) ||
      !isValidFixedStr(pkt.lastHop, sizeof(pkt.lastHop))) {
    return;
  }

  uint32_t nowMs = millis();
  Routing::updateForwardRoute(pkt.destination, pkt.lastHop, senderMac, pkt.hopCount + 1, nowMs);

  LOG_DBG("[RREP RX] Dest: %s | Origin: %s | Via: %s (hops=%u)\n",
          pkt.destination, pkt.origin, pkt.lastHop, pkt.hopCount + 1);

  if (strcmp(pkt.origin, NODE_ID) == 0) {
    Serial.printf("[ROUTE] Route to %s ready via %s (%u hop%s).\n",
                  pkt.destination, pkt.lastHop, pkt.hopCount + 1,
                  (pkt.hopCount + 1 == 1) ? "" : "s");

    if (g_pending.state == MeshNode::PENDING_DISCOVERING &&
        strcmp(g_pending.destination, pkt.destination) == 0) {
      transmitPendingData();
    }
    return;
  }

  int revIdx = Routing::findReverseRoute(pkt.origin);
  const ReverseRouteEntry *rev = Routing::getReverseRoute(revIdx);
  if (rev == nullptr) {
    LOG_DBG("[RREP] No reverse route to %s.\n", pkt.origin);
    return;
  }

  pkt.hopCount++;
  safeCopyStr(pkt.lastHop, sizeof(pkt.lastHop), NODE_ID);

  LOG_DBG("[RREP FWD] Forwarding to %s via %s\n", pkt.origin, rev->nextHop);
  if (sendPacket(rev->nextHopMac, &pkt, sizeof(pkt)) == ESP_OK) {
    g_stats.rrepSent++;
  }
}

void processData(DataPacket pkt, const uint8_t *senderMac) {
  if (!isValidFixedStr(pkt.source, sizeof(pkt.source)) ||
      !isValidFixedStr(pkt.destination, sizeof(pkt.destination)) ||
      !isValidFixedStr(pkt.lastHop, sizeof(pkt.lastHop))) {
    return;
  }
  pkt.payload[MAX_PAYLOAD_LEN - 1] = '\0';

  g_stats.rxData++;
  uint32_t nowMs = millis();

  // Refresh reverse route along active data path so ACKs can return reliably.
  Routing::updateReverseRoute(pkt.source, pkt.lastHop, senderMac, pkt.hopCount, nowMs);

  bool duplicate = Routing::isDuplicateMessage(pkt.source, pkt.messageID, nowMs);
  if (!duplicate) {
    Routing::rememberMessage(pkt.source, pkt.messageID, nowMs);
  }

  if (strcmp(pkt.destination, NODE_ID) == 0) {
    if (duplicate) {
      LOG_DBG("[DATA] Duplicate MsgID %lu from %s; resending ACK.\n",
              static_cast<unsigned long>(pkt.messageID), pkt.source);
    } else {
      Serial.println("\n========================================");
      Serial.printf(" MESSAGE RECEIVED FROM %s\n", pkt.source);
      Serial.printf(" Hops: %u | MsgID: %lu\n",
                    pkt.hopCount, static_cast<unsigned long>(pkt.messageID));
      Serial.printf(" Text: %s\n", pkt.payload);
      Serial.println("========================================");
    }
    sendAck(pkt);
    return;
  }

  if (pkt.ttl <= 1) {
    LOG_DBG("[DATA] TTL expired for MsgID %lu (%s -> %s).\n",
            static_cast<unsigned long>(pkt.messageID), pkt.source, pkt.destination);
    return;
  }

  int routeIdx = Routing::findForwardRoute(pkt.destination);
  const RouteEntry *route = Routing::getForwardRoute(routeIdx);
  if (route == nullptr) {
    Serial.printf("[DATA] No forward route to %s (dropping MsgID %lu).\n",
                  pkt.destination, static_cast<unsigned long>(pkt.messageID));
    return;
  }

  pkt.ttl--;
  pkt.hopCount++;
  safeCopyStr(pkt.lastHop, sizeof(pkt.lastHop), NODE_ID);

  LOG_DBG("[DATA FWD] %s -> %s via %s (MsgID=%lu, hops=%u)\n",
          pkt.source, pkt.destination, route->nextHop,
          static_cast<unsigned long>(pkt.messageID), pkt.hopCount);

  esp_err_t err = sendPacket(route->nextHopMac, &pkt, sizeof(pkt));
  if (err == ESP_OK) {
    g_stats.fwdData++;
  } else {
    Serial.printf("[ERROR] DATA forward failed: %s\n", esp_err_to_name(err));
  }
}

void processAck(AckPacket pkt) {
  if (!isValidFixedStr(pkt.origin, sizeof(pkt.origin)) ||
      !isValidFixedStr(pkt.destination, sizeof(pkt.destination)) ||
      !isValidFixedStr(pkt.lastHop, sizeof(pkt.lastHop))) {
    return;
  }

  g_stats.rxAck++;

  if (strcmp(pkt.origin, NODE_ID) == 0) {
    if (g_pending.state == MeshNode::PENDING_WAIT_ACK &&
        g_pending.messageID == pkt.messageID &&
        strcmp(g_pending.destination, pkt.destination) == 0) {
      uint32_t rttMs = millis() - g_pending.timestampMs;
      g_pending.state = MeshNode::PENDING_IDLE;
      g_stats.acksConfirmed++;

      Serial.println("\n[ACK] Message delivered successfully.");
      Serial.printf("      Dest: %s | MsgID: %lu | Hops: %u | LastAttemptRTT: %lu ms\n",
                    pkt.destination, static_cast<unsigned long>(pkt.messageID),
                    pkt.hopCount, static_cast<unsigned long>(rttMs));
    } else {
      LOG_DBG("[ACK] Stale/unmatched ACK for MsgID %lu.\n",
              static_cast<unsigned long>(pkt.messageID));
    }
    return;
  }

  if (pkt.ttl <= 1) {
    LOG_DBG("[ACK] TTL expired for MsgID %lu.\n", static_cast<unsigned long>(pkt.messageID));
    return;
  }

  int revIdx = Routing::findReverseRoute(pkt.origin);
  const ReverseRouteEntry *rev = Routing::getReverseRoute(revIdx);
  if (rev == nullptr) {
    LOG_DBG("[ACK] No reverse route to %s.\n", pkt.origin);
    return;
  }

  pkt.ttl--;
  pkt.hopCount++;
  safeCopyStr(pkt.lastHop, sizeof(pkt.lastHop), NODE_ID);

  LOG_DBG("[ACK FWD] To %s via %s (MsgID=%lu)\n",
          pkt.origin, rev->nextHop, static_cast<unsigned long>(pkt.messageID));

  if (sendPacket(rev->nextHopMac, &pkt, sizeof(pkt)) != ESP_OK) {
    Serial.println("[ERROR] ACK forward failed.");
  }
}

void processReceivedPackets() {
  RxItem item;
  while (xQueueReceive(g_rxQueue, &item, 0) == pdTRUE) {
    uint8_t type = item.data[0];

    if (type == PACKET_HELLO && item.length == sizeof(HelloPacket)) {
      HelloPacket pkt;
      memcpy(&pkt, item.data, sizeof(pkt));
      processHello(pkt, item.mac);
    } else if (type == PACKET_RREQ && item.length == sizeof(RreqPacket)) {
      RreqPacket pkt;
      memcpy(&pkt, item.data, sizeof(pkt));
      processRreq(pkt, item.mac);
    } else if (type == PACKET_RREP && item.length == sizeof(RrepPacket)) {
      RrepPacket pkt;
      memcpy(&pkt, item.data, sizeof(pkt));
      processRrep(pkt, item.mac);
    } else if (type == PACKET_DATA && item.length == sizeof(DataPacket)) {
      DataPacket pkt;
      memcpy(&pkt, item.data, sizeof(pkt));
      processData(pkt, item.mac);
    } else if (type == PACKET_ACK && item.length == sizeof(AckPacket)) {
      AckPacket pkt;
      memcpy(&pkt, item.data, sizeof(pkt));
      processAck(pkt);
    }
  }
}

void checkPendingTimeouts(uint32_t nowMs) {
  if (g_pending.state == MeshNode::PENDING_DISCOVERING) {
    if (nowMs - g_pending.timestampMs >= DISCOVERY_TIMEOUT_MS) {
      Serial.printf("\n[ERROR] Route discovery timed out for %s.\n", g_pending.destination);
      g_pending.state = MeshNode::PENDING_IDLE;
      g_stats.deliveryFailures++;
    }
    return;
  }

  if (g_pending.state == MeshNode::PENDING_WAIT_ACK) {
    if (nowMs - g_pending.timestampMs < ACK_TIMEOUT_MS) {
      return;
    }

    if (g_pending.retries < MAX_RETRIES) {
      g_pending.retries++;
      Serial.printf("[RETRY] ACK timeout for MsgID %lu; retransmitting (%u/%u)...\n",
                    static_cast<unsigned long>(g_pending.messageID),
                    g_pending.retries, MAX_RETRIES);
      transmitPendingData();
    } else {
      Serial.printf("\n[FAILED] Delivery to %s failed after %u retries (MsgID %lu).\n",
                    g_pending.destination, MAX_RETRIES,
                    static_cast<unsigned long>(g_pending.messageID));
      Routing::invalidateForwardRoute(g_pending.destination);
      g_pending.state = MeshNode::PENDING_IDLE;
      g_stats.deliveryFailures++;
    }
  }
}

#if defined(ESP_IDF_VERSION) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0))
void onDataReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (info == nullptr || data == nullptr) return;
  const uint8_t *srcMac = info->src_addr;
#else
void onDataReceive(const uint8_t *macAddr, const uint8_t *data, int len) {
  if (macAddr == nullptr || data == nullptr) return;
  const uint8_t *srcMac = macAddr;
#endif
  if (g_rxQueue == nullptr || len < 1 || len > static_cast<int>(sizeof(RxItem::data))) {
    return;
  }

  RxItem item = {};
  memcpy(item.data, data, static_cast<size_t>(len));
  item.length = static_cast<uint8_t>(len);
  memcpy(item.mac, srcMac, 6);

  if (xQueueSend(g_rxQueue, &item, 0) != pdTRUE) {
    g_stats.rxQueueDrops++;
  }
}

}  // namespace

namespace MeshNode {

bool init() {
  Routing::init();
  memset(&g_pending, 0, sizeof(g_pending));
  memset(&g_stats, 0, sizeof(g_stats));

  g_rxQueue = xQueueCreate(RX_QUEUE_DEPTH, sizeof(RxItem));
  if (g_rxQueue == nullptr) {
    Serial.println("[FATAL] Failed to create RX queue.");
    return false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    Serial.println("[FATAL] ESP-NOW initialization failed.");
    return false;
  }

  esp_now_register_recv_cb(onDataReceive);
  ensurePeer(BROADCAST_MAC);

  sendHello();
  g_lastHelloMs = millis();
  return true;
}

void update() {
  uint32_t nowMs = millis();

  if (nowMs - g_lastHelloMs >= HELLO_INTERVAL_MS) {
    sendHello();
    g_lastHelloMs = nowMs;
  }

  Routing::expireNeighbors(nowMs);
  processReceivedPackets();
  checkPendingTimeouts(nowMs);
}

bool startDiscovery(const char *destination) {
  if (destination == nullptr || !isValidFixedStr(destination, NODE_ID_LEN)) {
    Serial.println("[ERROR] Invalid destination node ID.");
    return false;
  }
  if (strcmp(destination, NODE_ID) == 0) {
    Serial.println("[ERROR] Cannot discover self.");
    return false;
  }

  uint32_t nowMs = millis();
  RreqPacket pkt = {};
  pkt.packetType = PACKET_RREQ;
  safeCopyStr(pkt.source, sizeof(pkt.source), NODE_ID);
  safeCopyStr(pkt.destination, sizeof(pkt.destination), destination);
  safeCopyStr(pkt.lastHop, sizeof(pkt.lastHop), NODE_ID);
  pkt.requestId = ++g_requestCounter;
  pkt.hopCount  = 0;
  pkt.ttl       = REQUEST_TTL;

  Routing::rememberRequest(NODE_ID, pkt.requestId, nowMs);

  Serial.printf("[RREQ TX] Discovering route to %s (ReqID=%lu)...\n",
                destination, static_cast<unsigned long>(pkt.requestId));

  if (sendPacket(BROADCAST_MAC, &pkt, sizeof(pkt)) == ESP_OK) {
    g_stats.rreqSent++;
    return true;
  }
  return false;
}

bool sendMessage(const char *destination, const char *message) {
  if (destination == nullptr || message == nullptr ||
      !isValidFixedStr(destination, NODE_ID_LEN) ||
      !isValidFixedStr(message, MAX_PAYLOAD_LEN)) {
    Serial.println("[ERROR] Invalid destination or message length.");
    return false;
  }
  if (strcmp(destination, NODE_ID) == 0) {
    Serial.println("[ERROR] Cannot send message to self.");
    return false;
  }
  if (g_pending.state != PENDING_IDLE) {
    Serial.println("[BUSY] Previous message is still in progress.");
    return false;
  }

  uint32_t nowMs = millis();
  safeCopyStr(g_pending.destination, sizeof(g_pending.destination), destination);
  safeCopyStr(g_pending.payload, sizeof(g_pending.payload), message);
  g_pending.messageID   = ++g_messageCounter;
  g_pending.retries     = 0;
  g_pending.timestampMs = nowMs;

  Routing::rememberMessage(NODE_ID, g_pending.messageID, nowMs);

  if (Routing::findForwardRoute(destination) != -1) {
    g_pending.state = PENDING_WAIT_ACK;
    return transmitPendingData();
  }

  Serial.printf("[ROUTE] No cached route to %s; starting auto-discovery...\n", destination);
  g_pending.state = PENDING_DISCOVERING;
  if (!startDiscovery(destination)) {
    g_pending.state = PENDING_IDLE;
    return false;
  }
  return true;
}

bool isBusy() {
  return g_pending.state != PENDING_IDLE;
}

PendingState pendingState() {
  return g_pending.state;
}

const Stats &stats() {
  return g_stats;
}

void printStatus() {
  const char *stateStr = "IDLE";
  if (g_pending.state == PENDING_DISCOVERING) stateStr = "DISCOVERING";
  else if (g_pending.state == PENDING_WAIT_ACK) stateStr = "WAIT_ACK";

  Serial.println("\n--- Node Status ---");
  Serial.printf("  Node ID        : %s\n", NODE_ID);
  Serial.printf("  MAC Address    : %s\n", WiFi.macAddress().c_str());
  Serial.printf("  Wi-Fi Channel  : %d\n", WIFI_CHANNEL);
  Serial.printf("  Keypad Enabled : %s\n", ENABLE_KEYPAD ? "YES" : "NO");
  Serial.printf("  Uptime         : %lu s\n", static_cast<unsigned long>(millis() / 1000));
  Serial.printf("  Free Heap      : %lu bytes\n", static_cast<unsigned long>(ESP.getFreeHeap()));
  Serial.printf("  Pending State  : %s\n", stateStr);
  Serial.printf("  Tables         : %u neighbors | %u fwd routes | %u rev routes\n",
                static_cast<unsigned>(Routing::activeNeighborCount()),
                static_cast<unsigned>(Routing::activeForwardRouteCount()),
                static_cast<unsigned>(Routing::activeReverseRouteCount()));
  Serial.printf("  HELLO (TX/RX)  : %lu / %lu\n",
                static_cast<unsigned long>(g_stats.txHello),
                static_cast<unsigned long>(g_stats.rxHello));
  Serial.printf("  RREQ / RREP TX : %lu / %lu\n",
                static_cast<unsigned long>(g_stats.rreqSent),
                static_cast<unsigned long>(g_stats.rrepSent));
  Serial.printf("  DATA (TX/RX/F) : %lu / %lu / %lu\n",
                static_cast<unsigned long>(g_stats.txData),
                static_cast<unsigned long>(g_stats.rxData),
                static_cast<unsigned long>(g_stats.fwdData));
  Serial.printf("  ACK  (TX/RX/OK): %lu / %lu / %lu\n",
                static_cast<unsigned long>(g_stats.txAck),
                static_cast<unsigned long>(g_stats.rxAck),
                static_cast<unsigned long>(g_stats.acksConfirmed));
  Serial.printf("  Failures/Drops : %lu / %lu\n",
                static_cast<unsigned long>(g_stats.deliveryFailures),
                static_cast<unsigned long>(g_stats.rxQueueDrops));
  Serial.println("-------------------");
}

}  // namespace MeshNode
