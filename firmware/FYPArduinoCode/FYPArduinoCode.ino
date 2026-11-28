/**
   @file    FYPREAL.ino
   @brief   ESP32-S3 RFID-to-Ethereum Asset Tracking Node (AssetTrackerV2)
   @details Reads 13.56 MHz RFID/NFC tags via PN532 (SPI), validates roles and
            borrower ownership via read-only eth_call queries, and signs
            Sepolia transactions for registration, check-out, and check-in.
*/

// ==========================================
// 1. LIBRARIES & CREDENTIALS
// ==========================================
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <SPI.h>
#include <Adafruit_PN532.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Web3JBC.h>
#include <Web3JBCContract.h>

// Explicitly retained for Arduino IDE linker resolution of Web3JBC sub-dependencies
#include <ArduinoJson.h>
#include <Crypto.h>
#include <Web3JBCUtil.h>

// Local Wi-Fi, wallet, contract address, and Admin UID (excluded from Git)
#include "secrets.h"

// ==========================================
// 2. CONFIGURATION & CONSTANTS
// ==========================================
// Set to 1 to print CSV_BENCH latency rows on Serial; set to 0 for clean demo logs
#define ENABLE_BENCHMARK_LOG 1

// Ethereum Sepolia Network Parameters
constexpr uint32_t SEPOLIA_CHAIN_ID      = 11155111;
constexpr uint64_t GAS_PRICE_WEI         = 5000000000ULL; // 5 Gwei
constexpr uint64_t GAS_LIMIT             = 800000ULL;     // Gas cap (unused gas refunded)
const char*        RPC_HOST              = "ethereum-sepolia-rpc.publicnode.com";
const char*        RPC_URL               = "https://ethereum-sepolia-rpc.publicnode.com";

// Verified Keccak-256 Function Selectors (AssetTrackerV2.sol)
const char* SEL_ASSETS                   = "0x85936228";  // assets(string)
const char* SEL_REG_USERS                = "0x3713dfee";  // registeredUsers(string)
const char* SEL_REGISTER_ASSET           = "0x1ec04081";  // registerAsset(string)
const char* SEL_REGISTER_USER            = "0x704f1b94";  // registerUser(string)
const char* SEL_CHECKOUT_ASSET           = "0x95c62bdb";  // checkoutAsset(string,string)
const char* SEL_CHECKIN_ASSET            = "0xa132558e";  // checkinAsset(string,string)

// Hardware Pin Definitions
constexpr uint8_t  PIN_I2C_SDA           = 8;
constexpr uint8_t  PIN_I2C_SCL           = 9;
constexpr uint8_t  PIN_PN532_SS          = 10;
constexpr uint8_t  PIN_PN532_MOSI        = 11;
constexpr uint8_t  PIN_PN532_SCK         = 12;
constexpr uint8_t  PIN_PN532_MISO        = 13;
constexpr uint8_t  PIN_BTN_MODE          = 4;

// Display Configuration
constexpr uint8_t  OLED_WIDTH            = 128;
constexpr uint8_t  OLED_HEIGHT           = 64;
constexpr uint8_t  OLED_I2C_ADDR         = 0x3C;

// Timing & Polling Parameters (milliseconds)
constexpr uint32_t SERIAL_BAUD           = 115200;
constexpr uint32_t BTN_DEBOUNCE_MS       = 250;
constexpr uint32_t WIFI_POLL_MS          = 500;
constexpr uint8_t  WIFI_MAX_ATTEMPTS     = 20;
constexpr uint32_t WIFI_COOLDOWN_MS      = 1000;
constexpr uint32_t ADMIN_TIMEOUT_MS      = 15000;
constexpr uint32_t ASSET_SCAN_TIMEOUT_MS = 15000;
constexpr uint32_t CONFIRM_TIMEOUT_MS    = 60000;
constexpr uint32_t CONFIRM_POLL_MS       = 2000;
constexpr uint32_t CARD_LIFT_DELAY_MS    = 800;

