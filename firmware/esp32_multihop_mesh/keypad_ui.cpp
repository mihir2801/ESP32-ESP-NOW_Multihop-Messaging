#include "keypad_ui.h"
#include "config.h"

#if ENABLE_KEYPAD

#include <Arduino.h>
#include <Keypad.h>
#include <string.h>

#include "mesh_node.h"
#include "protocol.h"

namespace {

struct DestPreset {
  char        key;
  const char *nodeId;
};

constexpr DestPreset DEST_PRESETS[] = {
  {'A', "NODE_01"},
  {'B', "NODE_02"},
  {'C', "NODE_03"}
};

char g_keymap[KEYPAD_ROWS][KEYPAD_COLS] = {
  {'1', '2', '3', 'A'},
  {'4', '5', '6', 'B'},
  {'7', '8', '9', 'C'},
  {'*', '0', '#', 'D'}
};

byte g_rowPins[KEYPAD_ROWS] = {
  KEYPAD_ROW_PINS[0], KEYPAD_ROW_PINS[1], KEYPAD_ROW_PINS[2], KEYPAD_ROW_PINS[3]
};
byte g_colPins[KEYPAD_COLS] = {
  KEYPAD_COL_PINS[0], KEYPAD_COL_PINS[1], KEYPAD_COL_PINS[2], KEYPAD_COL_PINS[3]
};

Keypad g_keypad(makeKeymap(g_keymap), g_rowPins, g_colPins, KEYPAD_ROWS, KEYPAD_COLS);

char     g_destination[NODE_ID_LEN] = "";
char     g_draft[MAX_PAYLOAD_LEN]   = "";
uint8_t  g_draftLen                 = 0;
char     g_pendingDigit             = 0;
uint8_t  g_pendingCharIdx           = 0;
uint32_t g_lastMultiTapMs           = 0;

const char *multiTapChars(char digit) {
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

void printDraft() {
  Serial.printf("[KEYPAD] Draft (%u/%u): \"%s\"\n",
                g_draftLen, static_cast<unsigned>(MAX_PAYLOAD_LEN - 1), g_draft);
}

void commitPendingChar() {
  if (g_pendingDigit == 0) return;

  const char *chars = multiTapChars(g_pendingDigit);
  size_t count = strlen(chars);
  if (count > 0 && g_draftLen < MAX_PAYLOAD_LEN - 1) {
    g_draft[g_draftLen++] = chars[g_pendingCharIdx % count];
    g_draft[g_draftLen] = '\0';
  }

  g_pendingDigit   = 0;
  g_pendingCharIdx = 0;
}

void appendSpace() {
  commitPendingChar();
  if (g_draftLen < MAX_PAYLOAD_LEN - 1) {
    g_draft[g_draftLen++] = ' ';
    g_draft[g_draftLen] = '\0';
  }
  printDraft();
}

void handleBackspace() {
  if (g_pendingDigit != 0) {
    g_pendingDigit   = 0;
    g_pendingCharIdx = 0;
    Serial.println("[KEYPAD] Pending character cancelled.");
    return;
  }
  if (g_draftLen > 0) {
    g_draft[--g_draftLen] = '\0';
  }
  printDraft();
}

void handleMultiTap(char digit) {
  uint32_t nowMs = millis();

  if (g_pendingDigit == digit && (nowMs - g_lastMultiTapMs <= MULTITAP_TIMEOUT_MS)) {
    const char *chars = multiTapChars(digit);
    size_t count = strlen(chars);
    if (count > 0) {
      g_pendingCharIdx = static_cast<uint8_t>((g_pendingCharIdx + 1) % count);
    }
  } else {
    commitPendingChar();
    g_pendingDigit   = digit;
    g_pendingCharIdx = 0;
  }

  g_lastMultiTapMs = nowMs;

  const char *chars = multiTapChars(digit);
  if (chars[0] != '\0') {
    Serial.printf("[KEYPAD] Char: '%c' | ", chars[g_pendingCharIdx]);
  }
  printDraft();
}

void selectDestination(char key) {
  commitPendingChar();

  const char *selected = nullptr;
  for (const auto &preset : DEST_PRESETS) {
    if (preset.key == key) {
      selected = preset.nodeId;
      break;
    }
  }
  if (selected == nullptr) return;

  if (strcmp(selected, NODE_ID) == 0) {
    Serial.println("[KEYPAD] Cannot select this node as destination.");
    return;
  }

  safeCopyStr(g_destination, sizeof(g_destination), selected);
  Serial.printf("\n[KEYPAD] Destination selected: %s\n", g_destination);
  MeshNode::startDiscovery(g_destination);
}

void sendDraft() {
  commitPendingChar();

  if (g_destination[0] == '\0') {
    Serial.println("[KEYPAD] Select destination first: A=NODE_01, B=NODE_02, C=NODE_03.");
    return;
  }
  if (g_draftLen == 0) {
    Serial.println("[KEYPAD] Draft is empty.");
    return;
  }

  Serial.printf("\n[KEYPAD] Sending to %s: \"%s\"\n", g_destination, g_draft);
  if (MeshNode::sendMessage(g_destination, g_draft)) {
    g_draft[0] = '\0';
    g_draftLen = 0;
    Serial.println("[KEYPAD] Draft cleared.");
  }
}

}  // namespace

namespace KeypadUI {

void init() {
  g_keypad.setDebounceTime(KEYPAD_DEBOUNCE_MS);
  g_keypad.setHoldTime(KEYPAD_HOLD_MS);

  // Pick a sensible default peer destination that is not this node.
  if (strcmp(NODE_ID, "NODE_01") == 0) {
    safeCopyStr(g_destination, sizeof(g_destination), "NODE_03");
  } else {
    safeCopyStr(g_destination, sizeof(g_destination), "NODE_01");
  }

  Serial.println("\n--- Keypad Composer Ready ---");
  Serial.printf("  Default Dest : %s\n", g_destination);
  Serial.println("  A / B / C    : Select NODE_01 / NODE_02 / NODE_03 & discover");
  Serial.println("  1 - 9        : Multi-tap text");
  Serial.println("  0 or #       : Space");
  Serial.println("  *            : Backspace / cancel pending char");
  Serial.println("  D            : Send message");
  Serial.println("-----------------------------");
}

void update() {
  if (g_pendingDigit != 0 && (millis() - g_lastMultiTapMs > MULTITAP_TIMEOUT_MS)) {
    commitPendingChar();
    printDraft();
  }

  char key = g_keypad.getKey();
  if (key == NO_KEY) return;

  if (key == '0' || key == '#') {
    appendSpace();
  } else if (key >= '1' && key <= '9') {
    handleMultiTap(key);
  } else if (key == 'A' || key == 'B' || key == 'C') {
    selectDestination(key);
  } else if (key == '*') {
    handleBackspace();
  } else if (key == 'D') {
    sendDraft();
  }
}

}  // namespace KeypadUI

#else

namespace KeypadUI {

void init() {}
void update() {}

}  // namespace KeypadUI

#endif
