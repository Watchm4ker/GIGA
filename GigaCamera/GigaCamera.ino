#include <Arduino_GigaDisplay_GFX.h>
#include <Arduino_GigaDisplayTouch.h>
#include <Arduino_USBHostMbed5.h>
#include <FATFileSystem.h>
#include <WiFi.h>
#include <arducam_dvp.h>
#include "config.h"

#if USE_HM0360
#include "Himax_HM0360/hm0360.h"
using Sensor = HM0360;
#else
#include "Himax_HM01B0/himax.h"
using Sensor = HM01B0;
#endif
// arducam_dvp 1.0.0 omits the return value in both setResolution wrappers.
class GigaSensor : public Sensor {
 public:
  int setResolution(int32_t resolution) override {
    return setResolutionWithZoom(resolution, resolution, 0, 0);
  }
} sensor;
Camera camera(sensor);
FrameBuffer frame;
GigaDisplay_GFX screen;
Arduino_GigaDisplayTouch touch;
USBHostMSD drive;
mbed::FATFileSystem disk("usb");

#include <fcntl.h>
#include <filesystem/File.h>
#include <errno.h>

constexpr int W = 320, H = 240;
// HM01B0 DMA delivers two nibbles per pixel. The driver packs them in place.
constexpr size_t imageBytes = W * H;
alignas(32) uint8_t pixels[imageBytes * (USE_HM0360 ? 1 : 2)];
bool cameraReady, touchReady, haveFrame;
unsigned nextFile = 1;

void lineAt(int y, const char *text, uint16_t color = 0xffff) {
  screen.startBuffering();
  screen.fillRect(0, y, 800, 30, 0);
  screen.setCursor(18, y + 3);
  screen.setTextColor(color);
  screen.print(text);
  screen.endBuffering();
  Serial.println(text);
}

void showPreview() {
  screen.startBuffering();
  for (int y = 0; y < H; ++y) {
    for (int x = 0; x < W; ++x) {
      uint8_t g = pixels[y * W + x];
      uint16_t rgb = ((g & 0xf8) << 8) | ((g & 0xfc) << 3) | (g >> 3);
      screen.drawPixel(18 + x, 104 + y, rgb);
    }
  }
  screen.endBuffering();
}

bool writeAll(mbed::File &file, const void *data, size_t size) {
  const uint8_t *p = static_cast<const uint8_t *>(data);
  while (size) {
    ssize_t n = file.write(p, size);
    if (n <= 0) return false;
    p += n;
    size -= n;
  }
  return true;
}

void saveFrame() {
  if (!haveFrame) {
    lineAt(420, "No valid frame");
    return;
  }
  if (!drive.connect()) {
    lineAt(420, "Insert USB drive and try again");
    return;
  }
  lineAt(420, "Saving - leave drive connected");
  if (disk.mount(&drive) != 0) {
    lineAt(420, "Mount failed - check FAT32");
    return;
  }

  char path[24], result[44] = "Cannot create file";
  mbed::File file;
  int error = -1;
  while (nextFile <= 99999) {
    snprintf(path, sizeof path, "/IMG%05u.PGM", nextFile);
    error = file.open(&disk, path, O_WRONLY | O_CREAT | O_EXCL);
    if (error != -EEXIST) break;
    ++nextFile;
  }
  if (!error) {
    ++nextFile;
    const char header[] = "P5\n320 240\n255\n";
    bool ok = writeAll(file, header, sizeof header - 1) &&
              writeAll(file, pixels, imageBytes);
    if (file.close() != 0) ok = false;
    if (ok) snprintf(result, sizeof result, "Saved %s", path);
    else {
      disk.remove(path);
      strcpy(result, "Write failed - check space");
    }
  }
  lineAt(420, disk.unmount() == 0 ? result : "USB unmount failed");
}

void updateNetwork(bool retry) {
  if (!SECRET_SSID[0]) {
    lineAt(56, "Wi-Fi disabled");
    return;
  }
  if (retry && WiFi.status() != WL_CONNECTED) {
    lineAt(56, "Joining Wi-Fi...");
    WiFi.begin(SECRET_SSID, SECRET_PASS);
  }
  if (WiFi.status() == WL_CONNECTED) {
    IPAddress ip = WiFi.localIP();
    char label[40];
    snprintf(label, sizeof label, "Wi-Fi  %u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    lineAt(56, label);
  } else {
    lineAt(56, "Offline - send w to retry");
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PA_15, OUTPUT);
  digitalWrite(PA_15, HIGH);  // GIGA USB-A VBUS
  screen.begin();
  screen.setRotation(1);
  screen.fillScreen(0);
  screen.setTextSize(3);
  screen.setTextWrap(false);
  lineAt(12, USE_HM0360 ? "GIGA  /  HM0360" : "GIGA  /  HM01B0", 0x07ff);
  touchReady = touch.begin();
  frame.setBuffer(pixels);
  cameraReady = camera.begin(CAMERA_R320x240, CAMERA_GRAYSCALE, 30)
                && camera.frameSize() == imageBytes
                && imageBytes * sensor.getPixelReadingCycle() <= sizeof pixels;
  lineAt(364, cameraReady ? "Waiting for frame" : "Camera failed - check module");
  drive.connect();  // Start host enumeration even without media.
  lineAt(420, "Ready for FAT32 USB drive");
  updateNetwork(true);
}

void loop() {
  static uint32_t lastStatus, lastFrame, lastProbe, lastTouch;
  static bool pressed, connected;
  int command = Serial.read();
  if (command == 'w' || millis() - lastStatus >= 5000) {
    lastStatus = millis();
    updateNetwork(command == 'w');
  }
  if (drive.connected() != connected) {
    connected = drive.connected();
    lineAt(420, connected ? "USB detected" : "USB disconnected");
  }
  if (!drive.connected() && millis() - lastProbe >= 1000) {
    lastProbe = millis();
    drive.connect();
  }

  if (cameraReady && millis() - lastFrame >= 100) {
    lastFrame = millis();
    bool valid = camera.grabFrame(frame, 500) == 0;
    if (valid) showPreview();
    if (valid != haveFrame || !valid) {
      lineAt(364, valid ? (touchReady ? "Tap or send s to save" : "Send s to save")
                        : "Capture timeout");
    }
    haveFrame = valid;
  }
  GDTpoint_t points[5];
  bool down = touchReady && touch.getTouchPoints(points) > 0;
  if ((down && !pressed) || command == 's') saveFrame();
  if (down) lastTouch = millis();
  pressed = down || (pressed && millis() - lastTouch < 150);
  delay(5);
}
