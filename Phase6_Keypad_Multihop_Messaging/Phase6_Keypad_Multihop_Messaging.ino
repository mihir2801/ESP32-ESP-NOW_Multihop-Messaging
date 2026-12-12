
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>
#include <Keypad.h>

// =====================================
// CHANGE THIS FOR EACH ESP32
// =====================================

#define NODE_ID "NODE_01"

// NODE_01: "NODE_01"
// NODE_02: "NODE_02"
// NODE_03: "NODE_03"

// =====================================
// CONFIGURATION
// =====================================

#define WIFI_CHANNEL 1

#define HELLO_INTERVAL 2000
#define NEIGHBOR_TIMEOUT 6000

#define REQUEST_TTL 5
#define DATA_TTL 5

#define ACK_TIMEOUT 1500
#define MAX_RETRIES 3

#define MAX_NEIGHBORS 5
#define MAX_ROUTES 10
#define MAX_REVERSE_ROUTES 10
#define MAX_SEEN 20

#define PACKET_DATA  1
#define PACKET_ACK   2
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

struct DataPacket {
  uint8_t packetType;
  char source[10];
  char destination[10];
  char lastHop[10];
  uint32_t messageID;
  uint8_t hopCount;
  uint8_t ttl;
  char payload[120];
};

struct AckPacket {
  uint8_t packetType;
  char origin[10];
  char destination[10];
  char lastHop[10];
  uint32_t messageID;
  uint8_t hopCount;
  uint8_t ttl;
};

#pragma pack(pop)

// =====================================
// RECEIVE QUEUE
// =====================================

struct RxItem {
  uint8_t data[sizeof(DataPacket)];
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

struct SeenEntry {
  char source[10];
  uint32_t id;
  unsigned long timestamp;
  bool valid;
};

struct PendingMessage {
  bool active;
  char destination[10];
  char payload[120];
  uint32_t messageID;
  uint8_t retries;
  unsigned long sentAt;
};

Neighbor neighbors[MAX_NEIGHBORS];
RouteEntry routes[MAX_ROUTES];
ReverseRouteEntry reverseRoutes[MAX_REVERSE_ROUTES];

SeenEntry seenRequests[MAX_SEEN];
SeenEntry seenMessages[MAX_SEEN];

PendingMessage pending = {};

uint32_t helloSequence = 0;
uint32_t requestCounter = 0;
uint32_t messageCounter = 0;

unsigned long lastHello = 0;

// =====================================
// PHASE 6 - KEYPAD CONFIGURATION
// =====================================

// Same wiring on NODE_01 and NODE_03.
// NODE_02 has no keypad connected.
const byte KEYPAD_ROWS = 4;
const byte KEYPAD_COLS = 4;

char keypadMap[KEYPAD_ROWS][KEYPAD_COLS] = {
  {'1', '2', '3', 'A'},
  {'4', '5', '6', 'B'},
  {'7', '8', '9', 'C'},
  {'*', '0', '#', 'D'}
};

byte rowPins[KEYPAD_ROWS] = {13, 12, 14, 27};
byte colPins[KEYPAD_COLS] = {26, 25, 33, 32};

Keypad messageKeypad = Keypad(
  makeKeymap(keypadMap),
  rowPins,
  colPins,
  KEYPAD_ROWS,
  KEYPAD_COLS
);

bool keypadEnabled = false;
char keypadDestination[10] = "";
char messageDraft[120] = "";
uint8_t draftLength = 0;

char pendingDigit = 0;
uint8_t pendingCharacterIndex = 0;
unsigned long lastMultiTapTime = 0;
const unsigned long MULTITAP_TIMEOUT = 750;


// =====================================
// PEER MANAGEMENT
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

