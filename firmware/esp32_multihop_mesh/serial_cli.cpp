#include "serial_cli.h"

#include <Arduino.h>
#include <ctype.h>
#include <string.h>

#include "config.h"
#include "mesh_node.h"
#include "routing.h"

namespace {

constexpr size_t CLI_BUF_SIZE = 180;
char   g_lineBuf[CLI_BUF_SIZE] = {};
size_t g_linePos = 0;

char *trimInPlace(char *str) {
  while (*str != '\0' && isspace(static_cast<unsigned char>(*str))) {
    str++;
  }
  size_t len = strlen(str);
  while (len > 0 && isspace(static_cast<unsigned char>(str[len - 1]))) {
    str[--len] = '\0';
  }
  return str;
}

bool equalsIgnoreCase(const char *a, const char *b) {
  while (*a != '\0' && *b != '\0') {
    if (tolower(static_cast<unsigned char>(*a)) !=
        tolower(static_cast<unsigned char>(*b))) {
      return false;
    }
    a++;
    b++;
  }
  return *a == '\0' && *b == '\0';
}

bool startsWithIgnoreCase(const char *str, const char *prefix) {
  while (*prefix != '\0') {
    if (*str == '\0') return false;
    if (tolower(static_cast<unsigned char>(*str)) !=
        tolower(static_cast<unsigned char>(*prefix))) {
      return false;
    }
    str++;
    prefix++;
  }
  return true;
}

void handleCommand(char *rawCmd) {
  char *cmd = trimInPlace(rawCmd);
  if (*cmd == '\0') return;

  if (startsWithIgnoreCase(cmd, "DISCOVER ")) {
    char *dest = trimInPlace(cmd + 9);
    MeshNode::startDiscovery(dest);
    return;
  }

  if (startsWithIgnoreCase(cmd, "SEND ")) {
    char *content = cmd + 5;
    char *sep = strchr(content, ':');
    if (sep == nullptr) {
      Serial.println("[CLI] Usage: SEND <NODE_ID>:<MESSAGE>  (e.g., SEND NODE_03:Hello)");
      return;
    }

    *sep = '\0';
    char *dest = trimInPlace(content);
    char *msg  = trimInPlace(sep + 1);
    MeshNode::sendMessage(dest, msg);
    return;
  }

  if (equalsIgnoreCase(cmd, "ROUTES")) {
    Routing::printForwardRoutes();
  } else if (equalsIgnoreCase(cmd, "REVERSE")) {
    Routing::printReverseRoutes();
  } else if (equalsIgnoreCase(cmd, "NEIGHBORS")) {
    Routing::printNeighbors();
  } else if (equalsIgnoreCase(cmd, "STATUS")) {
    MeshNode::printStatus();
  } else if (equalsIgnoreCase(cmd, "CLEAR")) {
    Routing::clearAllRoutes();
    Serial.println("[CLI] Forward and reverse routing tables cleared.");
  } else if (equalsIgnoreCase(cmd, "HELP") || strcmp(cmd, "?") == 0) {
    SerialCLI::printHelp();
  } else {
    Serial.printf("[CLI] Unknown command: \"%s\". Type HELP for usage.\n", cmd);
  }
}

}  // namespace

namespace SerialCLI {

void init() {
  g_linePos = 0;
  g_lineBuf[0] = '\0';
}

void update() {
  while (Serial.available() > 0) {
    char ch = static_cast<char>(Serial.read());
    if (ch == '\r') continue;

    if (ch == '\n') {
      g_lineBuf[g_linePos] = '\0';
      handleCommand(g_lineBuf);
      g_linePos = 0;
      continue;
    }

    if (g_linePos < CLI_BUF_SIZE - 1) {
      g_lineBuf[g_linePos++] = ch;
    } else {
      // Discard oversized line cleanly
      g_linePos = 0;
      Serial.println("[CLI] Input line too long; discarded.");
      while (Serial.available() > 0 && Serial.read() != '\n') {}
    }
  }
}

void printHelp() {
  Serial.println("\n--- Serial Commands ---");
  Serial.println("  DISCOVER <NODE_ID>       Start route discovery (e.g., DISCOVER NODE_03)");
  Serial.println("  SEND <NODE_ID>:<MSG>     Send reliable message (auto-discovers if needed)");
  Serial.println("  NEIGHBORS                Show active 1-hop neighbors");
  Serial.println("  ROUTES                   Show forward routing table");
  Serial.println("  REVERSE                  Show reverse routing table");
  Serial.println("  STATUS                   Show node info & packet counters");
  Serial.println("  CLEAR                    Clear forward & reverse routes");
  Serial.println("  HELP                     Show this help menu");
  Serial.println("-----------------------");
}

}  // namespace SerialCLI
