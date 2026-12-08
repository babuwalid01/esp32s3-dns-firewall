# ESP32-S3 DNS Firewall

A lightweight, self-hosted DNS firewall and local network filter built for the **ESP32-S3** in C++. It combines DNS-level domain filtering, a web dashboard, captive portal support, time/night-mode controls, and optional hardware indicators/inputs while keeping custom blocklists easy for anyone to configure directly in code.

---

## Key Features

- **DNS-Level Domain Filtering:** Intercepts and filters DNS queries on the local network before connections are established.
- **Code-Embedded Custom Blocklist:** Designed so users can define and maintain their own domain blocklist directly inside the C++ source code without relying on external text files on storage media.
- **Web Dashboard & Captive Portal:** Provides local browser access for monitoring status, managing settings, and guiding connected clients.
- **Time & Night Mode Controls:** Supports scheduled/time-based behavior (such as midnight/night mode pins) for flexible network control.
- **Optional Hardware Support:** Works cleanly even without extra display or button hardware, while supporting optional status LEDs, audio feedback, OLED displays, and physical buttons.

---

## Advantages & Limitations

### Advantages
- **Self-Contained & Fast:** Runs locally on ESP32-S3 without requiring cloud dependencies or external `.txt` blocklist parsing at runtime.
- **Flexible Hardware Footprint:** Operates without mandatory external displays or physical buttons, making deployment compact and low-cost.
- **Easy Customization:** Clear code structure allows users to add their own domains, timing rules, and GPIO assignments.

### Limitations
- **DNS-Only Scope:** Blocks domains at the DNS layer; it does not inspect raw IP packets, encrypted payloads, or bypass techniques such as hardcoded IPs or external DoH/DoT resolvers unless handled at the network/router level.
- **Hardware & Memory Constraints:** Large domain lists or heavy concurrent client traffic are bounded by ESP32-S3 SRAM, Wi-Fi throughput, and connection limits.
- **Local Network Trust:** Intended for home, lab, or controlled local networks rather than high-scale enterprise edge routing.

---

## Setup & Configuration

### 1. Prerequisites
- **Hardware:** ESP32-S3 development board, stable power supply, and optional peripherals (LED, buzzer/speaker, I2C OLED, push buttons).
- **Software:** Arduino IDE or PlatformIO with **ESP32-S3** board support installed, along with required Wi-Fi / Async Web / DNS libraries used by your sketch.

### 2. Configure Your Blocklist in Code
Open the main C++ source file and locate the domain blocklist section. Add the domains you want to block directly in the array/list using the comment instructions provided in the code:

```cpp
// Add your custom domains to block below (e.g., "ads.example.com", "tracker.example.net")

```

### 3. Configure Pins, Network & Schedule

* **Wi-Fi / Network:** Set your target network credentials or AP/captive portal parameters as needed.
* **GPIO & Mode Pins:** Verify your pin assignments (such as status LED, audio pin, night/midnight control pins, and optional I2C/button pins) match your physical wiring so there are no pin conflicts.
* **Time / RTC:** Ensure system time or RTC synchronization is configured accurately if using scheduled or night-mode rules.

### DHCP Reservation & DNS Configuration Notes

To help the firewall work smoothly across reboots and connected devices, we kindly recommend keeping the following practical network points in mind:

* **DHCP Address Reservation (IP Binding):** Assigning a reserved local IP address to the ESP32-S3's Wi-Fi MAC address in your router helps keep its address consistent so local clients and bookmarks always reach the same DNS node.
* **Subnet & Conflict Awareness:** Please choose a reserved IP address within your local LAN subnet that does not conflict with other active devices or router interfaces.
* **Primary & Secondary DHCP DNS Entries:** Where supported by your router's DHCP settings, pointing both primary and secondary DNS entries to the ESP32-S3's reserved IP helps standard DHCP clients use your local filter consistently rather than falling back to an unintended external resolver.
* **Client Lease Renewal:** After updating router DHCP settings, reconnecting devices or refreshing their DHCP lease helps them pick up the updated DNS configuration smoothly.
* **Router & Protocol Boundaries:** Because router menus vary and features such as manual client DNS, IPv6, encrypted DNS (DoH/DoT), or VPNs may behave differently, DHCP setup serves as a helpful foundation rather than a strict guarantee on every device.

### 4. Build & Flash

1. Select your **ESP32-S3** board and serial port.
2. Compile and upload the firmware to the board.
3. Open the Serial Monitor to verify Wi-Fi/DNS startup, IP address, and web dashboard availability.

---

## Usage

1. Connect your device to the network managed by the ESP32-S3 DNS Firewall.
2. Open the firewall's web dashboard in a browser to check status and configuration.
3. Test domain resolution to confirm blocked domains are filtered while allowed domains resolve normally.

---
## License
This project is licensed under the **Mozilla Public License 2.0 (MPL-2.0)**. See the [`LICENSE`](https://www.google.com/search?q=LICENSE) file for full license terms.
