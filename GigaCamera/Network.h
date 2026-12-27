#pragma once
#include <WiFi.h>
#include <mbed.h>
#include "config.h"

namespace network {
struct Report {
  const char *phase = nullptr;
  uint32_t phaseStart = 0;
  bool beginReturned = false;
  bool firmwareReady = false;
  uint32_t attempt = 0, started = 0, elapsed = 0;
  int result = -1, status = WL_IDLE_STATUS;
  char ip[16] = {};
  long rssi = 0;
};

static rtos::Mutex guard;
static rtos::EventFlags requests;
static Report shared;
static bool running = false;

// Only copy plain data under the lock. No radio, display or serial calls.
inline void publish(const Report &report) {
  guard.lock();
  shared = report;
  guard.unlock();
}

inline Report snapshot() {
  guard.lock();
  Report copy = shared;
  guard.unlock();
  return copy;
}

inline const char *statusName(int code) {
  switch (code) {
    case WL_CONNECTED: return "connected";
    case WL_CONNECT_FAILED: return "join failed";
    case WL_CONNECTION_LOST: return "link lost";
    case WL_NO_SSID_AVAIL: return "SSID unavailable";
    case WL_NO_MODULE: return "no module";
    case WL_DISCONNECTED: return "disconnected";
    case WL_IDLE_STATUS: return "idle";
    default: return "unknown";
  }
}

inline void entering(Report &r, const char *phase) {
  r.phase = phase;
  r.phaseStart = millis();
  publish(r);
}

inline bool directJoin() {
  return directWpa2 && SECRET_PASS[0];
}

inline void worker() {
  Report report;
  bool join = true;
  // Core 4.6.0 copies the complete SSID field when a join succeeds.
  char ssid[33] = {};
  snprintf(ssid, sizeof ssid, "%s", SECRET_SSID);
  for (;;) {
    if (join && WiFi.status() != WL_CONNECTED) {
      ++report.attempt;
      report.beginReturned = false;
      report.ip[0] = 0;
      if (!report.firmwareReady) {
        entering(report, "firmware check");
        // The GIGA core checks for its radio firmware on QSPI here.
        // A mount/file error can stop inside the core without returning.
        const char *version = WiFi.firmwareVersion();
        report.firmwareReady = version && *version && strcmp(version, "v0.0.0") != 0;
      }
      WiFi.setTimeout(10000);  // Driver connect timeout, not a watchdog.
      report.started = millis();
      entering(report, directJoin() ? "direct begin" : "auto begin");
      report.result = directJoin() ? WiFi.begin(ssid, SECRET_PASS, ENC_TYPE_WPA2)
                                   : WiFi.begin(ssid, SECRET_PASS);
      report.elapsed = millis() - report.started;
      report.beginReturned = true;
    }
    report.status = WiFi.status();
    if (report.status == WL_CONNECTED) {
      entering(report, "localIP");
      IPAddress ip = WiFi.localIP();
      snprintf(report.ip, sizeof report.ip, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
      entering(report, "RSSI");
      report.rssi = WiFi.RSSI();
    } else {
      report.ip[0] = 0;
    }
    report.phase = nullptr;
    publish(report);
    join = requests.wait_any_for(1, std::chrono::seconds(5)) == 1;
  }
}

// Called exclusively on the Arduino thread.
inline void show(bool force = false, bool retry = false) {
  static char previous[44] = {};
  static uint32_t lastAttempt = 0;
  static int lastStatus = -1;
  if (!running) {
    if (force || retry) Serial.println("Wi-Fi worker inactive");
    return;
  }
  Report r = snapshot();
  if (retry) {
    if (r.phase || !r.attempt) Serial.println("Wi-Fi worker busy");
    else if (r.status == WL_CONNECTED) Serial.println("Wi-Fi already connected");
    else {
      requests.set(1);
      Serial.println("Wi-Fi retry requested");
    }
  }
  char label[44];
  if (!r.attempt) {
    strcpy(label, "Wi-Fi starting");
  } else if (r.phase) {
    unsigned long seconds = (uint32_t(millis()) - r.phaseStart) / 1000;
    if (lastAttempt == r.attempt && seconds == 0 && !force) return;
    snprintf(label, sizeof label, "Wi-Fi %s #%lu %lus%s", r.phase,
             (unsigned long)r.attempt, seconds, seconds >= 15 ? " pending" : "");
  } else if (r.status == WL_CONNECTED) {
    snprintf(label, sizeof label, "Wi-Fi %s  %ld dBm", r.ip, r.rssi);
  } else {
    snprintf(label, sizeof label, "Wi-Fi %s (%d) - w retry", statusName(r.status), r.status);
  }
  if (force || strcmp(previous, label)) {
    lineAt(56, label);
    strcpy(previous, label);
  }
  if (force || (r.beginReturned && lastAttempt != r.attempt)) {
    Serial.println(r.firmwareReady ? "Radio firmware file found" : "Radio firmware unconfirmed");
    if (r.ip[0]) {
      Serial.print("Last IP: ");
      Serial.println(r.ip);
    }
  }
  if (r.beginReturned && (force || lastAttempt != r.attempt || lastStatus != r.status)) {
    char msg[128];
    snprintf(msg, sizeof msg, "Wi-Fi #%lu begin=%d (%s) after %lu ms, status=%d (%s)",
             (unsigned long)r.attempt, r.result, statusName(r.result),
             (unsigned long)r.elapsed, r.status, statusName(r.status));
    Serial.println(msg);
    lastAttempt = r.attempt;
    lastStatus = r.status;
  }
}

inline void configReport() {
  Serial.println(directJoin() ? "Wi-Fi direct WPA2, driver timeout 10s" : "Wi-Fi automatic security, driver timeout 10s");
  Serial.print("Wi-Fi arduino_secrets.h: ");
  Serial.print(secretsPresent ? "found" : "missing");
  Serial.print(SECRET_SSID[0] ? ", SSID set" : ", SSID empty");
  Serial.println(SECRET_PASS[0] ? ", password set" : ", password empty");
}

inline void start() {
  configReport();
  if (!SECRET_SSID[0]) {
    lineAt(56, "Wi-Fi disabled");
    return;
  }
  if (strlen(SECRET_SSID) > 32) {
    lineAt(56, "Wi-Fi SSID exceeds 32 bytes");
    return;
  }
  static rtos::Thread thread(osPriorityBelowNormal, 8192, nullptr, "wifi");
  running = thread.start(worker) == osOK;
  lineAt(56, running ? "Wi-Fi starting" : "Wi-Fi thread start failed");
}
} // namespace network
