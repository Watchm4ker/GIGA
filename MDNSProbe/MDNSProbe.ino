// GIGA R1 WiFi, M7, Arduino Mbed OS Giga Boards 4.6.0, ArduinoMDNS 1.0.1.
// Standalone LAN test. No camera, display or USB host initialization.
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ArduinoMDNS.h>
#include <mbed.h>
#include <atomic>

#if __has_include("arduino_secrets.h")
#include "arduino_secrets.h"
#else
#define SECRET_SSID ""
#define SECRET_PASS ""
#endif

constexpr char hostLabel[] = "giga-camera";  // ArduinoMDNS appends .local
constexpr char service[] = "GIGA Camera Test._http";
constexpr uint16_t port = 80;

class ProbeUDP : public WiFiUDP {
 public:
  unsigned rx = 0, tx = 0, errors = 0;
  int parsePacket() override {
    int n = WiFiUDP::parsePacket();
    // GIGA 4.6.0 truncates UDP receives at the buffer size. Drop
    // possibly truncated datagrams and packets shorter than a DNS header.
    if (n == 0) return 0;
    if (n < 12 || n >= WIFI_UDP_BUFFER_SIZE) {
      ++errors;
      return 0;
    }
    ++rx;
    return n;
  }
  int endPacket() override {
    int sent = WiFiUDP::endPacket();
    if (sent > 0) ++tx;
    else ++errors;
    return sent;
  }
};

static ProbeUDP udp;
static MDNS responder(udp);
static TCPSocket server;
static rtos::Thread worker(osPriorityNormal, 12288, nullptr, "mdns-probe");
static std::atomic<const char *> phase{"starting"};
static std::atomic<bool> requested{false};
static IPAddress ip;
static unsigned served = 0;
static bool multicastOK = false, serviceOK = false;

void statusReport() {
  char msg[180];
  snprintf(msg, sizeof msg,
           "IP %u.%u.%u.%u | multicast %s | service %s | UDP rx=%u tx=%u errors=%u | HTTP=%u",
           ip[0], ip[1], ip[2], ip[3], multicastOK ? "joined" : "failed",
           serviceOK ? "registered" : "failed", udp.rx, udp.tx, udp.errors, served);
  Serial.println(msg);
  Serial.print("Open http://"); Serial.print(ip); Serial.println("/");
  Serial.print("Then http://"); Serial.print(hostLabel); Serial.println(".local/");
}

// Accept at most one client at a time. Bound header size and client lifetime
// so a partial browser request cannot indefinitely delay multicast handling.
void pollHttp() {
  static TCPSocket *peer = nullptr;
  static uint32_t started, tail;
  static unsigned bytes;
  if (!peer) {
    nsapi_error_t err;
    peer = server.accept(&err);
    if (!peer) return;
    peer->set_blocking(false);
    started = millis();
    bytes = tail = 0;
  }
  char buf[256];
  int got = peer->recv(buf, sizeof buf);
  for (int i = 0; i < got; ++i) {
    tail = (tail << 8) | uint8_t(buf[i]);
    if (tail == 0x0d0a0d0a) break;
  }
  if (got > 0) bytes += got;
  if (tail == 0x0d0a0d0a) {
    int len = snprintf(buf, sizeof buf,
        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\n"
        "Connection: close\r\n\r\nGIGA mDNS probe\r\n%s.local\r\nIP %u.%u.%u.%u\r\n"
        "Uptime %lu s\r\n", hostLabel, ip[0], ip[1], ip[2], ip[3],
        (unsigned long)(millis() / 1000));
    peer->set_timeout(200);
    if (len > 0 && size_t(len) < sizeof buf && peer->send(buf, len) == len) {
      ++served;
      Serial.println("HTTP test page sent");
    }
  } else if ((got > 0 || got == NSAPI_ERROR_WOULD_BLOCK) &&
             bytes < 4096 && millis() - started < 2000) {
    return;
  }
  // Mbed close() destroys sockets returned by accept().
  TCPSocket *closing = peer;
  peer = nullptr;
  nsapi_error_t result = closing->close();
  if (result == NSAPI_ERROR_OK) {
    Serial.println("HTTP client closed");
  } else {
    Serial.print("HTTP close error ");
    Serial.println(result);
  }
}

void runProbe() {
  static WiFiAccessPoint aps[64];
  char ssid[33] = {};
  strcpy(ssid, SECRET_SSID);
  phase = "scanning";
  WiFiInterface *station = WiFiInterface::get_default_instance();
  if (!station) { phase = "no Wi-Fi interface"; return; }
  int count = station->scan(aps, 64);
  int matches = 0;
  for (int i = 0; i < count && i < 64; ++i)
    if (strcmp(ssid, aps[i].get_ssid()) == 0) ++matches;
  Serial.print("Scan result "); Serial.print(count);
  Serial.print(", matching entries "); Serial.println(matches);
  phase = "joining WPA2";
  WiFi.setTimeout(10000);
  int result = WiFi.begin(ssid, SECRET_PASS, ENC_TYPE_WPA2);
  Serial.print("Wi-Fi status "); Serial.println(result);
  if (result != WL_CONNECTED) { phase = "join failed, reset to retry"; return; }
  phase = "waiting for IPv4";
  uint32_t start = millis();
  do {
    ip = WiFi.localIP();
    if (ip[0]) break;
    delay(100);
  } while (millis() - start < 10000);
  if (!ip[0]) { phase = "no IPv4, reset to retry"; return; }

  phase = "starting HTTP";
  int err = server.open(WiFi.getNetwork());
  if (!err) err = server.bind(port);
  if (!err) err = server.listen(2);
  if (err) {
    Serial.print("HTTP socket error "); Serial.println(err);
    phase = "HTTP unavailable, reset to retry";
    return;
  }
  server.set_blocking(false);
  phase = "starting mDNS";
  multicastOK = responder.begin(ip, hostLabel) == 1;
  if (multicastOK) {
    serviceOK = responder.addServiceRecord(service, port, MDNSServiceTCP, nullptr) == 1;
  }
  phase = "serving";
  statusReport();
  uint32_t checked = millis(), reported = checked;
  for (;;) {
    if (millis() - checked >= 2000) {
      checked = millis();
      if (WiFi.status() != WL_CONNECTED || !(WiFi.localIP() == ip)) {
        udp.stop();
        server.close();
        phase = "link lost or IP changed, reset to retry";
        return;
      }
    }
    if (multicastOK) responder.run();
    pollHttp();
    if (requested.exchange(false) || millis() - reported >= 30000) {
      reported = millis();
      statusReport();
    }
    delay(5);
  }
}

void setup() {
  Serial.begin(115200);
  if (!SECRET_SSID[0] || strlen(SECRET_SSID) > 32 ||
      strlen(SECRET_PASS) < 8 || strlen(SECRET_PASS) > 63) {
    phase = "check arduino_secrets.h (WPA2 Personal)";
  } else if (worker.start(runProbe) != osOK) {
    phase = "worker start failed";
  }
}

void loop() {
  static const char *previous = nullptr;
  static uint32_t last;
  const char *current = phase.load();
  bool query = Serial.read() == 'n';
  if (query || previous != current || (strcmp(current, "serving") && millis() - last >= 5000)) {
    previous = current;
    last = millis();
    Serial.print("MDNSProbe / "); Serial.println(current);
    if (query) requested = true;
  }
  delay(20);
}
