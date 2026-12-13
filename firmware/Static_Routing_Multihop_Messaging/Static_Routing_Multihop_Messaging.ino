#include <WiFi.h>
#include <esp_now.h>

// =====================================================
// NODE CONFIGURATION
// =====================================================

#define NODE_ID "NODE_02"

#define NODE_01 "NODE_01"
#define NODE_02 "NODE_02"
#define NODE_03 "NODE_03"

// =====================================================
// PEER MAC ADDRESSES
// =====================================================

uint8_t MAC_NODE_01[] = {0x70, 0x4B, 0xCA, 0x8E, 0xFB, 0x08};
uint8_t MAC_NODE_02[] = {0x88, 0x57, 0x21, 0x8B, 0x65, 0x38};
uint8_t MAC_NODE_03[] = {0xC0, 0xCD, 0xD6, 0x8D, 0x73, 0x50};

// =====================================================
// SETTINGS
// =====================================================

#define PACKET_DATA 1
#define PACKET_ACK  2

#define DEFAULT_TTL 5
#define ACK_TIMEOUT 1200
#define MAX_RETRIES 3
#define QUEUE_SIZE 10

// Duplicate cache
#define SEEN_CACHE_SIZE 20

// =====================================================
// PACKET
// =====================================================

typedef struct {
  uint8_t packetType;
  char source[10];
  char destination[10];
  uint32_t messageID;
  uint8_t ttl;
  char payload[170];
} MessagePacket;

// =====================================================
// GLOBALS
// =====================================================

QueueHandle_t packetQueue;

uint32_t messageCounter = 0;

bool waitingForACK = false;
uint32_t pendingMessageID = 0;
unsigned long lastSendTime = 0;
int retryCount = 0;

MessagePacket pendingPacket;

// =====================================================
// DUPLICATE CACHE
// =====================================================

struct SeenMessage {
  char source[10];
  uint32_t messageID;
};

SeenMessage seenCache[SEEN_CACHE_SIZE];
int seenCount = 0;
int seenWriteIndex = 0;

bool alreadySeen(const char *source, uint32_t messageID) {
  for (int i = 0; i < seenCount; i++) {
    if (seenCache[i].messageID == messageID &&
        strcmp(seenCache[i].source, source) == 0) {
      return true;
    }
  }
  return false;
}

void rememberMessage(const char *source, uint32_t messageID) {
  strncpy(seenCache[seenWriteIndex].source, source,
          sizeof(seenCache[seenWriteIndex].source) - 1);
  seenCache[seenWriteIndex].source[
      sizeof(seenCache[seenWriteIndex].source) - 1] = '\0';

  seenCache[seenWriteIndex].messageID = messageID;

  seenWriteIndex = (seenWriteIndex + 1) % SEEN_CACHE_SIZE;

  if (seenCount < SEEN_CACHE_SIZE) {
    seenCount++;
  }
}

// =====================================================
// LOW-LEVEL SEND
// =====================================================

void sendPacket(uint8_t *mac, MessagePacket *packet) {
  esp_err_t result = esp_now_send(
    mac,
    (uint8_t *)packet,
    sizeof(MessagePacket)
  );

  if (result != ESP_OK) {
    Serial.print("ESP-NOW send error: ");
    Serial.println(result);
  }
}

// =====================================================
// RECEIVE CALLBACK
// =====================================================

void OnDataRecv(
  const esp_now_recv_info_t *info,
  const uint8_t *data,
  int len
) {
  if (len != sizeof(MessagePacket)) {
    return;
  }

  MessagePacket packet;
  memcpy(&packet, data, sizeof(packet));

  xQueueSend(packetQueue, &packet, 0);
}

// =====================================================
// SEND CALLBACK
// =====================================================

void OnDataSent(
  const wifi_tx_info_t *info,
  esp_now_send_status_t status
) {
  // Keep callback lightweight.
}

// =====================================================
// PEER SETUP
// =====================================================

void addPeer(uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) {
    return;
  }

  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, mac, 6);
  peerInfo.channel = 0;
  peerInfo.encrypt = false;

  esp_err_t result = esp_now_add_peer(&peerInfo);

  if (result != ESP_OK) {
    Serial.print("Peer add failed: ");
    Serial.println(result);
  }
}

// =====================================================
// NEXT-HOP ROUTING
//
// Topology:
// NODE_01 <-> NODE_02 <-> NODE_03
//
// NODE_01 -> NODE_03 : via NODE_02
// NODE_03 -> NODE_01 : via NODE_02
// =====================================================