// ==========================================
// 3. HARDWARE OBJECTS & RUNTIME STATE
// ==========================================
Adafruit_SSD1306 display(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);
Adafruit_PN532   nfc(PIN_PN532_SCK, PIN_PN532_MISO, PIN_PN532_MOSI, PIN_PN532_SS);

// Interrupt state for single-button Admin mode toggle
volatile bool          btnPressedFlag     = false;
volatile unsigned long lastBtnInterruptMs = 0;

// Per-transaction latency telemetry trackers
unsigned long lastWifiMs = 0;
unsigned long lastReadMs = 0;

void IRAM_ATTR onModeButtonPress() {
  unsigned long now = millis();
  if (now - lastBtnInterruptMs > BTN_DEBOUNCE_MS) {
    btnPressedFlag     = true;
    lastBtnInterruptMs = now;
  }
}

// ==========================================
// 4. DISPLAY & RFID UTILITIES
// ==========================================
void showOLED(const String &l1, const String &l2 = "", const String &l3 = "", const String &l4 = "") {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE, SSD1306_BLACK);
  display.setCursor(0, 0);
  display.println(l1);
  if (l2.length() > 0) {
    display.setCursor(0, 16);
    display.println(l2);
  }
  if (l3.length() > 0) {
    display.setCursor(0, 32);
    display.println(l3);
  }
  if (l4.length() > 0) {
    display.setCursor(0, 48);
    display.println(l4);
  }
  display.display();
}

void resetDisplay() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE, SSD1306_BLACK);
  display.setCursor(0, 10);
  display.setTextSize(1);
  display.println("Tap Admin/User Card");
  display.setCursor(0, 30);
  display.setTextSize(2);
  display.println("READY");
  display.display();
}

String formatUid(const uint8_t *uid, uint8_t uidLength) {
  String formatted = "";
  for (uint8_t i = 0; i < uidLength; i++) {
    if (i > 0) formatted += " ";
    if (uid[i] < 0x10) formatted += "0";
    String hexByte = String(uid[i], HEX);
    hexByte.toUpperCase();
    formatted += hexByte;
  }
  return formatted;
}

// ==========================================
// 5. WI-FI MANAGEMENT (RF-ISOLATED FROM PN532)
// ==========================================
bool connectWiFi() {
  showOLED("Connecting Wi-Fi...", "Please wait");
  WiFi.mode(WIFI_STA);

  unsigned long tStart = millis();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  uint8_t attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < WIFI_MAX_ATTEMPTS) {
    delay(WIFI_POLL_MS);
    Serial.print(".");
    attempts++;
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    lastWifiMs = millis() - tStart;
    return true;
  }

  display.clearDisplay();
  display.setCursor(0, 25);
  display.setTextSize(2);
  display.println("WIFI FAIL");
  display.display();
  delay(2000);
  return false;
}

void disconnectWiFiAndRestoreNFC() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(WIFI_COOLDOWN_MS);
  nfc.begin();
  nfc.SAMConfig();
}

// ==========================================
// 6. SOLIDITY ABI CALLDATA ENCODERS
// ==========================================
String padUint256(unsigned long value) {
  String hexStr = String(value, HEX);
  while (hexStr.length() < 64) {
    hexStr = "0" + hexStr;
  }
  return hexStr;
}

String encodeStringTail(String str) {
  str.trim();
  String tail = padUint256(str.length());

  String hexBytes = "";
  for (unsigned int i = 0; i < str.length(); i++) {
    uint8_t b = static_cast<uint8_t>(str[i]);
    if (b < 0x10) hexBytes += "0";
    hexBytes += String(b, HEX);
  }
  while (hexBytes.length() % 64 != 0) {
    hexBytes += "0";
  }
  return tail + hexBytes;
}

