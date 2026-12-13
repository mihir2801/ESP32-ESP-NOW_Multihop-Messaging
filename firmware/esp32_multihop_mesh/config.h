#pragma once

#include <stddef.h>
#include <stdint.h>

// ============================================================================
// Node Identity & Feature Flags
// Override in this file (Arduino IDE) or via build_flags in platformio.ini.
// ============================================================================

#ifndef NODE_ID
#define NODE_ID "NODE_01"
#endif

// Set to 1 on nodes equipped with a 4x4 matrix keypad (e.g., NODE_01, NODE_03).
// Set to 0 on relay-only or serial-only nodes (e.g., NODE_02).
#ifndef ENABLE_KEYPAD
#define ENABLE_KEYPAD 1
#endif

// Set to 1 for detailed packet/routing logs, 0 for concise status output.
#ifndef LOG_VERBOSE
#define LOG_VERBOSE 1
#endif

// ============================================================================
// Radio & Mesh Timing Configuration
// ============================================================================

#ifndef WIFI_CHANNEL
#define WIFI_CHANNEL 1
#endif

constexpr uint32_t HELLO_INTERVAL_MS     = 2000;
constexpr uint32_t NEIGHBOR_TIMEOUT_MS   = 6000;
constexpr uint32_t DISCOVERY_TIMEOUT_MS  = 3000;
constexpr uint32_t ACK_TIMEOUT_MS        = 1500;
constexpr uint32_t SEEN_TTL_MS           = 20000;

constexpr uint8_t  REQUEST_TTL           = 5;
constexpr uint8_t  DATA_TTL              = 5;
constexpr uint8_t  MAX_RETRIES           = 3;

// ============================================================================
// Table & Buffer Capacities
// ============================================================================

constexpr size_t   NODE_ID_LEN           = 10;   // Up to 9 chars + null terminator
constexpr size_t   MAX_PAYLOAD_LEN       = 120;  // Up to 119 chars + null terminator
constexpr size_t   MAX_NEIGHBORS         = 8;
constexpr size_t   MAX_ROUTES            = 16;
constexpr size_t   MAX_REVERSE_ROUTES    = 16;
constexpr size_t   MAX_SEEN              = 24;
constexpr size_t   RX_QUEUE_DEPTH        = 20;
constexpr uint32_t SERIAL_BAUD           = 115200;

// ============================================================================
// 4x4 Keypad Configuration (used only when ENABLE_KEYPAD == 1)
// ============================================================================

constexpr uint8_t  KEYPAD_ROWS           = 4;
constexpr uint8_t  KEYPAD_COLS           = 4;
constexpr uint8_t  KEYPAD_ROW_PINS[KEYPAD_ROWS] = {13, 12, 14, 27};
constexpr uint8_t  KEYPAD_COL_PINS[KEYPAD_COLS] = {26, 25, 33, 32};

constexpr uint16_t KEYPAD_DEBOUNCE_MS    = 35;
constexpr uint16_t KEYPAD_HOLD_MS        = 600;
constexpr uint32_t MULTITAP_TIMEOUT_MS   = 750;
