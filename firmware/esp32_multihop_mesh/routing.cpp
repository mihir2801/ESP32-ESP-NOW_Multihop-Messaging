#include "routing.h"

#include <Arduino.h>
#include <string.h>

#include "protocol.h"

namespace {

struct SeenEntry {
  char     source[NODE_ID_LEN];
  uint32_t id;
  uint32_t timestampMs;
  bool     valid;
};

NeighborEntry     g_neighbors[MAX_NEIGHBORS]           = {};
RouteEntry        g_routes[MAX_ROUTES]                 = {};
ReverseRouteEntry g_reverseRoutes[MAX_REVERSE_ROUTES]  = {};
SeenEntry         g_seenRequests[MAX_SEEN]             = {};
SeenEntry         g_seenMessages[MAX_SEEN]             = {};

bool isDuplicateInTable(SeenEntry *table, const char *source, uint32_t id, uint32_t nowMs) {
  for (size_t i = 0; i < MAX_SEEN; i++) {
    if (table[i].valid && (nowMs - table[i].timestampMs > SEEN_TTL_MS)) {
      table[i].valid = false;
    }
    if (table[i].valid && strcmp(table[i].source, source) == 0 && table[i].id == id) {
      return true;
    }
  }
  return false;
}

void rememberInTable(SeenEntry *table, const char *source, uint32_t id, uint32_t nowMs) {
  size_t targetIdx = 0;
  uint32_t maxAge = 0;

  for (size_t i = 0; i < MAX_SEEN; i++) {
    if (!table[i].valid) {
      targetIdx = i;
      break;
    }
    uint32_t age = nowMs - table[i].timestampMs;
    if (age >= maxAge) {
      maxAge = age;
      targetIdx = i;
    }
  }

  safeCopyStr(table[targetIdx].source, sizeof(table[targetIdx].source), source);
  table[targetIdx].id = id;
  table[targetIdx].timestampMs = nowMs;
  table[targetIdx].valid = true;
}

void invalidateRoutesViaNextHop(const char *deadNextHop) {
  for (size_t i = 0; i < MAX_ROUTES; i++) {
    if (!g_routes[i].valid) continue;
    if (strcmp(g_routes[i].destination, deadNextHop) == 0 ||
        strcmp(g_routes[i].nextHop, deadNextHop) == 0) {
      g_routes[i].valid = false;
    }
  }
  for (size_t i = 0; i < MAX_REVERSE_ROUTES; i++) {
    if (!g_reverseRoutes[i].valid) continue;
    if (strcmp(g_reverseRoutes[i].source, deadNextHop) == 0 ||
        strcmp(g_reverseRoutes[i].nextHop, deadNextHop) == 0) {
      g_reverseRoutes[i].valid = false;
    }
  }
}

}  // namespace