// Encodes Solidity functions taking one dynamic string: fn(string)
String buildOneStringPayload(const char *selector, const String &s1) {
  String data = String(selector);
  data += padUint256(32); // 0x20 offset to string tail
  data += encodeStringTail(s1);
  return data;
}

// Encodes Solidity functions taking two dynamic strings: fn(string,string)
String buildTwoStringPayload(const char *selector, const String &s1, const String &s2) {
  String tail1 = encodeStringTail(s1);
  String tail2 = encodeStringTail(s2);

  unsigned long offset1 = 64;                        // 0x40 (2 head words)
  unsigned long offset2 = 64 + (tail1.length() / 2); // Byte offset after tail1

  String data = String(selector);
  data += padUint256(offset1);
  data += padUint256(offset2);
  data += tail1;
  data += tail2;
  return data;
}

// ==========================================
// 7. BLOCKCHAIN READS (eth_call) & WRITES
// ==========================================
String performEthCall(const String &callData) {
  WiFiClientSecure secClient;
  secClient.setInsecure();

  HTTPClient http;
  http.begin(secClient, RPC_URL);
  http.addHeader("Content-Type", "application/json");

  String rpcBody = "{\"jsonrpc\":\"2.0\",\"method\":\"eth_call\",\"params\":[{\"to\":\""
                   + String(CONTRACT_ADDRESS) + "\",\"data\":\"" + callData
                   + "\"},\"latest\"],\"id\":1}";

  unsigned long tStart = millis();
  int httpCode = http.POST(rpcBody);
  if (httpCode != 200) {
    Serial.print("eth_call HTTP Error: ");
    Serial.println(httpCode);
    http.end();
    return "";
  }

  String response = http.getString();
  lastReadMs = millis() - tStart;
  http.end();

  int resIdx = response.indexOf("\"result\"");
  if (resIdx == -1) {
    Serial.println("eth_call missing result: " + response);
    return "";
  }

  int hexStart = response.indexOf("0x", resIdx);
  int hexEnd   = response.indexOf("\"", hexStart);
  if (hexStart == -1 || hexEnd == -1) return "";

  return response.substring(hexStart + 2, hexEnd);
}

bool checkUserRegistered(const String &userUid, bool &isReg) {
  String hexData = performEthCall(buildOneStringPayload(SEL_REG_USERS, userUid));
  if (hexData.length() < 64) return false;

  isReg = (hexData.charAt(63) == '1');
  return true;
}

// Decodes AssetTrackerV2 struct: (bool isRegistered, bool isCheckedOut, uint64 timestamp, string currentUserUid)
bool getAssetState(const String &assetUid, bool &isReg, bool &isCheckedOut, String &currentUserUid) {
  String hexData = performEthCall(buildOneStringPayload(SEL_ASSETS, assetUid));
  if (hexData.length() < 256) return false; // 4 static head words (4 x 64 hex chars)

  isReg          = (hexData.charAt(63) == '1');  // Word 0: isRegistered
  isCheckedOut   = (hexData.charAt(127) == '1'); // Word 1: isCheckedOut
  currentUserUid = "";

  // Word 3 (chars 192..255): byte offset to currentUserUid string
  unsigned long userOffsetBytes = strtoul(hexData.substring(248, 256).c_str(), NULL, 16);
  if (userOffsetBytes < 4096) {
    unsigned long lenHexPos = userOffsetBytes * 2;
    if (lenHexPos + 64 <= hexData.length()) {
      unsigned long strLen     = strtoul(hexData.substring(lenHexPos + 56, lenHexPos + 64).c_str(), NULL, 16);
      unsigned long dataHexPos = lenHexPos + 64;

      if (dataHexPos + (strLen * 2) <= hexData.length()) {
        for (unsigned long i = 0; i < strLen; i++) {
          String byteHex = hexData.substring(dataHexPos + (i * 2), dataHexPos + (i * 2) + 2);
          currentUserUid += static_cast<char>(strtoul(byteHex.c_str(), NULL, 16));
        }
      }
    }
  }

  currentUserUid.trim();
  currentUserUid.toUpperCase();
  return true;
}

