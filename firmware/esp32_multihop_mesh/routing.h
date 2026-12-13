#pragma once

#include <stddef.h>
#include <stdint.h>

#include "config.h"

struct NeighborEntry {
  char     nodeId[NODE_ID_LEN];
  uint8_t  mac[6];
  uint32_t lastSeenMs;
  bool     active;
};

struct RouteEntry {
  char     destination[NODE_ID_LEN];
  char     nextHop[NODE_ID_LEN];
  uint8_t  nextHopMac[6];
  uint8_t  hopCount;
  uint32_t lastUpdatedMs;
  bool     valid;
};

struct ReverseRouteEntry {
  char     source[NODE_ID_LEN];
  char     nextHop[NODE_ID_LEN];
  uint8_t  nextHopMac[6];
  uint8_t  hopCount;
  uint32_t lastUpdatedMs;
  bool     valid;
};

namespace Routing {

void init();
void clearAllRoutes();

// Neighbors
int findNeighbor(const char *nodeId);
bool upsertNeighbor(const char *nodeId, const uint8_t *mac, uint32_t nowMs, bool &isNew);
void expireNeighbors(uint32_t nowMs);
size_t activeNeighborCount();

// Forward routes
int findForwardRoute(const char *destination);
bool updateForwardRoute(const char *destination, const char *nextHop,
                        const uint8_t *mac, uint8_t hops, uint32_t nowMs);
const RouteEntry *getForwardRoute(int index);
void invalidateForwardRoute(const char *destination);
size_t activeForwardRouteCount();

// Reverse routes
int findReverseRoute(const char *source);
bool updateReverseRoute(const char *source, const char *nextHop,
                        const uint8_t *mac, uint8_t hops, uint32_t nowMs);
const ReverseRouteEntry *getReverseRoute(int index);
size_t activeReverseRouteCount();

// Duplicate caches
bool isDuplicateRequest(const char *source, uint32_t id, uint32_t nowMs);
void rememberRequest(const char *source, uint32_t id, uint32_t nowMs);
bool isDuplicateMessage(const char *source, uint32_t id, uint32_t nowMs);
void rememberMessage(const char *source, uint32_t id, uint32_t nowMs);

// Diagnostics
void printNeighbors();
void printForwardRoutes();
void printReverseRoutes();

}  // namespace Routing
