#pragma once
#include <WiFi.h>
#include <mbed.h>
#include "config.h"

namespace network {
struct Report {
  const char *phase = nullptr;
  uint32_t phaseStart = 0;
  bool beginReturned = false;
  bool scanned = false;
  int scanCount = 0, matches = 0, strongest = -128;
  uint32_t scanMs = 0;
  uint32_t attempt = 0, started = 0, elapsed = 0;
  int result = -1, status = WL_IDLE_STATUS;
  char ip[16] = {};
  long rssi = 0;
};

static rtos::Mutex guard;
static rtos::EventFlags requests;
static Report shared;
static bool running = false;
// Written and read only by the Arduino thread. Keep the initial outcome
// available to a Serial Monitor attached after the display has started.
static const char *inactive = "Wi-Fi disabled";
static char bootReport[96] = {};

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

// MeshProbe's successful Arduino trial scanned before calling begin.
// Keep the scan buffer off the worker stack and expose only aggregate data.
inline void scanFirst(Report &report, const char *ssid) {
  static WiFiAccessPoint aps[64];
  report.scanned = false;
  entering(report, "scan");
  WiFiInterface *station = WiFiInterface::get_default_instance();
  report.scanCount = station ? station->scan(aps, 64) : -1;
  report.scanMs = millis() - report.phaseStart;
  report.matches = 0;
  report.strongest = -128;
  for (int i = 0; i < report.scanCount && i < 64; ++i) {
    if (strcmp(aps[i].get_ssid(), ssid)) continue;
    ++report.matches;
    int signal = aps[i].get_rssi();
    if (signal > report.strongest) report.strongest = signal;
  }
  report.scanned = true;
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
      // Automatic security already scans inside begin. For explicit WPA2,
      // warm up the radio first, even when no matching AP is visible.
      if (directJoin()) scanFirst(report, ssid);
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
  static uint32_t lastAttempt = 0, lastScan = 0;
  static int lastStatus = -1;
  if (force && bootReport[0]) Serial.println(bootReport);
  if (!running) {
    if (force || retry) lineAt(56, inactive);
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
  if (r.scanned && (force || lastScan != r.attempt)) {
    char summary[112];
    snprintf(summary, sizeof summary, "Scan #%lu result=%d after %lu ms, matches=%d",
             (unsigned long)r.attempt, r.scanCount, (unsigned long)r.scanMs, r.matches);
    Serial.print(summary);
    if (r.matches) {
      snprintf(summary, sizeof summary, ", strongest=%d dBm", r.strongest);
      Serial.print(summary);
    }
    Serial.println(r.scanCount < 0 ? " (scan failed, direct join attempted)" : "");
    lastScan = r.attempt;
  }
  if (force || (r.beginReturned && lastAttempt != r.attempt)) {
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
  Serial.println(directJoin() ? "Wi-Fi scan then direct WPA2, driver timeout 10s" : "Wi-Fi automatic security, driver timeout 10s");
  Serial.print("Wi-Fi arduino_secrets.h: ");
  Serial.print(secretsPresent ? "found" : "missing");
  Serial.print(SECRET_SSID[0] ? ", SSID set" : ", SSID empty");
  Serial.println(SECRET_PASS[0] ? ", password set" : ", password empty");
}

// Called before any display, touch, camera or USB-A initialization.
// Serial only here. The worker keeps running if the startup window expires.
inline void startBeforePeripherals() {
  configReport();
  if (!SECRET_SSID[0]) return;
  if (strlen(SECRET_SSID) > 32) {
    inactive = "Wi-Fi SSID exceeds 32 bytes";
    return;
  }
  static rtos::Thread thread(osPriorityNormal, 8192, nullptr, "wifi");
  running = thread.start(worker) == osOK;
  if (!running) {
    inactive = "Wi-Fi thread start failed";
    return;
  }

  constexpr uint32_t windowMs = 12000;
  const uint32_t start = millis();
  const char *lastPhase = nullptr;
  for (;;) {
    const Report r = snapshot();
    const uint32_t elapsed = millis() - start;
    if (r.attempt && !r.phase) {
      snprintf(bootReport, sizeof bootReport, "Before peripherals: %s (%d) in %lu ms, IP %s",
               statusName(r.status), r.status, (unsigned long)elapsed, r.ip[0] ? r.ip : "none");
      break;
    }
    if (elapsed >= windowMs) {
      snprintf(bootReport, sizeof bootReport, "Before peripherals: %s pending at %lu ms",
               r.phase ? r.phase : "worker start", (unsigned long)elapsed);
      break;
    }
    if (r.phase && r.phase != lastPhase) {
      Serial.print("Early Wi-Fi: ");
      Serial.println(r.phase);
      lastPhase = r.phase;
    }
    delay(20);
  }
  Serial.println(bootReport);
}
} // namespace network