String extractTxHash(const String &jsonRes) {
  int resIdx = jsonRes.indexOf("\"result\"");
  if (resIdx == -1) return "";
  int hashStart = jsonRes.indexOf("0x", resIdx);
  int hashEnd   = jsonRes.indexOf("\"", hashStart);
  if (hashStart == -1 || hashEnd == -1) return "";
  return jsonRes.substring(hashStart, hashEnd);
}

unsigned long waitForConfirmation(const String &txHash) {
  unsigned long start = millis();
  WiFiClientSecure secClient;
  secClient.setInsecure();

  while (millis() - start < CONFIRM_TIMEOUT_MS) {
    HTTPClient http;
    http.begin(secClient, RPC_URL);
    http.addHeader("Content-Type", "application/json");

    String body = "{\"jsonrpc\":\"2.0\",\"method\":\"eth_getTransactionReceipt\",\"params\":[\""
                  + txHash + "\"],\"id\":2}";
    if (http.POST(body) == 200) {
      String resp = http.getString();
      http.end();
      if (resp.indexOf("\"blockNumber\"") != -1) {
        return millis() - start;
      }
    } else {
      http.end();
    }
    delay(CONFIRM_POLL_MS);
  }
  return 0; // Timed out before block inclusion
}

bool broadcastTx(const String &payload, const String &actionLabel) {
  Web3JBC web3(SEPOLIA_CHAIN_ID, RPC_HOST);
  Web3JBCContract contract(&web3, CONTRACT_ADDRESS);
  contract.SetPrivateKey(PRIVATE_KEY);

  unsigned long tNonceStart = millis();
  uint32_t nonceVal         = static_cast<uint32_t>(web3.eth_getTransactionCount(WALLET_ADDRESS));
  unsigned long nonceMs     = millis() - tNonceStart;

  Serial.print("Fetched Nonce: ");
  Serial.println(nonceVal);
  showOLED(actionLabel, "Signing WEB3 TX...", "Nonce: " + String(nonceVal));

  unsigned long tSendStart = millis();
  uint256_t weiValue       = 0;
  String result            = contract.SendTransaction(
                               nonceVal,
                               GAS_PRICE_WEI,
                               GAS_LIMIT,
                               String(CONTRACT_ADDRESS),
                               weiValue,
                               payload
                             );
  unsigned long signSendMs = millis() - tSendStart;

  Serial.print("TX Response: ");
  Serial.println(result);

  String txHash = extractTxHash(result);
  if (result.indexOf("\"error\"") == -1 && txHash.length() == 66) {
    showOLED("TX SENT OK!", actionLabel, "Waiting block", "confirmation...");
    unsigned long confirmMs = waitForConfirmation(txHash);
    unsigned long totalMs   = lastWifiMs + lastReadMs + nonceMs + signSendMs + confirmMs;

#if ENABLE_BENCHMARK_LOG
    Serial.print("CSV_BENCH,");
    Serial.print(actionLabel); Serial.print(",");
    Serial.print(lastWifiMs);  Serial.print(",");
    Serial.print(lastReadMs);  Serial.print(",");
    Serial.print(nonceMs);     Serial.print(",");
    Serial.print(signSendMs);  Serial.print(",");
    Serial.print(confirmMs);   Serial.print(",");
    Serial.print(totalMs);     Serial.print(",");
    Serial.println(txHash);
#endif

    showOLED("CONFIRMED!", actionLabel, "Confirm: " + String(confirmMs / 1000.0, 1) + "s");
    delay(2000);
    return true;
  }

  showOLED("TX FAILED!", actionLabel, "Check Serial");
  delay(3000);
  return false;
}

