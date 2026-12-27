#pragma once
#include <WiFi.h>
#include <mbed.h>
#include "config.h"

namespace network {
struct Report {
  bool joining = false;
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

inline void worker() {
  Report report;
  bool join = true;
  for (;;) {
    if (join && WiFi.status() != WL_CONNECTED) {
      report.joining = true;
      ++report.attempt;
      report.started = millis();
      publish(report);
      report.result = WiFi.begin(SECRET_SSID, SECRET_PASS);
      report.elapsed = millis() - report.started;
      report.joining = false;
    }
    report.status = WiFi.status();
    report.ip[0] = 0;
    if (report.status == WL_CONNECTED) {
      IPAddress ip = WiFi.localIP();
      snprintf(report.ip, sizeof report.ip, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
      report.rssi = WiFi.RSSI();
    }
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
    if (r.joining || !r.attempt) Serial.println("Wi-Fi join already pending");
    else if (r.status == WL_CONNECTED) Serial.println("Wi-Fi already connected");
    else {
      requests.set(1);
      Serial.println("Wi-Fi retry requested");
    }
  }
  char label[44];
  if (!r.attempt) {
    strcpy(label, "Wi-Fi starting");
  } else if (r.joining) {
    unsigned long seconds = (uint32_t(millis()) - r.started) / 1000;
    snprintf(label, sizeof label, "Wi-Fi joining #%lu  %lus%s",
             (unsigned long)r.attempt, seconds, seconds >= 15 ? " (still waiting)" : "");
  } else if (r.status == WL_CONNECTED) {
    snprintf(label, sizeof label, "Wi-Fi %s  %ld dBm", r.ip, r.rssi);
  } else {
    snprintf(label, sizeof label, "Wi-Fi %s (%d) - w retry", statusName(r.status), r.status);
  }
  if (force || strcmp(previous, label)) {
    lineAt(56, label);
    strcpy(previous, label);
  }
  if (!r.joining && r.attempt && (force || lastAttempt != r.attempt || lastStatus != r.status)) {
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
  static rtos::Thread thread(osPriorityBelowNormal, 8192, nullptr, "wifi");
  running = thread.start(worker) == osOK;
  lineAt(56, running ? "Wi-Fi starting" : "Wi-Fi thread start failed");
}
} // namespace network
