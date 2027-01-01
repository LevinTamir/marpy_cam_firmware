// MARPY cam firmware entry point.
//   camera.{h,cpp}       esp32-camera init + frame grab/release
//   http_server.{h,cpp}  Wi-Fi, mDNS, /stream endpoint   (default build)
//   dongle_link.{h,cpp}  pairing + frame push to the dongle (dongle build)
//
// Default build (`esp32cam`): the cam joins your Wi-Fi and acts as a plain
// MJPEG webcam. The marpy_cam_bridge node on the PC republishes the stream
// as sensor_msgs/Image.
//
// Dongle build (`esp32cam_dongle`): the cam pairs with the MARPY USB dongle
// and pushes frames to it. No Wi-Fi credentials needed.
#include <Arduino.h>

#include "camera.h"
#ifdef MARPY_CAM_DONGLE
#include "dongle_link.h"
#else
#include "http_server.h"
#endif

void setup() {
  Serial.begin(115200);
  delay(200);

  if (!camera_setup()) {
    Serial.println("[Setup] camera init failed; halting");
    while (true) delay(1000);
  }
  Serial.println("[Camera] OV2640 ready");

#ifdef MARPY_CAM_DONGLE
  dongle_link_setup();
  Serial.println("[Setup] Ready: pushing frames to the dongle");
#else
  if (!http_server_setup()) {
    Serial.println("[Setup] http server failed; halting");
    while (true) delay(1000);
  }
  Serial.println("[Setup] Ready: http://marpy-cam.local:81/stream");
#endif
}

void loop() {
#ifdef MARPY_CAM_DONGLE
  dongle_link_stream();
#else
  // The HTTP server runs in its own task. Nothing to do here; just yield.
  delay(1000);
#endif
}