// ==========================================
// 8. ROLE WORKFLOWS (ADMIN & USER)
// ==========================================
void handleAdminMode() {
  bool regUserMode = false; // Default mode: Register Asset
  btnPressedFlag   = false;

  auto drawAdminScreen = [&]() {
    showOLED(
      "ADMIN MODE",
      regUserMode ? "> REG USER" : "> REG ASSET",
      "BTN: Switch Mode",
      "Tap new tag..."
    );
  };

  drawAdminScreen();
  delay(CARD_LIFT_DELAY_MS);

  unsigned long lastActivity = millis();
  while (millis() - lastActivity < ADMIN_TIMEOUT_MS) {
    if (btnPressedFlag) {
      btnPressedFlag = false;
      regUserMode    = !regUserMode;
      lastActivity   = millis();
      drawAdminScreen();
      Serial.println(regUserMode ? "Admin mode -> REG USER" : "Admin mode -> REG ASSET");
    }

    uint8_t uid[7];
    uint8_t uidLen = 0;
    if (!nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLen, 250)) {
      continue;
    }

    String newUid = formatUid(uid, uidLen);
    if (newUid == ADMIN_UID) {
      delay(300);
      continue; // Ignore accidental re-scan of Admin card
    }

    Serial.println("Admin scanned target UID: " + newUid);
    if (!connectWiFi()) {
      disconnectWiFiAndRestoreNFC();
      return;
    }

    if (regUserMode) {
      bool alreadyUser = false;
      if (!checkUserRegistered(newUid, alreadyUser)) {
        showOLED("RPC READ ERROR", "Try again");
        delay(2500);
      } else if (alreadyUser) {
        showOLED("ALREADY REG", "User exists:", newUid);
        delay(2500);
      } else {
        broadcastTx(buildOneStringPayload(SEL_REGISTER_USER, newUid), "REG USER");
      }
    } else {
      bool alreadyAsset = false, dummyOut = false;
      String dummyHolder = "";
      if (!getAssetState(newUid, alreadyAsset, dummyOut, dummyHolder)) {
        showOLED("RPC READ ERROR", "Try again");
        delay(2500);
      } else if (alreadyAsset) {
        showOLED("ALREADY REG", "Asset exists:", newUid);
        delay(2500);
      } else {
        broadcastTx(buildOneStringPayload(SEL_REGISTER_ASSET, newUid), "REG ASSET");
      }
    }

    disconnectWiFiAndRestoreNFC();
    return;
  }

  showOLED("ADMIN TIMEOUT", "Back to READY");
  delay(1500);
}

