// secrets.examples.h --> secrets.h — Local credentials ONLY.
#pragma once

#include <Arduino.h>

// Wi-Fi Network (2.4 GHz)
const char* WIFI_SSID        = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD    = "YOUR_WIFI_PASSWORD";

// Sepolia Smart Contract (AssetTrackerV2) & Wallet
const char* CONTRACT_ADDRESS = "0xYOUR_V2_CONTRACT_ADDRESS";
const char* PRIVATE_KEY      = "YOUR_64_HEX_PRIVATE_KEY_NO_0X";
const String WALLET_ADDRESS  = "YOUR_WALLET_ADDRESS";

// Master Admin RFID Card UID (uppercase hex, single spaces, no trailing space)
const String ADMIN_UID       = "DD D9 67 03";