  Serial.print("PEER ADD ERROR: ");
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

int findNeighbor(const char *id) {

  for (int i = 0; i < MAX_NEIGHBORS; i++) {

    if (neighbors[i].active &&
        strcmp(neighbors[i].nodeId, id) == 0) {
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
// ROUTE TABLE UPDATES
// =====================================

void updateForwardRoute(
  const char *destination,
  const char *nextHop,
  const uint8_t *mac,
  uint8_t hops
) {

  int index = findRoute(destination);

  if (index == -1) {

    for (int i = 0; i < MAX_ROUTES; i++) {

      if (!routes[i].valid) {
        index = i;
        break;
      }
    }
  }

  if (index == -1) {
    Serial.println("ROUTE TABLE FULL.");
    return;
  }

  strcpy(routes[index].destination, destination);
  strcpy(routes[index].nextHop, nextHop);

  memcpy(routes[index].nextHopMac, mac, 6);

  routes[index].hopCount = hops;
  routes[index].valid = true;
}

void updateReverseRoute(
  const char *source,
  const char *nextHop,
  const uint8_t *mac,
  uint8_t hops
) {

  int index = findReverseRoute(source);

  if (index == -1) {

    for (int i = 0; i < MAX_REVERSE_ROUTES; i++) {

      if (!reverseRoutes[i].valid) {
        index = i;
        break;
      }
    }
  }

  if (index == -1) {
    Serial.println("REVERSE TABLE FULL.");
    return;
  }

  strcpy(reverseRoutes[index].source, source);
  strcpy(reverseRoutes[index].nextHop, nextHop);

  memcpy(reverseRoutes[index].nextHopMac, mac, 6);

  reverseRoutes[index].hopCount = hops;
  reverseRoutes[index].valid = true;
}

// =====================================
// HELLO / NEIGHBOR DISCOVERY
// =====================================

void processHello(
  const HelloPacket &packet,
  const uint8_t *mac
) {

  if (strcmp(packet.nodeId, NODE_ID) == 0) return;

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

  bool newNeighbor = !neighbors[index].active;

  strcpy(neighbors[index].nodeId, packet.nodeId);
  memcpy(neighbors[index].mac, mac, 6);

  neighbors[index].lastSeen = millis();
  neighbors[index].active = true;

  addPeer(mac);

  updateForwardRoute(
    packet.nodeId,
    packet.nodeId,
    mac,
    1
  );

  if (newNeighbor) {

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

      int routeIndex = findRoute(neighbors[i].nodeId);

      if (routeIndex != -1) {
        routes[routeIndex].valid = false;
      }
    }
  }
}

// =====================================
// DUPLICATE DETECTION
// =====================================

bool isDuplicate(
  SeenEntry *table,
  const char *source,
  uint32_t id
) {

  for (int i = 0; i < MAX_SEEN; i++) {

    if (table[i].valid &&
        millis() - table[i].timestamp > 20000) {

      table[i].valid = false;
    }

    if (table[i].valid &&
        strcmp(table[i].source, source) == 0 &&
        table[i].id == id) {

      return true;
    }
  }

  return false;
}

void rememberPacket(
  SeenEntry *table,
  const char *source,
  uint32_t id
) {

  int index = -1;

  for (int i = 0; i < MAX_SEEN; i++) {

    if (!table[i].valid) {
      index = i;
      break;
    }
  }

  if (index == -1) index = 0;

  strcpy(table[index].source, source);

  table[index].id = id;
  table[index].timestamp = millis();
  table[index].valid = true;
}

// =====================================
// RREQ PROCESSING
// =====================================

void processRreq(
  RreqPacket packet,
  const uint8_t *senderMac
) {

  Serial.println();

  Serial.print("RREQ RECEIVED: ");
  Serial.print(packet.source);

  Serial.print(" -> ");
  Serial.println(packet.destination);

  if (strcmp(packet.source, NODE_ID) == 0) {
    Serial.println("OWN RREQ. IGNORING.");
    return;
  }

  if (isDuplicate(
        seenRequests,
        packet.source,
        packet.requestId)) {

    Serial.println("DUPLICATE RREQ. DROPPING.");
    return;
  }

  rememberPacket(
    seenRequests,
    packet.source,
    packet.requestId
  );

  updateReverseRoute(
    packet.source,
    packet.lastHop,
    senderMac,
    packet.hopCount + 1
  );

  Serial.print("REVERSE ROUTE LEARNED VIA: ");
  Serial.println(packet.lastHop);

  if (strcmp(packet.destination, NODE_ID) == 0) {

    Serial.println("*** DESTINATION FOUND ***");

    int index = findReverseRoute(packet.source);

    if (index == -1) return;

    RrepPacket reply = {};

    reply.packetType = PACKET_RREP;

    strcpy(reply.origin, packet.source);
    strcpy(reply.destination, packet.destination);
    strcpy(reply.lastHop, NODE_ID);

    reply.requestId = packet.requestId;
    reply.hopCount = 0;

    addPeer(reverseRoutes[index].nextHopMac);

    Serial.print("SENDING RREP TO: ");
    Serial.println(reverseRoutes[index].nextHop);

    esp_now_send(
      reverseRoutes[index].nextHopMac,
      (uint8_t *)&reply,
      sizeof(reply)
    );

    return;
  }

  if (packet.ttl <= 1) {
    Serial.println("RREQ TTL EXPIRED.");
    return;
  }

  packet.ttl--;
  packet.hopCount++;

  strcpy(packet.lastHop, NODE_ID);

  Serial.println("FORWARDING RREQ.");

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

  Serial.println("RREP RECEIVED.");

  Serial.print("ORIGIN: ");
  Serial.println(packet.origin);

  Serial.print("DESTINATION: ");
  Serial.println(packet.destination);

  updateForwardRoute(
    packet.destination,
    packet.lastHop,
    senderMac,
    packet.hopCount + 1
  );

  Serial.print("FORWARD ROUTE LEARNED TO: ");
  Serial.println(packet.destination);

  if (strcmp(packet.origin, NODE_ID) == 0) {

    Serial.println("*** ROUTE DISCOVERY SUCCESSFUL ***");

    return;
  }

  int index = findReverseRoute(packet.origin);

  if (index == -1) {

    Serial.println("NO REVERSE ROUTE FOR RREP.");
    return;
  }

  packet.hopCount++;

  strcpy(packet.lastHop, NODE_ID);

  addPeer(reverseRoutes[index].nextHopMac);

  Serial.print("FORWARDING RREP TO: ");
  Serial.println(reverseRoutes[index].nextHop);

  esp_now_send(
    reverseRoutes[index].nextHopMac,
    (uint8_t *)&packet,
    sizeof(packet)
  );
}

// =====================================
// START ROUTE DISCOVERY
// =====================================

void startDiscovery(const char *destination) {

  if (strcmp(destination, NODE_ID) == 0) {
    Serial.println("CANNOT DISCOVER YOURSELF.");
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

  rememberPacket(
    seenRequests,
    NODE_ID,
    packet.requestId
  );

  Serial.println();
  Serial.println("STARTING RREQ.");

  Serial.print("DESTINATION: ");
  Serial.println(destination);

  esp_now_send(
    BROADCAST_MAC,
    (uint8_t *)&packet,
    sizeof(packet)
  );
}

// =====================================
// DATA TRANSMISSION
// =====================================

void transmitPendingData() {

  if (!pending.active) return;

  int index = findRoute(pending.destination);

  if (index == -1) {

    Serial.println("NO ROUTE FOR TRANSMISSION.");

    pending.active = false;
    return;
  }

  DataPacket packet = {};

  packet.packetType = PACKET_DATA;

  strcpy(packet.source, NODE_ID);
  strcpy(packet.destination, pending.destination);
  strcpy(packet.lastHop, NODE_ID);

  packet.messageID = pending.messageID;

  packet.hopCount = 1;
  packet.ttl = DATA_TTL;

  strncpy(
    packet.payload,
    pending.payload,
    sizeof(packet.payload) - 1
  );

  addPeer(routes[index].nextHopMac);

  Serial.println();
  Serial.println("========== SENDING DATA ==========");

  Serial.print("SOURCE: ");
  Serial.println(NODE_ID);

  Serial.print("DESTINATION: ");
  Serial.println(pending.destination);

  Serial.print("NEXT HOP: ");
  Serial.println(routes[index].nextHop);

  Serial.print("MESSAGE ID: ");
  Serial.println(packet.messageID);

  Serial.print("ATTEMPT: ");
  Serial.println(pending.retries + 1);

  Serial.print("MESSAGE: ");
  Serial.println(packet.payload);

  pending.sentAt = millis();

  esp_err_t result = esp_now_send(
    routes[index].nextHopMac,
    (uint8_t *)&packet,
    sizeof(packet)
  );

  if (result != ESP_OK) {

    Serial.print("DATA SEND ERROR: ");
    Serial.println(esp_err_to_name(result));
  }
}

void sendData(
  const char *destination,
  const char *message
) {

  if (strcmp(destination, NODE_ID) == 0) {
    Serial.println("CANNOT SEND TO YOURSELF.");
    return;
  }

  if (pending.active) {
    Serial.println("PREVIOUS MESSAGE STILL WAITING FOR ACK.");
    return;
  }

  if (findRoute(destination) == -1) {

    Serial.println("NO ROUTE FOUND.");
    Serial.println("Run DISCOVER first.");

    return;
  }

  pending.active = true;

  strcpy(pending.destination, destination);

  strncpy(
    pending.payload,
    message,
    sizeof(pending.payload) - 1
  );

  pending.messageID = ++messageCounter;
  pending.retries = 0;

  rememberPacket(
    seenMessages,
    NODE_ID,
    pending.messageID
  );

  transmitPendingData();
}

// =====================================
// ACK GENERATION
// =====================================

void sendAck(const DataPacket &data) {

  int index = findReverseRoute(data.source);

  if (index == -1) {

    Serial.println("NO REVERSE ROUTE FOR ACK.");
    return;
  }

  AckPacket ack = {};

  ack.packetType = PACKET_ACK;

  strcpy(ack.origin, data.source);
  strcpy(ack.destination, data.destination);
  strcpy(ack.lastHop, NODE_ID);

  ack.messageID = data.messageID;

  ack.hopCount = 1;
  ack.ttl = DATA_TTL;

  addPeer(reverseRoutes[index].nextHopMac);

  Serial.println("SENDING ACK.");

  Serial.print("ACK TO: ");
  Serial.println(reverseRoutes[index].nextHop);

  esp_err_t result = esp_now_send(
    reverseRoutes[index].nextHopMac,
    (uint8_t *)&ack,
    sizeof(ack)
  );

  if (result != ESP_OK) {

    Serial.print("ACK SEND ERROR: ");
    Serial.println(esp_err_to_name(result));
  }
}

// =====================================
// ACK PROCESSING
// =====================================

void processAck(
  AckPacket packet,
  const uint8_t *senderMac
) {

  Serial.println();

  Serial.println("========== ACK RECEIVED ==========");

  Serial.print("ORIGIN: ");
  Serial.println(packet.origin);

  Serial.print("DESTINATION: ");
  Serial.println(packet.destination);

  Serial.print("MESSAGE ID: ");
  Serial.println(packet.messageID);

  // Original sender received ACK

  if (strcmp(packet.origin, NODE_ID) == 0) {

    if (pending.active &&
        pending.messageID == packet.messageID &&
        strcmp(pending.destination, packet.destination) == 0) {

      pending.active = false;

      Serial.println();
      Serial.println("==================================");
      Serial.println(" MESSAGE DELIVERED SUCCESSFULLY ");
      Serial.println(" ACK CONFIRMED BY DESTINATION ");
      Serial.println("==================================");
    }
    else {

      Serial.println("ACK DOES NOT MATCH PENDING MESSAGE.");
    }

    return;
  }

  // Intermediate node forwards ACK

  if (packet.ttl <= 1) {

    Serial.println("ACK TTL EXPIRED.");
    return;
  }

  int index = findReverseRoute(packet.origin);

  if (index == -1) {

    Serial.println("NO REVERSE ROUTE TO ACK ORIGIN.");
    return;
  }

  packet.ttl--;
  packet.hopCount++;

  strcpy(packet.lastHop, NODE_ID);

  addPeer(reverseRoutes[index].nextHopMac);

  Serial.print("FORWARDING ACK TO: ");
  Serial.println(reverseRoutes[index].nextHop);

  esp_err_t result = esp_now_send(
    reverseRoutes[index].nextHopMac,
    (uint8_t *)&packet,
    sizeof(packet)
  );

  if (result != ESP_OK) {

    Serial.print("ACK FORWARD ERROR: ");
    Serial.println(esp_err_to_name(result));
  }
}

// =====================================
// DATA RECEIVING AND FORWARDING
// =====================================

void processData(
  DataPacket packet,
  const uint8_t *senderMac
) {

  Serial.println();

  Serial.println("========== DATA RECEIVED ==========");

  Serial.print("SOURCE: ");
  Serial.println(packet.source);

  Serial.print("DESTINATION: ");
  Serial.println(packet.destination);

  Serial.print("FROM: ");
  Serial.println(packet.lastHop);

  Serial.print("MESSAGE ID: ");
  Serial.println(packet.messageID);

  bool duplicate = isDuplicate(
    seenMessages,
    packet.source,
    packet.messageID
  );

  if (duplicate) {

    Serial.println("DUPLICATE DATA DETECTED.");

    // Destination must resend ACK
    // without delivering the message again.

    if (strcmp(packet.destination, NODE_ID) == 0) {

      Serial.println("MESSAGE ALREADY DELIVERED.");
      Serial.println("RESENDING ACK.");

      sendAck(packet);

      return;
    }

    // Intermediate nodes forward retries again.
  }
  else {

    rememberPacket(
      seenMessages,
      packet.source,
      packet.messageID
    );
  }

  // Destination reached?

  if (strcmp(packet.destination, NODE_ID) == 0) {

    if (!duplicate) {

      Serial.println();
      Serial.println("******** MESSAGE DELIVERED ********");

      Serial.print("FROM: ");
      Serial.println(packet.source);

      Serial.print("MESSAGE: ");
      Serial.println(packet.payload);

      Serial.print("HOPS: ");
      Serial.println(packet.hopCount);

      Serial.println("***********************************");
    }

    sendAck(packet);

    return;
  }

  // Intermediate node

  if (packet.ttl <= 1) {

    Serial.println("DATA TTL EXPIRED.");
    return;
  }

  int index = findRoute(packet.destination);

  if (index == -1) {

    Serial.println("NO ROUTE TO DESTINATION.");
    return;
  }

  packet.ttl--;

  packet.hopCount++;

  strcpy(packet.lastHop, NODE_ID);

  addPeer(routes[index].nextHopMac);

  Serial.print("FORWARDING DATA TO: ");
  Serial.println(routes[index].nextHop);

  esp_err_t result = esp_now_send(
    routes[index].nextHopMac,
    (uint8_t *)&packet,
    sizeof(packet)
  );

  if (result != ESP_OK) {

    Serial.print("DATA FORWARD ERROR: ");
    Serial.println(esp_err_to_name(result));
  }
}

// =====================================
// ACK TIMEOUT AND RETRIES
// =====================================

void checkAckTimeout() {

  if (!pending.active) return;

  if (millis() - pending.sentAt < ACK_TIMEOUT) {
    return;
  }

  if (pending.retries < MAX_RETRIES) {

    pending.retries++;

    Serial.println();
    Serial.println("ACK TIMEOUT.");
    Serial.println("RETRANSMITTING MESSAGE.");

    transmitPendingData();
  }
  else {

    Serial.println();
    Serial.println("==================================");
    Serial.println(" MESSAGE DELIVERY FAILED ");
    Serial.println(" MAXIMUM RETRIES EXCEEDED ");
    Serial.println("==================================");

    pending.active = false;
  }
}

// =====================================
// DISPLAY ROUTING TABLES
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
      Serial.println(reverseRoutes[i].hopCount);
    }
  }

  Serial.println("=========================================");
}


// =====================================
// PHASE 6 - KEYPAD MESSAGE COMPOSITION
// =====================================

const char *multiTapCharacters(char digit) {
  switch (digit) {
    case '1': return ".,!?1";
    case '2': return "ABC2";
    case '3': return "DEF3";
    case '4': return "GHI4";
    case '5': return "JKL5";
    case '6': return "MNO6";
    case '7': return "PQRS7";
    case '8': return "TUV8";
    case '9': return "WXYZ9";
    default:  return "";
  }
}

void commitPendingCharacter() {
  if (pendingDigit == 0) return;

  const char *characters = multiTapCharacters(pendingDigit);
  uint8_t count = strlen(characters);

  if (count > 0 && draftLength < sizeof(messageDraft) - 1) {
    messageDraft[draftLength++] =
      characters[pendingCharacterIndex % count];
    messageDraft[draftLength] = '\0';
  }

  pendingDigit = 0;
  pendingCharacterIndex = 0;
}

void printMessageDraft() {
  Serial.print("MESSAGE DRAFT: ");
  Serial.println(messageDraft);
}

void appendSpace() {
  commitPendingCharacter();

  if (draftLength < sizeof(messageDraft) - 1) {
    messageDraft[draftLength++] = ' ';
    messageDraft[draftLength] = '\0';
  }

  printMessageDraft();
}

void eraseDraftCharacter() {
  // If a multi-tap character is still pending, cancel it first.
  if (pendingDigit != 0) {
    pendingDigit = 0;
    pendingCharacterIndex = 0;
    Serial.println("PENDING CHARACTER CANCELLED.");
    return;
  }

  if (draftLength > 0) {
    messageDraft[--draftLength] = '\0';
  }

  printMessageDraft();
}

void handleMultiTapDigit(char key) {
  unsigned long now = millis();

  if (pendingDigit == key &&
      now - lastMultiTapTime <= MULTITAP_TIMEOUT) {

    const char *characters = multiTapCharacters(key);
    uint8_t count = strlen(characters);

    if (count > 0) {
      pendingCharacterIndex = (pendingCharacterIndex + 1) % count;
    }
  }
  else {
    commitPendingCharacter();
    pendingDigit = key;
    pendingCharacterIndex = 0;
  }

  lastMultiTapTime = now;

  const char *characters = multiTapCharacters(key);
  if (characters[0] != '\0') {
    Serial.print("CURRENT CHARACTER: ");
    Serial.println(characters[pendingCharacterIndex]);
  }

  printMessageDraft();
}

void selectKeypadDestination(char key) {
  commitPendingCharacter();

  const char *destination = "";

  if (key == 'A') destination = "NODE_01";
  else if (key == 'B') destination = "NODE_02";
  else if (key == 'C') destination = "NODE_03";

  if (strcmp(destination, NODE_ID) == 0) {
    Serial.println("CANNOT SELECT THIS NODE AS DESTINATION.");
    return;
  }

  strncpy(
    keypadDestination,
    destination,
    sizeof(keypadDestination) - 1
  );
  keypadDestination[sizeof(keypadDestination) - 1] = '\0';

  Serial.println();
  Serial.print("KEYPAD DESTINATION SELECTED: ");
  Serial.println(keypadDestination);

  // Start route discovery immediately after destination selection.
  startDiscovery(keypadDestination);
}

void sendKeypadDraft() {
  commitPendingCharacter();

  if (keypadDestination[0] == '\0') {
    Serial.println("SELECT DESTINATION FIRST: A=NODE_01, B=NODE_02, C=NODE_03.");
    return;
  }

  if (draftLength == 0) {
    Serial.println("MESSAGE IS EMPTY.");
    return;
  }

  if (pending.active) {
    Serial.println("PREVIOUS MESSAGE STILL WAITING FOR ACK.");
    return;
  }

  if (findRoute(keypadDestination) == -1) {
    Serial.println("NO ROUTE TO SELECTED DESTINATION.");
    Serial.println("SELECT THE DESTINATION AGAIN OR USE SERIAL DISCOVER.");
    return;
  }

  Serial.println();
  Serial.println("========== KEYPAD MESSAGE SEND ==========");
  Serial.print("TO: ");
  Serial.println(keypadDestination);
  Serial.print("TEXT: ");
  Serial.println(messageDraft);

  sendData(keypadDestination, messageDraft);

  // Clear the draft after handing it to the existing DATA/ACK system.
  messageDraft[0] = '\0';
  draftLength = 0;
  Serial.println("MESSAGE DRAFT CLEARED.");
}

void processKeypad() {
  if (!keypadEnabled) return;

  // Automatically commit a multi-tap character after the user pauses.
  if (pendingDigit != 0 &&
      millis() - lastMultiTapTime > MULTITAP_TIMEOUT) {
    commitPendingCharacter();
    printMessageDraft();
  }

  char key = messageKeypad.getKey();
  if (key == NO_KEY) return;

  if (key >= '0' && key <= '9') {
    if (key == '0') {
      appendSpace();
    }
    else {
      handleMultiTapDigit(key);
    }
    return;
  }

  if (key == 'A' || key == 'B' || key == 'C') {
    selectKeypadDestination(key);
    return;
  }

  if (key == '*') {
    eraseDraftCharacter();
    return;
  }

  if (key == '#') {
    appendSpace();
    return;
  }

  if (key == 'D') {
    sendKeypadDraft();
    return;
  }
}

void initializeKeypad() {
  // Both NODE_01 and NODE_03 have keypads.
  keypadEnabled =
    (strcmp(NODE_ID, "NODE_01") == 0 ||
     strcmp(NODE_ID, "NODE_03") == 0);

  if (!keypadEnabled) {
    Serial.println("KEYPAD DISABLED ON THIS NODE.");
    return;
  }

  messageKeypad.setDebounceTime(35);
  messageKeypad.setHoldTime(600);

  // Default destinations make first-time use quicker.
  if (strcmp(NODE_ID, "NODE_01") == 0) {
    strcpy(keypadDestination, "NODE_03");
  }
  else {
    strcpy(keypadDestination, "NODE_01");
  }

  Serial.println();
  Serial.println("========== KEYPAD READY ==========");
  Serial.print("DEFAULT DESTINATION: ");
  Serial.println(keypadDestination);
  Serial.println("A = NODE_01, B = NODE_02, C = NODE_03");
  Serial.println("0 = SPACE, 1-9 = MULTI-TAP TEXT");
  Serial.println("* = BACKSPACE, # = SPACE, D = SEND");
  Serial.println("Select destination with A/B/C to start discovery.");
  Serial.println("==================================");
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

  else if (command.startsWith("SEND ")) {

    String content = command.substring(5);

    int separator = content.indexOf(':');

    if (separator == -1) {

      Serial.println("FORMAT: SEND NODE_03:Hello");

      return;
    }

    String destination = content.substring(0, separator);
    String message = content.substring(separator + 1);

    destination.trim();
    message.trim();

    if (destination.length() == 0 ||
        destination.length() >= 10 ||
        message.length() == 0 ||
        message.length() >= 120) {

      Serial.println("INVALID DESTINATION OR MESSAGE LENGTH.");

      return;
    }

    sendData(
      destination.c_str(),
      message.c_str()
    );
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
        Serial.print(" ACTIVE: ");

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
// ESP-NOW RECEIVE CALLBACK
// =====================================

void onDataReceive(
  const esp_now_recv_info_t *info,
  const uint8_t *data,
  int len
) {

  if (len < 1 || len > sizeof(DataPacket)) {
    return;
  }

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

    uint8_t type = item.data[0];

    if (type == PACKET_HELLO &&
        item.length == sizeof(HelloPacket)) {

      HelloPacket packet;

      memcpy(&packet, item.data, sizeof(packet));

      processHello(packet, item.mac);
    }

    else if (type == PACKET_RREQ &&
             item.length == sizeof(RreqPacket)) {

      RreqPacket packet;

      memcpy(&packet, item.data, sizeof(packet));

      processRreq(packet, item.mac);
    }

    else if (type == PACKET_RREP &&
             item.length == sizeof(RrepPacket)) {

      RrepPacket packet;

      memcpy(&packet, item.data, sizeof(packet));

      processRrep(packet, item.mac);
    }

    else if (type == PACKET_DATA &&
             item.length == sizeof(DataPacket)) {

      DataPacket packet;

      memcpy(&packet, item.data, sizeof(packet));

      processData(packet, item.mac);
    }

    else if (type == PACKET_ACK &&
             item.length == sizeof(AckPacket)) {

      AckPacket packet;

      memcpy(&packet, item.data, sizeof(packet));

      processAck(packet, item.mac);
    }
  }
}

// =====================================
// SETUP
// =====================================

void setup() {

  Serial.begin(115200);
  Serial.setTimeout(20);

  delay(1000);

  Serial.println();

  Serial.println("==================================");

  Serial.print("STARTING NODE: ");
  Serial.println(NODE_ID);

  Serial.println("PHASE 5.5 - RELIABLE DATA ROUTING");

  Serial.println("==================================");

  memset(neighbors, 0, sizeof(neighbors));
  memset(routes, 0, sizeof(routes));
  memset(reverseRoutes, 0, sizeof(reverseRoutes));

  memset(seenRequests, 0, sizeof(seenRequests));
  memset(seenMessages, 0, sizeof(seenMessages));

  memset(&pending, 0, sizeof(pending));

  rxQueue = xQueueCreate(20, sizeof(RxItem));

  if (rxQueue == NULL) {

    Serial.println("QUEUE CREATION FAILED.");

    while (true) delay(1000);
  }

  WiFi.mode(WIFI_STA);

  WiFi.disconnect();

  esp_wifi_set_channel(
    WIFI_CHANNEL,
    WIFI_SECOND_CHAN_NONE
  );

  if (esp_now_init() != ESP_OK) {

    Serial.println("ESP-NOW INITIALIZATION FAILED.");

    while (true) delay(1000);
  }

  esp_now_register_recv_cb(onDataReceive);

  addPeer(BROADCAST_MAC);

  Serial.println("ESP-NOW INITIALIZED.");

  Serial.println("HELLO DISCOVERY ACTIVE.");

  Serial.println();

  Serial.println("COMMANDS:");

  Serial.println("DISCOVER NODE_02");
  Serial.println("DISCOVER NODE_03");

  Serial.println("SEND NODE_03:Hello");

  Serial.println("ROUTES");
  Serial.println("REVERSE");
  Serial.println("NEIGHBORS");
  Serial.println("KEYPAD: A/B/C=DESTINATION, 0-9=TEXT, *=BACKSPACE, #=SPACE, D=SEND");

  initializeKeypad();

  sendHello();

  lastHello = millis();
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

  processKeypad();

  checkAckTimeout();

  delay(5);
}
