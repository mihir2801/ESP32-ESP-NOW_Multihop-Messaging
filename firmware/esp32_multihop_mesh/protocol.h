#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "config.h"

enum PacketType : uint8_t {
  PACKET_DATA  = 1,
  PACKET_ACK   = 2,
  PACKET_HELLO = 3,
  PACKET_RREQ  = 4,
  PACKET_RREP  = 5
};

#pragma pack(push, 1)

struct HelloPacket {
  uint8_t  packetType;
  char     nodeId[NODE_ID_LEN];
  uint32_t sequence;
};

struct RreqPacket {
  uint8_t  packetType;
  char     source[NODE_ID_LEN];
  char     destination[NODE_ID_LEN];
  char     lastHop[NODE_ID_LEN];
  uint32_t requestId;
  uint8_t  hopCount;
  uint8_t  ttl;
};

struct RrepPacket {
  uint8_t  packetType;
  char     origin[NODE_ID_LEN];
  char     destination[NODE_ID_LEN];
  char     lastHop[NODE_ID_LEN];
  uint32_t requestId;
  uint8_t  hopCount;
};

struct DataPacket {
  uint8_t  packetType;
  char     source[NODE_ID_LEN];
  char     destination[NODE_ID_LEN];
  char     lastHop[NODE_ID_LEN];
  uint32_t messageID;
  uint8_t  hopCount;
  uint8_t  ttl;
  char     payload[MAX_PAYLOAD_LEN];
};

struct AckPacket {
  uint8_t  packetType;
  char     origin[NODE_ID_LEN];
  char     destination[NODE_ID_LEN];
  char     lastHop[NODE_ID_LEN];
  uint32_t messageID;
  uint8_t  hopCount;
  uint8_t  ttl;
};

#pragma pack(pop)

static_assert(sizeof(DataPacket) <= 250, "DataPacket exceeds ESP-NOW 250-byte frame limit");

inline void safeCopyStr(char *dst, size_t dstSize, const char *src) {
  if (dst == nullptr || dstSize == 0) return;
  if (src == nullptr) {
    dst[0] = '\0';
    return;
  }
  strncpy(dst, src, dstSize - 1);
  dst[dstSize - 1] = '\0';
}

inline bool isValidFixedStr(const char *buf, size_t maxLen) {
  if (buf == nullptr || maxLen == 0) return false;
  size_t len = strnlen(buf, maxLen);
  return (len > 0 && len < maxLen);
}

inline void formatMac(const uint8_t *mac, char *out, size_t outSize) {
  if (out == nullptr || outSize < 18) return;
  snprintf(out, outSize, "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}