void handleUserFlow(const String &userUid) {
  // Phase 1: Validate User Card on-chain
  if (!connectWiFi()) {
    disconnectWiFiAndRestoreNFC();
    return;
  }

  showOLED("Verifying User", userUid);
  bool isUser = false;
  if (!checkUserRegistered(userUid, isUser)) {
    showOLED("RPC READ ERROR", "Try again");
    delay(2500);
    disconnectWiFiAndRestoreNFC();
    return;
  }

  if (!isUser) {
    Serial.println("Unregistered card tapped first: " + userUid);
    showOLED("ACCESS DENIED", "Unregistered", "Tap User Card", "first!");
    delay(2500);
    disconnectWiFiAndRestoreNFC();
    return;
  }

  // Disable Wi-Fi before polling PN532 to prevent RF interference
  disconnectWiFiAndRestoreNFC();

  // Phase 2: Wait for Asset Tag scan
  showOLED("USER VERIFIED", userUid, "Tap Asset Tag", "(15s timeout)");
  delay(CARD_LIFT_DELAY_MS);

  String assetUid        = "";
  unsigned long waitStart = millis();
  while (millis() - waitStart < ASSET_SCAN_TIMEOUT_MS) {
    uint8_t uid[7];
    uint8_t uidLen = 0;
    if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLen, 300)) {
      String scanned = formatUid(uid, uidLen);
      if (scanned == userUid || scanned == ADMIN_UID) {
        delay(300);
        continue;
      }
      assetUid = scanned;
      break;
    }
  }

  if (assetUid.length() == 0) {
    showOLED("SCAN TIMEOUT", "No Asset Tag", "detected");
    delay(1500);
    return;
  }

  Serial.println("User " + userUid + " tapped Asset " + assetUid);

  // Phase 3: Read Asset state and enforce borrower ownership lock
  if (!connectWiFi()) {
    disconnectWiFiAndRestoreNFC();
    return;
  }

  showOLED("Checking Asset", assetUid);
  bool isAssetReg = false, isCheckedOut = false;
  String currentHolder = "";

  if (!getAssetState(assetUid, isAssetReg, isCheckedOut, currentHolder)) {
    showOLED("RPC READ ERROR", "Try again");
    delay(2500);
    disconnectWiFiAndRestoreNFC();
    return;
  }

  if (!isAssetReg) {
    showOLED("UNKNOWN ASSET", assetUid, "Admin must", "register first");
    delay(2500);
    disconnectWiFiAndRestoreNFC();
    return;
  }

  if (!isCheckedOut) {
    broadcastTx(buildTwoStringPayload(SEL_CHECKOUT_ASSET, assetUid, userUid), "CHECK OUT");
  } else if (currentHolder == userUid) {
    broadcastTx(buildTwoStringPayload(SEL_CHECKIN_ASSET, assetUid, userUid), "CHECK IN");
  } else {
    Serial.println("BLOCKED: Asset held by " + currentHolder + ", attempted by " + userUid);
    showOLED("ACCESS DENIED!", "Held by user:", currentHolder, "Cannot check in");
    delay(3000);
  }

  disconnectWiFiAndRestoreNFC();
}

// ==========================================
// 9. SETUP & MAIN LOOP
// ==========================================
void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(1000);
  Serial.println("System booting...");

  // Keep Wi-Fi powered off during idle scanning to protect PN532 RF sensitivity
  WiFi.mode(WIFI_OFF);

  // Initialize single Admin mode toggle button
  pinMode(PIN_BTN_MODE, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_BTN_MODE), onModeButtonPress, FALLING);

  // Initialize SSD1306 OLED (I2C)
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR)) {
    Serial.println("SSD1306 OLED init failed!");
    while (true) delay(100);
  }

  // Initialize PN532 RFID Reader (SPI)
  nfc.begin();
  uint32_t versiondata = nfc.getFirmwareVersion();
  if (!versiondata) {
    Serial.println("PN532 SPI Error!");
    showOLED("PN532 SPI Error!", "Check wiring");
    while (true) delay(100);
  }

  Serial.print("Found chip PN5"); Serial.println((versiondata >> 24) & 0xFF, HEX);
  Serial.print("Firmware ver. "); Serial.print((versiondata >> 16) & 0xFF, DEC);
  Serial.print('.'); Serial.println((versiondata >> 8) & 0xFF, DEC);

  if (!nfc.SAMConfig()) {
    Serial.println("SAMConfig FAILED!");
  }

#if ENABLE_BENCHMARK_LOG
  Serial.println("CSV_BENCH,Action,WiFi_ms,Read_ms,Nonce_ms,SignSend_ms,Confirm_ms,Total_ms,TxHash");
#endif

  resetDisplay();
  Serial.println("System READY.");
}

void loop() {
  uint8_t uid[7] = {0};
  uint8_t uidLength = 0;

  if (!nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength)) {
    return;
  }

  String uidString = formatUid(uid, uidLength);
  Serial.println("Scanned UID: " + uidString);

  if (uidString == ADMIN_UID) {
    handleAdminMode();
  } else {
    handleUserFlow(uidString);
  }

  resetDisplay();
  delay(1000);
}