namespace Routing {

void init() {
  memset(g_neighbors, 0, sizeof(g_neighbors));
  memset(g_routes, 0, sizeof(g_routes));
  memset(g_reverseRoutes, 0, sizeof(g_reverseRoutes));
  memset(g_seenRequests, 0, sizeof(g_seenRequests));
  memset(g_seenMessages, 0, sizeof(g_seenMessages));
}

void clearAllRoutes() {
  memset(g_routes, 0, sizeof(g_routes));
  memset(g_reverseRoutes, 0, sizeof(g_reverseRoutes));
}

int findNeighbor(const char *nodeId) {
  for (size_t i = 0; i < MAX_NEIGHBORS; i++) {
    if (g_neighbors[i].active && strcmp(g_neighbors[i].nodeId, nodeId) == 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool upsertNeighbor(const char *nodeId, const uint8_t *mac, uint32_t nowMs, bool &isNew) {
  isNew = false;
  int idx = findNeighbor(nodeId);

  if (idx == -1) {
    for (size_t i = 0; i < MAX_NEIGHBORS; i++) {
      if (!g_neighbors[i].active) {
        idx = static_cast<int>(i);
        break;
      }
    }
  }
  if (idx == -1) return false;

  isNew = !g_neighbors[idx].active;
  safeCopyStr(g_neighbors[idx].nodeId, sizeof(g_neighbors[idx].nodeId), nodeId);
  memcpy(g_neighbors[idx].mac, mac, 6);
  g_neighbors[idx].lastSeenMs = nowMs;
  g_neighbors[idx].active = true;
  return true;
}

void expireNeighbors(uint32_t nowMs) {
  for (size_t i = 0; i < MAX_NEIGHBORS; i++) {
    if (g_neighbors[i].active &&
        (nowMs - g_neighbors[i].lastSeenMs > NEIGHBOR_TIMEOUT_MS)) {
      Serial.printf("[NEIGHBOR] Timed out: %s\n", g_neighbors[i].nodeId);
      g_neighbors[i].active = false;
      invalidateRoutesViaNextHop(g_neighbors[i].nodeId);
    }
  }
}

size_t activeNeighborCount() {
  size_t count = 0;
  for (size_t i = 0; i < MAX_NEIGHBORS; i++) {
    if (g_neighbors[i].active) count++;
  }
  return count;
}

int findForwardRoute(const char *destination) {
  for (size_t i = 0; i < MAX_ROUTES; i++) {
    if (g_routes[i].valid && strcmp(g_routes[i].destination, destination) == 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool updateForwardRoute(const char *destination, const char *nextHop,
                        const uint8_t *mac, uint8_t hops, uint32_t nowMs) {
  int idx = findForwardRoute(destination);

  if (idx != -1) {
    bool sameNextHop = (strcmp(g_routes[idx].nextHop, nextHop) == 0);
    if (!sameNextHop && hops > g_routes[idx].hopCount) {
      return false;
    }
  } else {
    for (size_t i = 0; i < MAX_ROUTES; i++) {
      if (!g_routes[i].valid) {
        idx = static_cast<int>(i);
        break;
      }
    }
  }

  if (idx == -1) {
    Serial.println("[ROUTE] Forward routing table full.");
    return false;
  }

  safeCopyStr(g_routes[idx].destination, sizeof(g_routes[idx].destination), destination);
  safeCopyStr(g_routes[idx].nextHop, sizeof(g_routes[idx].nextHop), nextHop);
  memcpy(g_routes[idx].nextHopMac, mac, 6);
  g_routes[idx].hopCount = hops;
  g_routes[idx].lastUpdatedMs = nowMs;
  g_routes[idx].valid = true;
  return true;
}

const RouteEntry *getForwardRoute(int index) {
  if (index < 0 || static_cast<size_t>(index) >= MAX_ROUTES) return nullptr;
  if (!g_routes[index].valid) return nullptr;
  return &g_routes[index];
}

void invalidateForwardRoute(const char *destination) {
  int idx = findForwardRoute(destination);
  if (idx != -1) {
    g_routes[idx].valid = false;
  }
}

size_t activeForwardRouteCount() {
  size_t count = 0;
  for (size_t i = 0; i < MAX_ROUTES; i++) {
    if (g_routes[i].valid) count++;
  }
  return count;
}

int findReverseRoute(const char *source) {
  for (size_t i = 0; i < MAX_REVERSE_ROUTES; i++) {
    if (g_reverseRoutes[i].valid && strcmp(g_reverseRoutes[i].source, source) == 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool updateReverseRoute(const char *source, const char *nextHop,
                        const uint8_t *mac, uint8_t hops, uint32_t nowMs) {
  int idx = findReverseRoute(source);

  if (idx != -1) {
    bool sameNextHop = (strcmp(g_reverseRoutes[idx].nextHop, nextHop) == 0);
    if (!sameNextHop && hops > g_reverseRoutes[idx].hopCount) {
      return false;
    }
  } else {
    for (size_t i = 0; i < MAX_REVERSE_ROUTES; i++) {
      if (!g_reverseRoutes[i].valid) {
        idx = static_cast<int>(i);
        break;
      }
    }
  }

  if (idx == -1) {
    Serial.println("[ROUTE] Reverse routing table full.");
    return false;
  }

  safeCopyStr(g_reverseRoutes[idx].source, sizeof(g_reverseRoutes[idx].source), source);
  safeCopyStr(g_reverseRoutes[idx].nextHop, sizeof(g_reverseRoutes[idx].nextHop), nextHop);
  memcpy(g_reverseRoutes[idx].nextHopMac, mac, 6);
  g_reverseRoutes[idx].hopCount = hops;
  g_reverseRoutes[idx].lastUpdatedMs = nowMs;
  g_reverseRoutes[idx].valid = true;
  return true;
}

const ReverseRouteEntry *getReverseRoute(int index) {
  if (index < 0 || static_cast<size_t>(index) >= MAX_REVERSE_ROUTES) return nullptr;
  if (!g_reverseRoutes[index].valid) return nullptr;
  return &g_reverseRoutes[index];
}

size_t activeReverseRouteCount() {
  size_t count = 0;
  for (size_t i = 0; i < MAX_REVERSE_ROUTES; i++) {
    if (g_reverseRoutes[i].valid) count++;
  }
  return count;
}

bool isDuplicateRequest(const char *source, uint32_t id, uint32_t nowMs) {
  return isDuplicateInTable(g_seenRequests, source, id, nowMs);
}

void rememberRequest(const char *source, uint32_t id, uint32_t nowMs) {
  rememberInTable(g_seenRequests, source, id, nowMs);
}

bool isDuplicateMessage(const char *source, uint32_t id, uint32_t nowMs) {
  return isDuplicateInTable(g_seenMessages, source, id, nowMs);
}

void rememberMessage(const char *source, uint32_t id, uint32_t nowMs) {
  rememberInTable(g_seenMessages, source, id, nowMs);
}

void printNeighbors() {
  uint32_t nowMs = millis();
  Serial.println("\n--- Active Neighbors ---");
  bool any = false;
  char macStr[18];

  for (size_t i = 0; i < MAX_NEIGHBORS; i++) {
    if (!g_neighbors[i].active) continue;
    any = true;
    formatMac(g_neighbors[i].mac, macStr, sizeof(macStr));
    Serial.printf("  %-10s | MAC: %s | Age: %lu ms\n",
                  g_neighbors[i].nodeId, macStr,
                  static_cast<unsigned long>(nowMs - g_neighbors[i].lastSeenMs));
  }

  if (!any) Serial.println("  (none)");
  Serial.println("------------------------");
}

void printForwardRoutes() {
  Serial.println("\n--- Forward Routing Table ---");
  bool any = false;
  char macStr[18];

  for (size_t i = 0; i < MAX_ROUTES; i++) {
    if (!g_routes[i].valid) continue;
    any = true;
    formatMac(g_routes[i].nextHopMac, macStr, sizeof(macStr));
    Serial.printf("  Dest: %-10s | NextHop: %-10s | Hops: %u | MAC: %s\n",
                  g_routes[i].destination, g_routes[i].nextHop,
                  g_routes[i].hopCount, macStr);
  }

  if (!any) Serial.println("  (none)");
  Serial.println("-----------------------------");
}

void printReverseRoutes() {
  Serial.println("\n--- Reverse Routing Table ---");
  bool any = false;
  char macStr[18];

  for (size_t i = 0; i < MAX_REVERSE_ROUTES; i++) {
    if (!g_reverseRoutes[i].valid) continue;
    any = true;
    formatMac(g_reverseRoutes[i].nextHopMac, macStr, sizeof(macStr));
    Serial.printf("  Origin: %-10s | NextHop: %-10s | Hops: %u | MAC: %s\n",
                  g_reverseRoutes[i].source, g_reverseRoutes[i].nextHop,
                  g_reverseRoutes[i].hopCount, macStr);
  }

  if (!any) Serial.println("  (none)");
  Serial.println("-----------------------------");
}

}  // namespace Routing
