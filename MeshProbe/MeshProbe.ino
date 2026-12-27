// Arduino GIGA R1, M7, Arduino Mbed GIGA 4.6.0.
// One trial per reset. No display, camera, drive or background worker.
#include <WiFi.h>
#include <WhdSTAInterface.h>
#include <whd_wifi_api.h>
#include "arduino_secrets.h"

constexpr unsigned capacity = 64;
WiFiAccessPoint found[capacity];
int choices[9];
int count = 0;
char ssid[33] = {};
WhdSTAInterface *station;
bool ready = false;

void showNode(int index) {
  const auto &ap = found[index];
  const uint8_t *id = ap.get_bssid();
  char line[80];
  snprintf(line, sizeof line, "  ...%02X:%02X:%02X  ch %u  %d dBm  security %d",
           id[3], id[4], id[5], ap.get_channel(), ap.get_rssi(), int(ap.get_security()));
  Serial.println(line);
}

void setup() {
  Serial.begin(115200);
  while (!Serial) delay(20);
  Serial.println("GIGA mesh probe / WPA2 Personal");
  if (!SECRET_SSID[0] || strlen(SECRET_SSID) > 32 ||
      strlen(SECRET_PASS) < 8 || strlen(SECRET_PASS) > 63) {
    Serial.println("Expected a 1-32 byte SSID and 8-63 byte WPA2 passphrase");
    return;
  }
  strcpy(ssid, SECRET_SSID);
  // GIGA 4.6.0 uses the WHD station as the default Wi-Fi interface.
  station = static_cast<WhdSTAInterface *>(WiFiInterface::get_default_instance());
  if (!station) {
    Serial.println("No station interface");
    return;
  }
  Serial.println("Scanning for configured network...");
  int n = station->scan(found, capacity);
  if (n < 0) {
    Serial.print("Scan error "); Serial.println(n);
    return;
  }
  if (n >= int(capacity)) Serial.println("Scan at capacity, some nodes may be absent");
  for (int i = 0; i < n && i < int(capacity); ++i) {
    if (strcmp(found[i].get_ssid(), ssid)) continue;
    int pos = count;
    while (pos && found[choices[pos-1]].get_rssi() < found[i].get_rssi()) {
      if (pos < 9) choices[pos] = choices[pos-1];
      --pos;
    }
    if (pos < 9) choices[pos] = i;
    if (count < 9) ++count;
  }
  for (int j = 0; j < count; ++j) {
    Serial.print(j + 1); showNode(choices[j]);
  }
  if (!count) Serial.println("No matching nodes in scan");
  Serial.println("a = Arduino join with DHCP, u = SSID link only, digit = selected node link only");
  ready = true;
}

void linkTrial(int index) {
  whd_interface_t radio = nullptr;
  if (station->wifi_get_ifp(&radio) || !radio) {
    Serial.println("Radio unavailable after scan");
    return;
  }
  whd_scan_result_t target = {};
  target.SSID.length = strlen(ssid);
  memcpy(target.SSID.value, ssid, target.SSID.length);
  target.security = WHD_SECURITY_WPA2_AES_PSK;
  target.bss_type = WHD_BSS_TYPE_INFRASTRUCTURE;
  target.band = WHD_802_11_BAND_2_4GHZ;
  const auto *key = reinterpret_cast<const uint8_t *>(SECRET_PASS);
  uint8_t length = strlen(SECRET_PASS);
  uint32_t rc;
  if (index >= 0) {
    showNode(index);
    target.channel = found[index].get_channel();
    memcpy(target.BSSID.octet, found[index].get_bssid(), 6);
    Serial.println("WHD join_specific pending");
    rc = whd_wifi_join_specific(radio, &target, key, length);
  } else {
    Serial.println("WHD SSID join pending");
    rc = whd_wifi_join(radio, &target.SSID, target.security, key, length, 10000);
  }
  Serial.print("WHD result 0x"); Serial.println(rc, HEX);
  if (rc != WHD_SUCCESS) return;
  Serial.println("Link joined, no DHCP requested");
  whd_mac_t actual = {};
  if (whd_wifi_get_bssid(radio, &actual) != WHD_SUCCESS) {
    Serial.println("Could not verify BSSID");
    return;
  }
  if (index >= 0) Serial.println(memcmp(actual.octet, target.BSSID.octet, 6)
                               ? "Different BSSID" : "Selected BSSID verified");
  for (int j = 0; j < count; ++j) {
    if (!memcmp(actual.octet, found[choices[j]].get_bssid(), 6)) {
      Serial.print("Associated node "); Serial.println(j + 1);
      return;
    }
  }
  Serial.println("Associated node outside displayed list");
}

void loop() {
  delay(20);
  if (!ready) return;
  int c = Serial.read();
  if (c != 'a' && c != 'u' && !(c >= '1' && c < '1' + count)) return;
  ready = false;
  uint32_t start = millis();
  if (c == 'a') {
    WiFi.setTimeout(10000);
    Serial.println("Arduino WiFi.begin pending");
    int result = WiFi.begin(ssid, SECRET_PASS, ENC_TYPE_WPA2);
    Serial.print("Arduino status "); Serial.println(result);
    if (result == WL_CONNECTED) {
      Serial.print("IP "); Serial.println(WiFi.localIP());
    }
  } else {
    linkTrial(c == 'u' ? -1 : choices[c - '1']);
  }
  Serial.print("Elapsed ms "); Serial.println(millis() - start);
  Serial.println("Reset for another trial");
}
