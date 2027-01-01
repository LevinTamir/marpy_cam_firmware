# MARPY Cam Firmware

ESP32-CAM (AI-Thinker, OV2640) vision firmware for the [MARPY](https://github.com/LevinTamir/MARPY) project. Serves an MJPEG stream over plain HTTP. A ROS 2 bridge node on the workstation (`marpy_cam_bridge` in [marpy_ws](https://github.com/LevinTamir/MARPY)) pulls the stream and republishes it as `sensor_msgs/Image`.

micro-ROS was the first attempt and ran into the well-known `WiFiUdp endPacket: 12` (EMSGSIZE) wall: image-sized payloads do not survive the ESP32 WiFiUDP stack, regardless of MTU tuning. HTTP MJPEG is the standard escape hatch for ESP32-CAM and what the rest of this firmware is built around.

## Endpoint

| URL | Content |
|-----|---------|
| `http://marpy-cam.local/`           | tiny landing page (port 80) |
| `http://marpy-cam.local:81/stream`  | `multipart/x-mixed-replace` MJPEG stream (port 81) |

The stream lives on a separate port so its long-lived connection doesn't starve the index page handler (this is the same split the official Espressif `CameraWebServer` example uses).

mDNS name is `marpy-cam`. If your network does not resolve `.local`, use the IP printed on the serial console at boot.

## Hardware

- AI-Thinker ESP32-CAM
- ESP32-CAM-MB programmer/power shield (USB-C, handles auto-DTR/RTS so no GPIO0 jumper)

## Code layout

| File | Description |
|------|-------------|
| `include/camera_pins.h`   | AI-Thinker OV2640 pin map |
| `include/camera.h`        | esp32-camera wrapper API |
| `include/http_server.h`   | Wi-Fi + mDNS + HTTP server API |
| `include/wifi_config.h`   | Wi-Fi credentials (gitignored, copy from `.example`) |
| `src/camera.cpp`          | sensor init, frame grab/release |
| `src/http_server.cpp`     | Wi-Fi connect, mDNS, `esp_http_server` MJPEG handler |
| `src/dongle_link.cpp`     | dongle mode: pairing and frame push (only in the `esp32cam_dongle` build) |
| `include/stream_util.h`   | frame-rate cap and socket helper shared by both modes |
| `lib/marpy_link/`         | radio protocol shared with the robot and dongle (copied from marpy_firmware) |
| `src/main.cpp`            | `setup()` + `loop()` orchestration |

## Configure Wi-Fi

```bash
cp include/wifi_config.h.example include/wifi_config.h
```

Fill in your SSID and password. `wifi_config.h` is gitignored. There is no agent IP or port to set: the cam just needs the network.

## Build and flash

```bash
pio run               # build
pio run -t upload     # build + flash
pio device monitor    # serial console
```

In VS Code with the PlatformIO extension, open this folder and use the Build / Upload / Monitor buttons in the PlatformIO toolbar.

The MB shield handles boot/reset, no GPIO0 jumper or BOOT button mash needed.

## Verify

Open `http://marpy-cam.local:81/stream` in any browser. You should see a live video feed. That confirms the cam is working independently of ROS.

For the ROS path, in [marpy_ws](https://github.com/LevinTamir/MARPY) launch `real.launch.py` (or run the bridge directly):

```bash
ros2 run marpy_cam_bridge mjpeg_bridge --ros-args -p stream_url:=http://marpy-cam.local:81/stream
ros2 topic hz /camera/image_raw
```

In RViz: add an `Image` display and set the topic to `/camera/image_raw`. No image_transport plugins required.

## Dongle mode (no Wi-Fi setup)

> **Status: experimental.** This mode compiles but has not run on hardware yet, and the dongle side that receives the video is still being built.

The same firmware has a second build, `esp32cam_dongle`, for use with the MARPY USB dongle. In this mode you do not create `wifi_config.h` at all. The cam pairs with the dongle once and then finds it on every power-up.

```bash
pio run -e esp32cam_dongle -t upload
```

**Pairing, once:**

1. Put the dongle in pairing mode from the PC.
2. Power the cam and hold it within about 20 cm of the dongle. The red LED on the back of the cam blinks while it is looking for a dongle.
3. When the dongle answers, the cam saves the dongle's private network in its flash memory and reboots. The LED goes solid when it is connected.

**Every power-up after that:** the cam joins the dongle's network by itself and pushes JPEG frames to it. The dongle forwards them to the PC over USB, and the `marpy_dongle` ROS 2 node publishes them.

To move a cam to another dongle, power it with the old dongle unplugged. After 10 seconds it starts asking for a new pairing (LED blinks), and you pair it as above.

| LED | Meaning |
|-----|---------|
| blinking | looking for a dongle to pair with |
| off | joining the dongle's network |
| on | connected |

How it works, for the curious: pairing uses ESP-NOW, a way for two ESP32s to exchange small packets with no network at all. The cam broadcasts "does any dongle want me?" on each Wi-Fi channel in turn. Video is too big for ESP-NOW, so after pairing the cam joins the dongle's hidden Wi-Fi network and sends each frame over one TCP connection as a 4-byte length followed by the JPEG. The code is in [src/dongle_link.cpp](src/dongle_link.cpp) and the shared protocol in [lib/marpy_link/](lib/marpy_link/).

## FPS tuning

Out of the box the cam streams 320x240 at up to 20 fps. While a client is connected it logs the real rate every 2 seconds:

```
[WiFi] RSSI -33 dBm, BSSID 82:F2:B0:64:62:04, ch 1
[HTTP] 19.8 fps, last frame: grab=11ms send=6ms size=6120B RSSI=-33
```

How to read it:

- `grab` is how long the camera took to hand over a frame. Healthy is under 30 ms.
- `send` is how long the frame took to go out over Wi-Fi. Healthy is under 20 ms.
- `RSSI` is the Wi-Fi signal strength. Closer to 0 is better; worse than -65 dBm is a weak link.

If `send` is large, **the Wi-Fi link is the bottleneck**, and no camera setting will fix it. Move closer to the router, change channel, or fit an external antenna (see below).

The knobs, in the order to try them:

| Knob | File | Effect | Notes |
|------|------|--------|-------|
| `STREAM_MAX_FPS`  | [src/http_server.cpp](src/http_server.cpp) | caps the stream rate | 20 (current). The cam shares the Wi-Fi channel with the robot's own ESP32, so a lower cap leaves more airtime for driving commands |
| `START_FRAMESIZE` | [src/camera.cpp](src/camera.cpp) | bigger frame, more pixels | `FRAMESIZE_QVGA` (320x240, current) is the classic balance; `FRAMESIZE_HQVGA` (240x176) for a weak link; `FRAMESIZE_VGA` (640x480) needs a strong link |
| `START_JPEG_Q`    | [src/camera.cpp](src/camera.cpp) | lower number = higher quality, larger frames | 15 (current); 10 is sharp, 20 is small and blocky but fine for teleop |
| `FB_COUNT`        | [src/camera.cpp](src/camera.cpp) | extra frame buffers in PSRAM | 2 is fine; more rarely helps |

`FB_COUNT = 2` and `CAMERA_GRAB_LATEST` mean the stream always serves the freshest frame, dropping any backlog automatically.

### Why the stream writes straight to the socket

The handler does not use `httpd_resp_send_chunk()`. Chunked encoding split every frame into nine small writes, and TCP's Nagle algorithm (on by default) holds back a small write until the other side has acknowledged the previous one. The PC delays those acknowledgements by design, so every frame waited tens of milliseconds for nothing. The handler now sets `TCP_NODELAY` and writes each frame as two plain `send()` calls.

### Weak signal: external antenna (about $2)

The AI-Thinker board's built-in PCB antenna is weak, and on the robot it sits next to motors and wiring. The board also has a U.FL / IPEX connector for an external 2.4 GHz antenna. To use it, move the tiny 0-ohm resistor next to the connector from the PCB-antenna position to the connector position (a fine-tip soldering iron job), then clip on the antenna. Only do this if the RSSI in the log is worse than about -65 dBm at the distance you drive.

## Troubleshooting

| Problem | Solution |
|---------|----------|
| `Camera init failed: 0x105` | Wrong board or PSRAM not detected. Confirm `-DBOARD_HAS_PSRAM` in `platformio.ini` and that the AI-Thinker variant is selected. |
| Browser opens `http://marpy-cam.local/` but stream is broken | Check that the camera grab is succeeding (serial: `[HTTP] camera_grab failed` means the sensor isn't producing frames). |
| `marpy-cam.local` doesn't resolve | mDNS isn't working on the network. Use the IP printed on the serial console. On Linux, `avahi-daemon` must be running. |
| Upload fails | The MB shield should auto-reset. If not, press the RST button on the cam board after the IDE shows "Connecting..." |
| Cam reboots mid-stream | Power supply too weak. The ESP32-CAM peaks well above what a thin USB cable from a hub provides; use a quality cable straight to a wall adapter, or on the robot feed its 5V pin from the buck converter with short wires. |
| Browser-side stream stutters / 1-2 s RTT to cam although RSSI is good | The Wi-Fi AP probably has client/AP isolation enabled (common on travel routers like GL.iNet). Disable it in the router admin UI, or put the PC and cam on the same physical AP without isolation. |
