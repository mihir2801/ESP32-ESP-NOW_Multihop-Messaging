
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

// =====================================
// CHANGE THIS FOR EACH ESP32
// =====================================

#define NODE_ID "NODE_02"

// NODE_02: "NODE_02"
// NODE_03: "NODE_03"

// =====================================
// CONFIGURATION
// =====================================

#define WIFI_CHANNEL 1
#define HELLO_INTERVAL 2000
#define NEIGHBOR_TIMEOUT 6000

#define REQUEST_TTL 5
#define MAX_NEIGHBORS 5
#define MAX_ROUTES 10
#define MAX_REVERSE_ROUTES 10
#define MAX_SEEN_REQUESTS 20

#define PACKET_HELLO 3
#define PACKET_RREQ  4
#define PACKET_RREP  5

const uint8_t BROADCAST_MAC[] = {
  0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

// =====================================
// PACKET STRUCTURES
// =====================================

#pragma pack(push, 1)

struct HelloPacket {
  uint8_t packetType;
  char nodeId[10];
  uint32_t sequence;
};

struct RreqPacket {
  uint8_t packetType;
  char source[10];
  char destination[10];
  char lastHop[10];
  uint32_t requestId;
  uint8_t hopCount;
  uint8_t ttl;
};

struct RrepPacket {
  uint8_t packetType;
  char origin[10];
  char destination[10];
  char lastHop[10];
  uint32_t requestId;
  uint8_t hopCount;
};

#pragma pack(pop)

// =====================================
// RECEIVE QUEUE
// =====================================

struct RxItem {
  uint8_t data[sizeof(RreqPacket)];
  uint8_t length;
  uint8_t mac[6];
};

QueueHandle_t rxQueue;

// =====================================
// TABLE STRUCTURES
// =====================================

struct Neighbor {
  char nodeId[10];
  uint8_t mac[6];
  unsigned long lastSeen;
  bool active;
};

struct RouteEntry {
  char destination[10];
  char nextHop[10];
  uint8_t nextHopMac[6];
  uint8_t hopCount;
  bool valid;
};

struct ReverseRouteEntry {
  char source[10];
  char nextHop[10];
  uint8_t nextHopMac[6];
  uint8_t hopCount;
  bool valid;
};

struct SeenRequest {
  char source[10];
  uint32_t requestId;
  unsigned long timestamp;
  bool valid;
};

Neighbor neighbors[MAX_NEIGHBORS];
RouteEntry routes[MAX_ROUTES];
ReverseRouteEntry reverseRoutes[MAX_REVERSE_ROUTES];
SeenRequest seenRequests[MAX_SEEN_REQUESTS];

uint32_t helloSequence = 0;
uint32_t requestCounter = 0;

unsigned long lastHello = 0;

// =====================================
// MAC / PEER MANAGEMENT
// =====================================


bool addPeer(const uint8_t *mac) {

  if (esp_now_is_peer_exist(mac)) {
    return true;
  }

  esp_now_peer_info_t peer = {};

  memcpy(peer.peer_addr, mac, 6);

  peer.channel = WIFI_CHANNEL;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;

  esp_err_t result = esp_now_add_peer(&peer);

  if (result == ESP_OK ||
      result == ESP_ERR_ESPNOW_EXIST) {
    return true;
  }

  Serial.print("Peer add failed: ");
  Serial.println(esp_err_to_name(result));

  return false;
}


void printMac(const uint8_t *mac) {

  for (int i = 0; i < 6; i++) {
    if (mac[i] < 16) Serial.print("0");

    Serial.print(mac[i], HEX);

    if (i < 5) Serial.print(":");
  }
}

// =====================================
// TABLE LOOKUPS
// =====================================

int findNeighbor(const char *nodeId) {

  for (int i = 0; i < MAX_NEIGHBORS; i++) {
    if (neighbors[i].active &&
        strcmp(neighbors[i].nodeId, nodeId) == 0) {
      return i;
    }
  }

  return -1;
}

int findRoute(const char *destination) {

  for (int i = 0; i < MAX_ROUTES; i++) {
    if (routes[i].valid &&
        strcmp(routes[i].destination, destination) == 0) {
      return i;
    }
  }

  return -1;
}

int findReverseRoute(const char *source) {

  for (int i = 0; i < MAX_REVERSE_ROUTES; i++) {
    if (reverseRoutes[i].valid &&
        strcmp(reverseRoutes[i].source, source) == 0) {
      return i;
    }
  }

  return -1;
}

// =====================================
// DIRECT NEIGHBOR DISCOVERY
// =====================================

void processHello(
  const HelloPacket &packet,
  const uint8_t *senderMac
) {

  if (strcmp(packet.nodeId, NODE_ID) == 0) {
    return;
  }

  int index = findNeighbor(packet.nodeId);

  if (index == -1) {

    for (int i = 0; i < MAX_NEIGHBORS; i++) {
      if (!neighbors[i].active) {
        index = i;
        break;
      }
    }
  }

  if (index == -1) return;

  bool wasInactive = !neighbors[index].active;

  strcpy(neighbors[index].nodeId, packet.nodeId);
  memcpy(neighbors[index].mac, senderMac, 6);

  neighbors[index].lastSeen = millis();
  neighbors[index].active = true;

  addPeer(senderMac);

  // Add or refresh direct route

  int routeIndex = findRoute(packet.nodeId);

  if (routeIndex == -1) {

    for (int i = 0; i < MAX_ROUTES; i++) {
      if (!routes[i].valid) {
        routeIndex = i;
        break;
      }
    }
  }

  if (routeIndex != -1) {

    strcpy(routes[routeIndex].destination, packet.nodeId);
    strcpy(routes[routeIndex].nextHop, packet.nodeId);

    memcpy(routes[routeIndex].nextHopMac, senderMac, 6);

    routes[routeIndex].hopCount = 1;
    routes[routeIndex].valid = true;
  }

  if (wasInactive) {
    Serial.print("NEIGHBOR DISCOVERED: ");
    Serial.println(packet.nodeId);
  }
}

void sendHello() {

  HelloPacket packet = {};

  packet.packetType = PACKET_HELLO;

  strcpy(packet.nodeId, NODE_ID);

  packet.sequence = ++helloSequence;

  esp_now_send(
    BROADCAST_MAC,
    (uint8_t *)&packet,
    sizeof(packet)
  );
}

void checkNeighborTimeouts() {

  for (int i = 0; i < MAX_NEIGHBORS; i++) {

    if (neighbors[i].active &&
        millis() - neighbors[i].lastSeen > NEIGHBOR_TIMEOUT) {

      Serial.print("NEIGHBOR INACTIVE: ");
      Serial.println(neighbors[i].nodeId);

      neighbors[i].active = false;

      // Invalidate its direct route

      int routeIndex = findRoute(neighbors[i].nodeId);

      if (routeIndex != -1) {
        routes[routeIndex].valid = false;
      }
    }
  }
}

// =====================================
// RREQ DUPLICATE MANAGEMENT
// =====================================

bool isDuplicateRequest(
  const char *source,
  uint32_t requestId
) {

  for (int i = 0; i < MAX_SEEN_REQUESTS; i++) {

    if (seenRequests[i].valid &&
        millis() - seenRequests[i].timestamp > 20000) {

      seenRequests[i].valid = false;
    }

    if (seenRequests[i].valid &&
        strcmp(seenRequests[i].source, source) == 0 &&
        seenRequests[i].requestId == requestId) {

      return true;
    }
  }

  return false;
}

void rememberRequest(
  const char *source,
  uint32_t requestId
) {

  int index = -1;

  for (int i = 0; i < MAX_SEEN_REQUESTS; i++) {
    if (!seenRequests[i].valid) {
      index = i;
      break;
    }
  }

  if (index == -1) {
    index = 0;
  }

  strcpy(seenRequests[index].source, source);

  seenRequests[index].requestId = requestId;
  seenRequests[index].timestamp = millis();
  seenRequests[index].valid = true;
}

// =====================================
// REVERSE ROUTE LEARNING
// =====================================

void learnReverseRoute(
  const RreqPacket &packet,
  const uint8_t *senderMac
) {

  int index = findReverseRoute(packet.source);

  if (index == -1) {

    for (int i = 0; i < MAX_REVERSE_ROUTES; i++) {
      if (!reverseRoutes[i].valid) {
        index = i;
        break;
      }
    }
  }

  if (index == -1) return;

  strcpy(reverseRoutes[index].source, packet.source);

  strcpy(reverseRoutes[index].nextHop, packet.lastHop);

  memcpy(reverseRoutes[index].nextHopMac, senderMac, 6);

  reverseRoutes[index].hopCount = packet.hopCount + 1;

  reverseRoutes[index].valid = true;

  Serial.print("REVERSE ROUTE LEARNED: TO ");
  Serial.print(packet.source);

  Serial.print(" VIA ");
  Serial.print(packet.lastHop);

  Serial.print(" HOPS: ");
  Serial.println(reverseRoutes[index].hopCount);
}

// =====================================
// FORWARD ROUTE LEARNING
// =====================================

void learnForwardRoute(
  const RrepPacket &packet,
  const uint8_t *senderMac
) {

  int index = findRoute(packet.destination);

  if (index == -1) {

    for (int i = 0; i < MAX_ROUTES; i++) {
      if (!routes[i].valid) {
        index = i;
        break;
      }
    }
  }

  if (index == -1) return;

  strcpy(routes[index].destination, packet.destination);

  // RREP sender is the next hop towards destination

  strcpy(routes[index].nextHop, packet.lastHop);

  memcpy(routes[index].nextHopMac, senderMac, 6);

  routes[index].hopCount = packet.hopCount + 1;
  routes[index].valid = true;

  Serial.print("FORWARD ROUTE LEARNED: TO ");
  Serial.print(packet.destination);

  Serial.print(" VIA ");
  Serial.print(packet.lastHop);

  Serial.print(" HOPS: ");
  Serial.println(routes[index].hopCount);
}

// =====================================
// RREP SENDING
// =====================================

void sendRrep(
  const char *origin,
  const char *destination,
  uint32_t requestId
) {

  int reverseIndex = findReverseRoute(origin);

  if (reverseIndex == -1) {

    Serial.println("ERROR: NO REVERSE ROUTE FOR RREP");
    return;
  }

  RrepPacket packet = {};

  packet.packetType = PACKET_RREP;

  strcpy(packet.origin, origin);
  strcpy(packet.destination, destination);

  strcpy(packet.lastHop, NODE_ID);

  packet.requestId = requestId;
  packet.hopCount = 0;

  Serial.println();
  Serial.println("========== SENDING RREP ==========");

  Serial.print("ORIGIN: ");
  Serial.println(origin);

  Serial.print("DESTINATION: ");
  Serial.println(destination);

  Serial.print("NEXT HOP: ");
  Serial.println(reverseRoutes[reverseIndex].nextHop);

  Serial.print("MAC: ");
  printMac(reverseRoutes[reverseIndex].nextHopMac);
  Serial.println();

  addPeer(reverseRoutes[reverseIndex].nextHopMac);

  esp_err_t result = esp_now_send(
    reverseRoutes[reverseIndex].nextHopMac,
    (uint8_t *)&packet,
    sizeof(packet)
  );

  if (result != ESP_OK) {
    Serial.print("RREP SEND ERROR: ");
    Serial.println(esp_err_to_name(result));
  }
}

// =====================================
// RREQ PROCESSING
// =====================================

void processRreq(
  RreqPacket packet,
  const uint8_t *senderMac
) {

  Serial.println();

  Serial.print("RREQ RECEIVED | SOURCE: ");
  Serial.print(packet.source);

  Serial.print(" | DEST: ");
  Serial.print(packet.destination);

  Serial.print(" | FROM: ");
  Serial.print(packet.lastHop);

  Serial.print(" | ID: ");
  Serial.println(packet.requestId);

  if (strcmp(packet.source, NODE_ID) == 0) {
    Serial.println("OWN RREQ RECEIVED. IGNORING.");
    return;
  }

  if (isDuplicateRequest(packet.source, packet.requestId)) {
    Serial.println("DUPLICATE RREQ DETECTED. DROPPING.");
    return;
  }

  rememberRequest(packet.source, packet.requestId);

  // Learn how to reach original RREQ sender

  learnReverseRoute(packet, senderMac);

  // Is this node the destination?

  if (strcmp(packet.destination, NODE_ID) == 0) {

    Serial.println();
    Serial.println("*** DESTINATION FOUND ***");

    Serial.print("THIS NODE: ");
    Serial.println(NODE_ID);

    Serial.print("RREQ ORIGIN: ");
    Serial.println(packet.source);

    // Send reply using reverse route

    sendRrep(
      packet.source,
      packet.destination,
      packet.requestId
    );

    return;
  }

  // Forward request if TTL permits

  if (packet.ttl <= 1) {
    Serial.println("RREQ TTL EXPIRED.");
    return;
  }

  packet.ttl--;
  packet.hopCount++;

  strcpy(packet.lastHop, NODE_ID);

  Serial.print("FORWARDING RREQ | DEST: ");
  Serial.print(packet.destination);

  Serial.print(" | TTL: ");
  Serial.print(packet.ttl);

  Serial.print(" | HOPS: ");
  Serial.println(packet.hopCount);

  esp_now_send(
    BROADCAST_MAC,
    (uint8_t *)&packet,
    sizeof(packet)
  );
}

// =====================================
// RREP PROCESSING
// =====================================

void processRrep(
  RrepPacket packet,
  const uint8_t *senderMac
) {

  Serial.println();

  Serial.println("========== RREP RECEIVED ==========");

  Serial.print("ORIGIN: ");
  Serial.println(packet.origin);

  Serial.print("DESTINATION: ");
  Serial.println(packet.destination);

  Serial.print("FROM: ");
  Serial.println(packet.lastHop);

  Serial.print("REQUEST ID: ");
  Serial.println(packet.requestId);

  // Learn route towards the destination

  learnForwardRoute(packet, senderMac);

  // Has the reply reached the original requester?

  if (strcmp(packet.origin, NODE_ID) == 0) {

    Serial.println();
    Serial.println("*** ROUTE DISCOVERY SUCCESSFUL ***");

    Serial.print("ROUTE TO: ");
    Serial.println(packet.destination);

    Serial.println("FORWARD ROUTE IS READY.");

    return;
  }

  // Find the reverse route to original requester

  int reverseIndex = findReverseRoute(packet.origin);

  if (reverseIndex == -1) {

    Serial.println("ERROR: REVERSE ROUTE NOT FOUND.");
    return;
  }

  packet.hopCount++;

  strcpy(packet.lastHop, NODE_ID);

  Serial.print("FORWARDING RREP TO: ");
  Serial.println(reverseRoutes[reverseIndex].nextHop);

  addPeer(reverseRoutes[reverseIndex].nextHopMac);

  esp_err_t result = esp_now_send(
    reverseRoutes[reverseIndex].nextHopMac,
    (uint8_t *)&packet,
    sizeof(packet)
  );

  if (result != ESP_OK) {

    Serial.print("RREP FORWARD ERROR: ");
    Serial.println(esp_err_to_name(result));
  }
}

// =====================================
// DISPLAY TABLES
// =====================================

void displayRoutes() {

  Serial.println();
  Serial.println("========== FORWARD ROUTING TABLE ==========");

  for (int i = 0; i < MAX_ROUTES; i++) {

    if (routes[i].valid) {

      Serial.print("DEST: ");
      Serial.print(routes[i].destination);

      Serial.print(" NEXT HOP: ");
      Serial.print(routes[i].nextHop);

      Serial.print(" HOPS: ");
      Serial.print(routes[i].hopCount);

      Serial.print(" MAC: ");
      printMac(routes[i].nextHopMac);

      Serial.println();
    }
  }

  Serial.println("===========================================");
}

void displayReverseRoutes() {

  Serial.println();
  Serial.println("========== REVERSE ROUTE TABLE ==========");

  for (int i = 0; i < MAX_REVERSE_ROUTES; i++) {

    if (reverseRoutes[i].valid) {

      Serial.print("SOURCE: ");
      Serial.print(reverseRoutes[i].source);

      Serial.print(" NEXT HOP: ");
      Serial.print(reverseRoutes[i].nextHop);

      Serial.print(" HOPS: ");
      Serial.print(reverseRoutes[i].hopCount);

      Serial.print(" MAC: ");
      printMac(reverseRoutes[i].nextHopMac);

      Serial.println();
    }
  }

  Serial.println("=========================================");
}

// =====================================
// START ROUTE DISCOVERY
// =====================================

void startDiscovery(const char *destination) {

  if (strcmp(destination, NODE_ID) == 0) {

    Serial.println("CANNOT DISCOVER YOUR OWN NODE.");
    return;
  }

  RreqPacket packet = {};

  packet.packetType = PACKET_RREQ;

  strcpy(packet.source, NODE_ID);
  strcpy(packet.destination, destination);
  strcpy(packet.lastHop, NODE_ID);

  packet.requestId = ++requestCounter;
  packet.hopCount = 0;
  packet.ttl = REQUEST_TTL;

  rememberRequest(NODE_ID, packet.requestId);

  Serial.println();
  Serial.println("========== STARTING RREQ ==========");

  Serial.print("SOURCE: ");
  Serial.println(NODE_ID);

  Serial.print("DESTINATION: ");
  Serial.println(destination);

  Serial.print("REQUEST ID: ");
  Serial.println(packet.requestId);

  esp_err_t result = esp_now_send(
    BROADCAST_MAC,
    (uint8_t *)&packet,
    sizeof(packet)
  );

  if (result != ESP_OK) {

    Serial.print("RREQ SEND ERROR: ");
    Serial.println(esp_err_to_name(result));
  }
}

// =====================================
// ESP-NOW RECEIVE CALLBACK
// =====================================

void onDataReceive(
  const esp_now_recv_info_t *info,
  const uint8_t *data,
  int len
) {

  if (len < 1) return;

  if (len > sizeof(((RxItem *)0)->data)) return;

  RxItem item = {};

  memcpy(item.data, data, len);

  item.length = len;

  memcpy(item.mac, info->src_addr, 6);

  xQueueSend(rxQueue, &item, 0);
}

// =====================================
// PROCESS RECEIVED PACKETS
// =====================================

void processReceivedPackets() {

  RxItem item;

  while (xQueueReceive(rxQueue, &item, 0) == pdTRUE) {

    if (item.length < 1) continue;

    uint8_t packetType = item.data[0];

    if (packetType == PACKET_HELLO &&
        item.length == sizeof(HelloPacket)) {

      HelloPacket packet;
      memcpy(&packet, item.data, sizeof(packet));

      processHello(packet, item.mac);
    }

    else if (packetType == PACKET_RREQ &&
             item.length == sizeof(RreqPacket)) {

      RreqPacket packet;
      memcpy(&packet, item.data, sizeof(packet));

      processRreq(packet, item.mac);
    }

    else if (packetType == PACKET_RREP &&
             item.length == sizeof(RrepPacket)) {

      RrepPacket packet;
      memcpy(&packet, item.data, sizeof(packet));

      processRrep(packet, item.mac);
    }
  }
}

// =====================================
// SERIAL COMMANDS
// =====================================

void processSerial() {

  if (!Serial.available()) return;

  String command = Serial.readStringUntil('\n');

  command.trim();

  if (command.startsWith("DISCOVER ")) {

    String destination = command.substring(9);

    destination.trim();

    if (destination.length() > 0 &&
        destination.length() < 10) {

      startDiscovery(destination.c_str());
    }
  }

  else if (command == "ROUTES") {

    displayRoutes();
  }

  else if (command == "REVERSE") {

    displayReverseRoutes();
  }

  else if (command == "NEIGHBORS") {

    Serial.println("========== NEIGHBORS ==========");

    for (int i = 0; i < MAX_NEIGHBORS; i++) {

      if (neighbors[i].active) {

        Serial.print(neighbors[i].nodeId);
        Serial.print(" ACTIVE MAC: ");

        printMac(neighbors[i].mac);
        Serial.println();
      }
    }
  }

  else {

    Serial.println("UNKNOWN COMMAND.");
  }
}

// =====================================
// SETUP
// =====================================

void setup() {

  Serial.begin(115200);

  delay(1000);

  Serial.println();
  Serial.println("==================================");
  Serial.print("STARTING NODE: ");
  Serial.println(NODE_ID);
  Serial.println("PHASE 5.3 - RREP");
  Serial.println("==================================");

  memset(neighbors, 0, sizeof(neighbors));
  memset(routes, 0, sizeof(routes));
  memset(reverseRoutes, 0, sizeof(reverseRoutes));
  memset(seenRequests, 0, sizeof(seenRequests));

  rxQueue = xQueueCreate(20, sizeof(RxItem));

  if (rxQueue == NULL) {

    Serial.println("ERROR: QUEUE CREATION FAILED.");
    while (true) delay(1000);
  }

  WiFi.mode(WIFI_STA);

  WiFi.disconnect();

  esp_wifi_set_channel(
    WIFI_CHANNEL,
    WIFI_SECOND_CHAN_NONE
  );

  if (esp_now_init() != ESP_OK) {

    Serial.println("ESP-NOW INIT FAILED.");
    while (true) delay(1000);
  }

  esp_now_register_recv_cb(onDataReceive);

  addPeer(BROADCAST_MAC);

  Serial.println("ESP-NOW INITIALIZED.");
  Serial.println("HELLO DISCOVERY STARTED.");

  sendHello();
  lastHello = millis();

  Serial.println();
  Serial.println("COMMANDS:");
  Serial.println("DISCOVER NODE_02");
  Serial.println("DISCOVER NODE_03");
  Serial.println("ROUTES");
  Serial.println("REVERSE");
  Serial.println("NEIGHBORS");
}

// =====================================
// MAIN LOOP
// =====================================

void loop() {

  if (millis() - lastHello >= HELLO_INTERVAL) {

    sendHello();
    lastHello = millis();
  }

  checkNeighborTimeouts();

  processReceivedPackets();

  processSerial();

  delay(5);
}
