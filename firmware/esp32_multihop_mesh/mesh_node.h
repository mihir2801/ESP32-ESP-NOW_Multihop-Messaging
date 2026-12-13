#pragma once

#include <stdint.h>

namespace MeshNode {

enum PendingState : uint8_t {
  PENDING_IDLE = 0,
  PENDING_DISCOVERING,
  PENDING_WAIT_ACK
};

struct Stats {
  uint32_t txHello;
  uint32_t rxHello;
  uint32_t rreqSent;
  uint32_t rrepSent;
  uint32_t txData;
  uint32_t rxData;
  uint32_t fwdData;
  uint32_t txAck;
  uint32_t rxAck;
  uint32_t acksConfirmed;
  uint32_t deliveryFailures;
  uint32_t rxQueueDrops;
};

bool init();
void update();

bool startDiscovery(const char *destination);
bool sendMessage(const char *destination, const char *message);
bool isBusy();

PendingState pendingState();
const Stats &stats();
void printStatus();

}  // namespace MeshNode
