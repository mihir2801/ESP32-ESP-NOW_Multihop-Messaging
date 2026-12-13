#include <Arduino.h>
#include <WiFi.h>

#include "config.h"
#include "keypad_ui.h"
#include "mesh_node.h"
#include "serial_cli.h"

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(500);

  Serial.println();
  Serial.println("========================================");
  Serial.println("  ESP32 ESP-NOW Multihop Mesh Messenger");
  Serial.printf("  Node ID : %s\n", NODE_ID);
  Serial.printf("  Channel : %d | Keypad: %s\n",
                WIFI_CHANNEL, ENABLE_KEYPAD ? "ENABLED" : "DISABLED");
  Serial.println("========================================");

  if (!MeshNode::init()) {
    Serial.println("[FATAL] Mesh node startup halted.");
    while (true) {
      delay(1000);
    }
  }

  Serial.printf("[INIT] ESP-NOW ready. Local MAC: %s\n", WiFi.macAddress().c_str());

  SerialCLI::init();
  SerialCLI::printHelp();
  KeypadUI::init();
}

void loop() {
  MeshNode::update();
  SerialCLI::update();
  KeypadUI::update();
  delay(5);
}