bool routePacket(MessagePacket *packet) {

  if (packet->ttl == 0) {
    Serial.println("TTL expired - packet dropped.");
    return false;
  }

  // ACK and DATA use the same destination-based routing.
  if (strcmp(packet->destination, NODE_ID) == 0) {
    return false; // Already at destination.
  }

  packet->ttl--;

  if (strcmp(NODE_ID, NODE_01) == 0) {

    // NODE_01 reaches NODE_02 directly.
    // NODE_03 is intentionally reached through NODE_02.
    if (strcmp(packet->destination, NODE_02) == 0 ||
        strcmp(packet->destination, NODE_03) == 0) {

      sendPacket(MAC_NODE_02, packet);

      Serial.print("FORWARD: NODE_01 -> NODE_02");
      if (strcmp(packet->destination, NODE_03) == 0) {
        Serial.println(" -> NODE_03");
      } else {
        Serial.println();
      }
      return true;
    }
  }

  if (strcmp(NODE_ID, NODE_02) == 0) {

    if (strcmp(packet->destination, NODE_01) == 0) {
      sendPacket(MAC_NODE_01, packet);
      Serial.println("FORWARD: NODE_02 -> NODE_01");
      return true;
    }

    if (strcmp(packet->destination, NODE_03) == 0) {
      sendPacket(MAC_NODE_03, packet);
      Serial.println("FORWARD: NODE_02 -> NODE_03");
      return true;
    }
  }

  if (strcmp(NODE_ID, NODE_03) == 0) {

    // NODE_03 reaches NODE_02 directly.
    // NODE_01 is reached through NODE_02.
    if (strcmp(packet->destination, NODE_02) == 0 ||
        strcmp(packet->destination, NODE_01) == 0) {

      sendPacket(MAC_NODE_02, packet);

      Serial.print("FORWARD: NODE_03 -> NODE_02");
      if (strcmp(packet->destination, NODE_01) == 0) {
        Serial.println(" -> NODE_01");
      } else {
        Serial.println();
      }
      return true;
    }
  }

  Serial.print("NO ROUTE TO ");
  Serial.println(packet->destination);
  return false;
}

// =====================================================
// CREATE ACK
// =====================================================

void sendAckFor(MessagePacket *dataPacket) {

  MessagePacket ack;
  memset(&ack, 0, sizeof(ack));

  ack.packetType = PACKET_ACK;

  strncpy(
    ack.source,
    NODE_ID,
    sizeof(ack.source) - 1
  );

  strncpy(
    ack.destination,
    dataPacket->source,
    sizeof(ack.destination) - 1
  );

  ack.messageID = dataPacket->messageID;
  ack.ttl = DEFAULT_TTL;

  strcpy(ack.payload, "ACK");

  Serial.print("ACK -> ");
  Serial.print(ack.destination);
  Serial.print(" | ID ");
  Serial.println(ack.messageID);

  // If original sender is this node, no wireless ACK is needed.
  if (strcmp(ack.destination, NODE_ID) == 0) {
    return;
  }

  routePacket(&ack);
}

// =====================================================
// CREATE NEW MESSAGE
// =====================================================

void createMessage(String text, String destination) {

  if (waitingForACK) {
    Serial.println("Previous message still waiting for ACK.");
    return;
  }

  if (destination == NODE_ID) {
    Serial.println("Cannot send a message to itself.");
    return;
  }

  MessagePacket packet;
  memset(&packet, 0, sizeof(packet));

  packet.packetType = PACKET_DATA;

  strncpy(
    packet.source,
    NODE_ID,
    sizeof(packet.source) - 1
  );

  strncpy(
    packet.destination,
    destination.c_str(),
    sizeof(packet.destination) - 1
  );

  messageCounter++;
  packet.messageID = messageCounter;
  packet.ttl = DEFAULT_TTL;

  text.toCharArray(packet.payload, sizeof(packet.payload));

  // Remember our own message so a returned copy is treated as duplicate.
  rememberMessage(packet.source, packet.messageID);

  pendingPacket = packet;
  pendingMessageID = packet.messageID;
  waitingForACK = true;
  retryCount = 0;
  lastSendTime = millis();

  Serial.println();
  Serial.println("================================");
  Serial.println("        NEW MESSAGE");
  Serial.println("================================");
  Serial.print("Source      : ");
  Serial.println(packet.source);
  Serial.print("Destination : ");
  Serial.println(packet.destination);
  Serial.print("Message ID  : ");
  Serial.println(packet.messageID);
  Serial.print("TTL         : ");
  Serial.println(packet.ttl);
  Serial.print("Message     : ");
  Serial.println(packet.payload);
  Serial.println("================================");

  if (!routePacket(&packet)) {
    waitingForACK = false;
    Serial.println("NO ROUTE - DELIVERY FAILED");
  }
}

// =====================================================
// PROCESS INCOMING PACKET
// =====================================================

