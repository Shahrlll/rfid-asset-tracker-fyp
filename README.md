# RFID-to-Ethereum Blockchain Asset Tracking System

An IoT-enabled laboratory asset tracking prototype combining an **ESP32-S3** edge node, **PN532** RFID/NFC reader, **Ethereum Sepolia** smart contract (`AssetTrackerV2`), and a serverless **GitHub Pages** monitoring dashboard.

> **Live Dashboard:** `https://shahrlll.github.io/rfid-asset-tracker-fyp/`  
> **Smart Contract (Sepolia):** [`0xdA8EaBeAb97f5d7e5faf9A29194Cc1ffdd3C20eA`](https://sepolia.etherscan.io/address/0xdA8EaBeAb97f5d7e5faf9A29194Cc1ffdd3C20eA)

---

## Key Features

* **Single-Button Admin Provisioning:** Tapping the Master Admin card enters Admin Mode, where a single interrupt-driven push button on `GPIO 4` toggles between **Register Asset** (`REG ASSET`) and **Register User** (`REG USER`).
* **Two-Tap Auto Check-Out / Check-In:** Authorized users tap their RFID/matrix card followed by an asset tag; the ESP32-S3 queries live on-chain state via read-only `eth_call` and automatically broadcasts `checkoutAsset` or `checkinAsset`.
* **Defense-in-Depth Borrower Lock:** Only the active borrower can check an asset back in. Unauthorized check-in attempts are blocked **at the edge** (0 gas spent) and independently enforced **on-chain** (`require` revert).
* **EIP-8037 Storage Optimization (`AssetTrackerV2`):** Packs asset metadata into a single 32-byte storage slot and keeps the borrower UID slot permanently warm, cutting operational check-out gas by **81.26%–85.09%**.
* **Serverless Live Dashboard & Gas Exporter:** Single-file `index.html` powered by `ethers.js v6` with 15-second auto-refresh, searchable inventory, Etherscan transaction proofs, and one-click CSV gas receipt export.

---

## System Architecture

```text
+-----------------------------------+        HTTPS JSON-RPC        +-----------------------------------+
|         ESP32-S3 Edge Node        |  (eth_call & signed ECDSA)   |     Ethereum Sepolia Testnet      |
|-----------------------------------| ---------------------------> |-----------------------------------|
| - PN532 RFID Reader (SPI)         |                              | - AssetTrackerV2.sol              |
| - SSD1306 128x64 OLED (I2C)       | <--- Transaction Receipt --- | - 2-Slot Packed Asset Storage     |
| - Mode Toggle Button (GPIO 4)     |        & Block Confirm       | - Borrower Ownership Enforcement  |
| - RF-Isolated Wi-Fi Radio Control |                              | - Immutable Audit Event Logs      |
+-----------------------------------+                              +-----------------------------------+
                                                                                     |
                                                                          ethers.js v6 (Read-Only)
                                                                                     v
                                                                   +-----------------------------------+
                                                                   |     GitHub Pages Web Dashboard    |
                                                                   |-----------------------------------|
                                                                   | - Live Inventory & KPI Summary    |
                                                                   | - Immutable Audit Trail + Proofs  |
                                                                   | - One-Click Gas Benchmark CSV     |
                                                                   +-----------------------------------+
```

---

## Hardware Wiring (ESP32-S3)

| Module                    | Module Pin             | ESP32-S3 Pin     | Interface / Notes                         |
| :-----------------------: | :--------------------: | :--------------: | :--------------------------------------:  |
| **SSD1306 OLED (128×64)** | `SDA`                  | `GPIO 8`         | I2C (`0x3C`)                              |
| **SSD1306 OLED (128×64)** | `SCL`                  | `GPIO 9`         | I2C (`0x3C`)                              |
| **PN532 RFID Reader**     | `SS / CS`              | `GPIO 10`        | SPI (set module switches to SPI mode)     |
| **PN532 RFID Reader**     | `MOSI`                 | `GPIO 11`        | SPI                                       |
| **PN532 RFID Reader**     | `SCK`                  | `GPIO 12`        | SPI                                       |
| **PN532 RFID Reader**     | `MISO`                 | `GPIO 13`        | SPI                                       |
| **Admin Mode Button**     | Leg A / Diagonal Leg B | `GPIO 4` / `GND` | Internal `INPUT_PULLUP`, falling-edge ISR |

*Note: Wi-Fi is kept powered off (`WIFI_OFF`) while scanning RFID tags and re-enabled only during blockchain reads/writes to prevent 2.4 GHz RF interference with the PN532 reader.*

---

## Repository Structure

```text
.
├── index.html                        # Live GitHub Pages dashboard (ethers.js v6)
├── README.md                         # Project documentation and benchmark results
├── .gitignore                        # Excludes local credentials (secrets.h)
├── contracts/
│   └── AssetTrackerV2.sol            # NatSpec-documented, gas-optimized smart contract
└── firmware/
    └── FYPArduinoCode/
        ├── FYPArduinoCode.ino        # ESP32-S3 firmware with benchmark telemetry
        └── secrets.example.h         # Sanitized credential template
```

---

## Quantitative Benchmarks (Ethereum Sepolia)

All trials were executed on the live Ethereum Sepolia Testnet (`Chain ID: 11155111`) at a fixed `5 Gwei` gas price with **100% transaction success rate** across V1 (`n = 10`) and V2 (`n = 12`).

### 1. Gas Optimization: V1 vs. V2 (Post-EIP-8037)

| Operation                              | V1 Gas Used                    | V2 Gas Used                  | Gas Saved     | Reduction    |
| :------------------------------------: | :----------------------------: | :--------------------------: | :-----------: | :----------: |
| `registerAsset`                        | 355,966                        | 240,441                      | 115,525       | **- 32.45%** |
| `registerUser`                         | 129,950                        | 129,362                      | 588           | **-0.45%**   |
| `checkoutAsset` (New Borrower)         | 261,018                        | 48,911                       | 212,107       | **-81.26%**  |
| `checkoutAsset` (Same Borrower)        | 261,018                        | 38,911                       | 222,107       | **-85.09%**  |
| `checkinAsset`                         | 52,960                         | 38,979                       | 13,981        | **-26.40%**  |
| **5-Cycle Total (10 Operational Txs)** | **1,569,890** (`0.007849 ETH`) | **399,450** (`0.001997 ETH`) | **1,170,440** | **-74.56%**  |

### 2. End-to-End Latency Breakdown (`AssetTrackerV2`, n = 10 Check-Out / Check-In)

| Pipeline Stage                 | Mean (ms)    | Median (ms)  | Min (ms)   | Max (ms)   | Share of Total |
| :----------------------------: | :----------: | :----------: | :--------: | :--------: | :------------: |
| Wi-Fi Connect                  | 2,553.0      | 2,503.0      | 2,503      | 3,003      | 17.9%          |
| RPC State Read (`eth_call`)    | 1,190.3      | 940.5        | 759        | 2,364      | 8.3%           |
| Nonce Fetch                    | 867.3        | 813.0        | 756        | 1,116      | 6.1%           |
| ECDSA Sign & Broadcast         | 1,866.0      | 1,862.5      | 1,761      | 2,093      | 13.0%          |
| **Subtotal: Edge + Broadcast** | **6,476.6**  | **6,297.5**  | **5,981**  | **7,745**  | **45.3%**      |
| Sepolia Block Confirmation     | 7,828.1      | 6,610.0      | 3,593      | 14,960     | 54.7%          |
| **Total End-to-End**           | **14,304.7** | **13,333.0** | **10,692** | **21,052** | **100.0%**     |

### 3. Security & Negative Test Verification

| Test Case                                | Protection Layer                         | Result                     | On-Chain Gas Spent |
| :--------------------------------------: | :--------------------------------------: | :------------------------: | :----------------: |
| Unregistered card tapped first           | ESP32 `registeredUsers` `eth_call`       | Blocked (`ACCESS DENIED`)  | 0                  |
| Duplicate asset/user registration        | ESP32 `assets` / `registeredUsers` check | Blocked (`ALREADY REG`)    | 0                  |
| Unauthorized borrower check-in (Scanner) | ESP32 `currentUserUid` verification      | Blocked (`ACCESS DENIED!`) | 0                  |
| Direct contract bypass (Remix)           | Smart contract `require` guard           | EVM Reverted               | State unchanged    |

---

## Setup & Deployment

### 1. Deploy the Smart Contract
1. Open `contracts/AssetTrackerV2.sol` in [Remix IDE](https://remix.ethereum.org/) and compile with Solidity `^0.8.0`.
2. Deploy to **Sepolia Testnet** via MetaMask and note the deployed contract address and deployment block number from Sepolia Etherscan.

### 2. Flash the ESP32-S3 Firmware
1. Open `firmware/FYPArduinoCode/FYPArduinoCode.ino` in Arduino IDE with ESP32 board support and the required libraries (`Adafruit_PN532`, `Adafruit_SSD1306`, `Adafruit_GFX`, `Web3JBC`, `ArduinoJson`, `Crypto`).
2. Duplicate `secrets.example.h` as `secrets.h` in the same folder and fill in your 2.4 GHz Wi-Fi credentials, deployed `CONTRACT_ADDRESS`, Sepolia wallet `PRIVATE_KEY` (64 hex chars, no `0x`), `WALLET_ADDRESS`, and `ADMIN_UID`.
3. Upload to the ESP32-S3 and open the Serial Monitor at `115200` baud. *(Set `#define ENABLE_BENCHMARK_LOG 0` to silence `CSV_BENCH` output during live demos.)*

### 3. Configure the Web Dashboard
1. Update `CONFIG.contractAddress`, `CONFIG.deployBlock`, `ASSET_NAMES`, and `USER_NAMES` inside `index.html`.
2. Open `index.html` locally in any modern browser or enable **GitHub Pages** (`Settings → Pages → main / root`) for HTTPS access.

---

## Security Notice

Never commit `firmware/FYPArduinoCode/secrets.h` or expose real wallet private keys and Wi-Fi passwords in public repositories. Always use a dedicated testnet wallet funded only with Sepolia test ETH.
