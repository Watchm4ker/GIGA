#include <Arduino_GigaDisplay_GFX.h>
#include <Arduino_GigaDisplayTouch.h>
#include <Arduino_USBHostMbed5.h>
#include <FATFileSystem.h>
#include <arducam_dvp.h>
#include "config.h"

#include "Colour.h"
#include "GC2145/gc2145.h"

// arducam_dvp 1.0.0 omits the return value in GC2145::setResolution.
class GigaSensor : public GC2145 {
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

alignas(32) uint8_t pixels[imageBytes];
bool reverseBytes = reverseCameraBytes;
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
      uint16_t rgb = colourAt(pixels + 2 * (y * W + x), reverseBytes);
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
    snprintf(path, sizeof path, "/IMG%05u.BMP", nextFile);
    error = file.open(&disk, path, O_WRONLY | O_CREAT | O_EXCL);
    if (error != -EEXIST) break;
    ++nextFile;
  }
  if (!error) {
    ++nextFile;
    bool ok = writeBitmap(pixels, reverseBytes, [&](const uint8_t *data, size_t size) {
      return writeAll(file, data, size);
    });
    if (file.close() != 0) ok = false;
    if (ok) snprintf(result, sizeof result, "Saved %s", path);
    else {
      disk.remove(path);
      strcpy(result, "Write failed - check space");
    }
  }
  lineAt(420, disk.unmount() == 0 ? result : "USB unmount failed");
}

#include "Network.h"

void setup() {
  Serial.begin(115200);
  network::startBeforePeripherals();
  Serial.println("Starting display, touch, camera and USB-A");
  pinMode(PA_15, OUTPUT);
  digitalWrite(PA_15, HIGH);  // GIGA USB-A VBUS
  screen.begin();
  screen.setRotation(1);
  screen.fillScreen(0);
  screen.setTextSize(3);
  screen.setTextWrap(false);
  lineAt(12, "GIGA  /  GC2145  /  RGB565", 0x07ff);
  touchReady = touch.begin();
  frame.setBuffer(pixels);
  camera.debug(Serial);
  cameraReady = camera.begin(CAMERA_R320x240, CAMERA_RGB565, 30)
                && camera.frameSize() == imageBytes
                && imageBytes * sensor.getPixelReadingCycle() <= sizeof pixels;
  lineAt(364, cameraReady ? "Waiting for frame" : "Camera failed - check module");
  drive.connect();  // Start host enumeration even without media.
  lineAt(420, "Ready for FAT32 USB drive");
  network::show(true);
}

void loop() {
  static uint32_t lastStatus, lastFrame, lastProbe, lastTouch;
  static bool pressed, connected;
  int command = Serial.read();
  if (command == 'b') {
    reverseBytes = !reverseBytes;
    Serial.println(reverseBytes ? "RGB565 low byte first" : "RGB565 high byte first");
  }
  if (command == 'i') {
    CameraWire.beginTransmission(GC2145_I2C_ADDR);
    Serial.println(CameraWire.endTransmission() == 0 ? "0x3C ACK" : "0x3C no response");
    Serial.println(cameraReady ? "GC2145 initialized" : "GC2145 initialization failed");
    Serial.println(haveFrame ? "Frame OK" : "No current frame");
  }
  if (command == 'n') network::configReport();
  if (command == 'n' || command == 'w' || millis() - lastStatus >= 250) {
    lastStatus = millis();
    network::show(command == 'n', command == 'w');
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
