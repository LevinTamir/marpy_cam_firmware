# MARPY Camera Firmware

This is the program for the optional camera of the [MARPY](https://github.com/LevinTamir/MARPY) robot, a cheap, open-source robot for learning ROS 2. It runs on an ESP32-CAM board and sends live video to your PC, where it is published as a ROS 2 image topic, `/camera/image_raw`.

The firmware has two builds, one for each way of connecting MARPY:

```mermaid
flowchart LR
    cam["ESP32-CAM"]
    cam -- "esp32cam build:<br/>MJPEG stream over your WiFi" --> bridge["marpy_cam_bridge node"]
    cam -- "esp32cam_dongle build:<br/>pictures to the USB dongle" --> dnode["marpy_dongle node"]
    bridge --> topic(["/camera/image_raw"])
    dnode --> topic
```

| Build | Use it when | Setup |
|-------|-------------|-------|
| `esp32cam` (the default) | The robot uses WiFi | Enter your WiFi name and password. Described in the Quick start below. |
| `esp32cam_dongle` | The robot uses the USB dongle | Pair once with the dongle. See [Dongle mode](#dongle-mode-no-wi-fi-setup). |

> [!NOTE]
> **New to MARPY?** The camera is an add-on. Build and drive the robot first, then follow the [Camera guide](https://github.com/LevinTamir/MARPY/blob/main/docs/camera.md) in the main repository. This README is the reference for the firmware itself.

> [!NOTE]
> The dongle build and the recent speed improvements to the WiFi build have not been tried on real hardware yet.

## Hardware

- AI-Thinker ESP32-CAM with an OV2640 camera
- ESP32-CAM-MB programmer board. It connects the camera board to USB and handles the reset for uploading, so you do not need to press any buttons or add jumper wires.

## Quick start

You need [PlatformIO](https://platformio.org/), either as the VS Code extension or as the `pio` command. The MARPY [Firmware Setup guide](https://github.com/LevinTamir/MARPY/blob/main/docs/firmware-setup.md#1-install-platformio) shows how to install it.

1. Download the firmware:

   ```bash
   git clone https://github.com/LevinTamir/marpy_cam_firmware.git
   cd marpy_cam_firmware
   ```

2. Create your settings file and fill in your WiFi name and password:

   ```bash
   cp include/wifi_config.h.example include/wifi_config.h
   ```

   Use the same 2.4 GHz network as the robot and your PC. Git ignores this file, so your password stays on your PC. Unlike the drive firmware, the camera does not need your PC's IP address.

3. Plug the ESP32-CAM into the programmer board, connect it to your PC with USB, then build and upload:

   ```bash
   pio run -t upload
   ```

   In VS Code, open this folder and click the **Upload** arrow in the status bar.

4. Watch the status messages:

   ```bash
   pio device monitor
   ```

   You should see:

   ```
   [Camera] OV2640 ready
   [WiFi] connecting to YOUR_WIFI_NAME
   [WiFi] RSSI -45 dBm, BSSID ..., ch 1
   [WiFi] IP: 192.168.1.60
   [mDNS] http://marpy-cam.local/  (stream on :81/stream)
   [HTTP] :80/  and  :81/stream  ready
   [Setup] Ready: http://marpy-cam.local:81/stream
   ```

## Check that it works

Open `http://marpy-cam.local:81/stream` in a web browser on your PC. You should see live video. This confirms that the camera works, before ROS 2 is involved.

If `marpy-cam.local` cannot be found, use the IP address from the `[WiFi] IP:` line, for example `http://192.168.1.60:81/stream`.

## Addresses

| URL | Content |
|-----|---------|
| `http://marpy-cam.local/` | A small landing page (port 80) |
| `http://marpy-cam.local:81/stream` | The video, as an MJPEG stream (`multipart/x-mixed-replace`, port 81) |

The stream has its own port so that its long-lived connection does not block the landing page. The official Espressif `CameraWebServer` example uses the same split.

The name `marpy-cam.local` is announced with mDNS.

## Use it with ROS 2

In the [MARPY workspace](https://github.com/LevinTamir/MARPY), the launch file for the real robot starts the bridge for you:

```bash
ros2 launch marpy_bringup real.launch.py
```

You can also run the bridge on its own:

```bash
ros2 run marpy_cam_bridge mjpeg_bridge --ros-args -p stream_url:=http://marpy-cam.local:81/stream
ros2 topic hz /camera/image_raw
```

In RViz, add an **Image** display and set its topic to `/camera/image_raw`. No `image_transport` plugins are needed.

## Why HTTP and not micro-ROS?

The MARPY drive controller talks to ROS 2 through micro-ROS, so that was the first approach for the camera too. It does not work: picture-sized messages do not get through the ESP32's WiFi UDP layer. The error is `WiFiUdp endPacket: 12` (message too large), and changing the packet size settings does not fix it. Serving MJPEG over HTTP is the standard solution on the ESP32-CAM, and this firmware is built around it.

## Dongle mode (no Wi-Fi setup)

> [!IMPORTANT]
> **Status: not yet tried on real hardware.** This mode and the dongle side that receives the video both compile, but neither has run on real boards yet.

The same firmware has a second build, `esp32cam_dongle`, for use with the MARPY USB dongle. In this mode you do not create `wifi_config.h` at all. The cam pairs with the dongle once and then finds it on every power-up.

```bash
pio run -e esp32cam_dongle -t upload
```

**Pairing, once:**

1. Put the dongle in pairing mode from the PC: `ros2 run marpy_dongle pair`.
2. Power the cam and hold it within about 20 cm of the dongle. The red LED on the back of the cam blinks while it is looking for a dongle.
3. When the dongle answers, the cam saves the dongle's private network in its flash memory and reboots. The LED goes solid when it is connected.

**Every power-up after that:** the cam joins the dongle's network by itself and pushes JPEG frames to it. The dongle forwards them to the PC over USB, and the `marpy_dongle` ROS 2 node publishes them.

The [Pairing guide](https://github.com/LevinTamir/MARPY/blob/main/docs/pairing.md#pairing-the-camera) in the main repository covers every pairing situation.

To move a cam to another dongle, power it with the old dongle unplugged. After 10 seconds it starts asking for a new pairing (LED blinks), and you pair it as above.

| LED | Meaning |
|-----|---------|
| blinking | looking for a dongle to pair with |
| off | joining the dongle's network |
| on | connected |

How it works, for the curious: pairing uses ESP-NOW, a way for two ESP32s to exchange small packets with no network at all. The cam broadcasts "does any dongle want me?" on each Wi-Fi channel in turn. Video is too big for ESP-NOW, so after pairing the cam joins the dongle's hidden Wi-Fi network and sends each frame over one TCP connection as a 4-byte length followed by the JPEG. The code is in [src/dongle_link.cpp](src/dongle_link.cpp) and the shared protocol in [lib/marpy_link/](lib/marpy_link/).

## FPS tuning

Out of the box the camera streams 320x240 pictures at up to 20 per second. The first thing to check is **the WiFi link**, not the camera. The camera prints the signal strength (RSSI) when it connects, and the real frame rate every two seconds during a stream:

```
[WiFi] RSSI -33 dBm, BSSID 82:F2:B0:64:62:04, ch 1
[HTTP] 19.8 fps, last frame: grab=11ms send=6ms size=6120B RSSI=-33
```

- `grab` is the time to take a picture. Healthy is under 30 ms.
- `send` is the time to send it over WiFi. Healthy is under 20 ms.
- `RSSI` is the signal strength. Closer to zero is better, and healthy is better than -65 dBm.

If `send` is large, the path from the camera through the WiFi router to the PC is the bottleneck. Move closer to the router, change its channel, or fit an external antenna (see below). No camera setting will help.

Once the link is healthy, you can change these constants, in the order to try them:

| Setting | File | Effect | Notes |
|---------|------|--------|-------|
| `STREAM_MAX_FPS` | [include/stream_util.h](include/stream_util.h) | Upper limit on pictures per second | 20 is the current value. The camera shares the WiFi channel with the robot's own ESP32, so a lower limit leaves more airtime for driving commands. |
| `START_FRAMESIZE` | [src/camera.cpp](src/camera.cpp) | Picture size | `FRAMESIZE_QVGA` (320x240, the current value) is the classic balance. `FRAMESIZE_HQVGA` (240x176) suits a weak link. `FRAMESIZE_VGA` (640x480) needs a strong link. |
| `START_JPEG_Q` | [src/camera.cpp](src/camera.cpp) | JPEG compression. A lower number means higher quality and larger pictures. | 15 is the current value. 10 is sharp. 20 is small and blocky, but enough for driving. |
| `FB_COUNT` | [src/camera.cpp](src/camera.cpp) | Number of picture buffers | 2 is fine. More rarely helps. |

With `FB_COUNT = 2` and the `CAMERA_GRAB_LATEST` mode, the stream always sends the newest picture and drops any backlog.

### Weak signal: external antenna (about $2)

The AI-Thinker board's built-in PCB antenna is weak, and on the robot it sits next to motors and wiring. The board also has a U.FL / IPEX connector for an external 2.4 GHz antenna. To use it, move the tiny 0-ohm resistor next to the connector from the PCB-antenna position to the connector position (a fine-tip soldering iron job), then clip on the antenna. Only do this if the RSSI in the log is worse than about -65 dBm at the distance you drive.

## Code layout

| File | Description |
|------|-------------|
| `src/main.cpp` | `setup()` and `loop()`. Starts the camera and the server. |
| `include/camera.h`, `src/camera.cpp` | Sets up the camera sensor and hands out pictures |
| `include/http_server.h`, `src/http_server.cpp` | WiFi connection, mDNS name, and the HTTP server that sends the stream |
| `include/dongle_link.h`, `src/dongle_link.cpp` | Dongle mode: pairing and sending pictures to the USB dongle (only in the `esp32cam_dongle` build) |
| `include/stream_util.h` | Frame-rate limit and a socket helper shared by both modes |
| `lib/marpy_link/` | The radio protocol shared with the robot and the dongle (copied from marpy_firmware) |
| `include/camera_pins.h` | Pin assignments of the AI-Thinker board |
| `include/wifi_config.h` | Your WiFi name and password (ignored by Git, copied from the `.example` file) |
| `platformio.ini` | Board, upload port and the two builds (`esp32cam` and `esp32cam_dongle`) |

### Why the stream writes straight to the socket

The handler does not use `httpd_resp_send_chunk()`. Chunked encoding split every frame into nine small writes, and TCP's Nagle algorithm (on by default) holds back a small write until the other side has acknowledged the previous one. The PC delays those acknowledgements by design, so every frame waited tens of milliseconds for nothing. The handler now sets `TCP_NODELAY` and writes each frame as two plain `send()` calls.

## Troubleshooting

| Problem | What to do |
|---------|------------|
| `[Camera] init failed: 0x105` | Wrong board, or the extra memory (PSRAM) was not detected. Check that `-DBOARD_HAS_PSRAM` is in `platformio.ini` and that you have the AI-Thinker version of the board. Also check that the camera's ribbon cable is fully seated. |
| The landing page at `http://marpy-cam.local/` opens, but the stream is broken | Look at the serial monitor. `[HTTP] camera_grab failed` means the sensor is not producing pictures. |
| `marpy-cam.local` cannot be found | mDNS does not work on your network. Use the IP address printed on the serial monitor. On Linux, the `avahi-daemon` service must be running. |
| Upload fails | The programmer board should reset the camera by itself. If it does not, press the RST button on the camera board when the upload shows `Connecting...`. |
| Upload fails with `Permission denied` on `/dev/ttyUSB0` | Run `sudo usermod -aG dialout $USER`, then log out and back in. |
| The camera restarts in the middle of a stream | The power supply is too weak. The ESP32-CAM draws more than a thin USB cable on a hub can deliver. Use a good cable plugged straight into a wall adapter, or on the robot feed its 5V pin from the buck converter with short wires. |
| The stream stutters, or the camera takes 1-2 seconds to respond, although RSSI is good | The WiFi router probably has client isolation (also called AP isolation) switched on. This is common on travel routers such as GL.iNet. Switch it off in the router's settings, or put the PC and the camera on a router without isolation. |