void processPacket(MessagePacket *packet) {

  // ---------------------------------------------------
  // ACK
  // ---------------------------------------------------

  if (packet->packetType == PACKET_ACK) {

    // ACK has reached the original sender.
    if (strcmp(packet->destination, NODE_ID) == 0) {

      if (packet->messageID == pendingMessageID) {
        waitingForACK = false;

        Serial.println();
        Serial.println("================================");
        Serial.println("   END-TO-END DELIVERY CONFIRMED");
        Serial.println("================================");
        Serial.print("Message ID: ");
        Serial.println(packet->messageID);
        Serial.println("================================");
      }

      return;
    }

    // ACK belongs to another node.
    // Forward it using the normal destination-based route.
    Serial.print("ACK FORWARDING -> ");
    Serial.println(packet->destination);

    routePacket(packet);
    return;
  }

  // ---------------------------------------------------
  // DATA
  // ---------------------------------------------------

  if (packet->packetType != PACKET_DATA) {
    return;
  }

  bool duplicate = alreadySeen(
    packet->source,
    packet->messageID
  );

  if (duplicate) {

    Serial.print("DUPLICATE DATA: ");
    Serial.print(packet->source);
    Serial.print(" ID ");
    Serial.print(packet->messageID);
    Serial.println(" - not displaying again.");

    // IMPORTANT:
    // A duplicate may be a retry caused by a lost ACK.
    // Therefore we still ACK/forward it.
    if (strcmp(packet->destination, NODE_ID) == 0) {
      sendAckFor(packet);
    } else {
      routePacket(packet);
    }

    return;
  }

  // First time seeing this DATA packet.
  rememberMessage(packet->source, packet->messageID);

  // ---------------------------------------------------
  // DESTINATION
  // ---------------------------------------------------

  if (strcmp(packet->destination, NODE_ID) == 0) {

    Serial.println();
    Serial.println("================================");
    Serial.println("        MESSAGE RECEIVED");
    Serial.println("================================");
    Serial.print("From: ");
    Serial.println(packet->source);
    Serial.print("ID: ");
    Serial.println(packet->messageID);
    Serial.print("Message: ");
    Serial.println(packet->payload);
    Serial.println("================================");

    // Send end-to-end ACK back to original source.
    sendAckFor(packet);
    return;
  }

  // ---------------------------------------------------
  // RELAY
  // ---------------------------------------------------

  Serial.println();
  Serial.print("FORWARDING DATA: ");
  Serial.print(packet->source);
  Serial.print(" -> ");
  Serial.println(packet->destination);

  routePacket(packet);
}

// =====================================================
// RETRY / TIMEOUT
// =====================================================

void checkTimeout() {

  if (!waitingForACK) {
    return;
  }

  if (millis() - lastSendTime >= ACK_TIMEOUT) {

    if (retryCount < MAX_RETRIES) {

      retryCount++;

      Serial.print("ACK TIMEOUT - RETRY ");
      Serial.println(retryCount);

      lastSendTime = millis();

      // Send a fresh copy from the original sender.
      MessagePacket retryPacket = pendingPacket;
      routePacket(&retryPacket);

    } else {

      waitingForACK = false;

      Serial.println();
      Serial.println("DELIVERY FAILED");
      Serial.print("Message ID: ");
      Serial.println(pendingMessageID);
    }
  }
}

// =====================================================
// SETUP
// =====================================================

void setup() {

  Serial.begin(115200);
  delay(300);

  WiFi.mode(WIFI_STA);

  Serial.println();
  Serial.println("================================");
  Serial.print("        ");
  Serial.println(NODE_ID);
  Serial.println("================================");

  Serial.print("MAC: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW initialization failed");
    return;
  }

  packetQueue = xQueueCreate(
    QUEUE_SIZE,
    sizeof(MessagePacket)
  );

  esp_now_register_send_cb(OnDataSent);
  esp_now_register_recv_cb(OnDataRecv);

  // Add both other nodes as peers.
  if (strcmp(NODE_ID, NODE_01) != 0) {
    addPeer(MAC_NODE_01);
  }

  if (strcmp(NODE_ID, NODE_02) != 0) {
    addPeer(MAC_NODE_02);
  }

  if (strcmp(NODE_ID, NODE_03) != 0) {
    addPeer(MAC_NODE_03);
  }

  Serial.println();
  Serial.print(NODE_ID);
  Serial.println(" READY");

  Serial.println();
  Serial.println("Send format:");
  Serial.println("NODE_01:message");
  Serial.println("NODE_02:message");
  Serial.println("NODE_03:message");
}

// =====================================================
// LOOP
// =====================================================

void loop() {

  MessagePacket packet;

  while (
    xQueueReceive(
      packetQueue,
      &packet,
      0
    ) == pdTRUE
  ) {
    processPacket(&packet);
  }

  if (Serial.available()) {

    String input =
      Serial.readStringUntil('\n');

    input.trim();

    int separator = input.indexOf(':');

    if (separator > 0) {

      String destination =
        input.substring(0, separator);

      String message =
        input.substring(separator + 1);

      bool validDestination =
        (destination == "NODE_01" ||
         destination == "NODE_02" ||
         destination == "NODE_03");

      if (validDestination) {

        createMessage(
          message,
          destination
        );

      } else {

        Serial.println("Invalid destination.");
      }

    } else {

      Serial.println(
        "Use NODE_01:message, NODE_02:message or NODE_03:message"
      );
    }
  }

  checkTimeout();
}
