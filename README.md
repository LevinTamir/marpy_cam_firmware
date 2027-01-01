# MARPY Camera Firmware

This is the program for the optional camera of the [MARPY](https://github.com/LevinTamir/MARPY) robot, a cheap, open-source robot for learning ROS 2. It runs on an ESP32-CAM board and turns it into a small WiFi camera that serves live video over HTTP.

On your PC, the `marpy_cam_bridge` node from the [MARPY workspace](https://github.com/LevinTamir/MARPY) reads that video and publishes it as a ROS 2 image topic, `/camera/image_raw`.

> [!NOTE]
> **New to MARPY?** The camera is an add-on. Build and drive the robot first, then follow the [Camera guide](https://github.com/LevinTamir/MARPY/blob/main/docs/camera.md) in the main repository. This README is the reference for the firmware itself.

> [!NOTE]
> The camera support is experimental and is being improved, so the details here may change.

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

## FPS tuning

The first thing to check is **the WiFi link**, not the camera. The camera prints the signal strength (RSSI) when it connects, and timing figures every two seconds during a stream:

```
[WiFi] RSSI -33 dBm, BSSID 82:F2:B0:64:62:04, ch 1
[HTTP] frame 132: grab=11ms send=64ms size=1909B RSSI=-33
```

- `grab` is the time to take a picture. Healthy is under 30 ms.
- `send` is the time to send it over WiFi. Healthy is under 100 ms.
- `RSSI` is the signal strength. Closer to zero is better, and healthy is better than -65 dBm.

If `send` is hundreds of milliseconds or more, the path from the camera through the WiFi router to the PC is the bottleneck. Move closer to the router, change its channel, or try another router. No camera setting will help.

Once the link is healthy, you can change these constants at the top of [src/camera.cpp](src/camera.cpp):

| Setting | Effect | Notes |
|---------|--------|-------|
| `START_FRAMESIZE` | Picture size | `FRAMESIZE_HQVGA` (240x176, the current value) is small and fast. `FRAMESIZE_QVGA` (320x240) is the classic balance. `FRAMESIZE_VGA` (640x480) needs a strong link. |
| `START_JPEG_Q` | JPEG compression. A lower number means higher quality and larger pictures. | 12 is sharp. 20 (the current value) is small and blocky, but enough for driving. |
| `FB_COUNT` | Number of picture buffers | 2 is fine. More rarely helps. |

With `FB_COUNT = 2` and the `CAMERA_GRAB_LATEST` mode, the stream always sends the newest picture and drops any backlog.

## Code layout

| File | Description |
|------|-------------|
| `src/main.cpp` | `setup()` and `loop()`. Starts the camera and the server. |
| `include/camera.h`, `src/camera.cpp` | Sets up the camera sensor and hands out pictures |
| `include/http_server.h`, `src/http_server.cpp` | WiFi connection, mDNS name, and the HTTP server that sends the stream |
| `include/camera_pins.h` | Pin assignments of the AI-Thinker board |
| `include/wifi_config.h` | Your WiFi name and password (ignored by Git, copied from the `.example` file) |
| `platformio.ini` | Board, upload port and build settings |

## Troubleshooting

| Problem | What to do |
|---------|------------|
| `[Camera] init failed: 0x105` | Wrong board, or the extra memory (PSRAM) was not detected. Check that `-DBOARD_HAS_PSRAM` is in `platformio.ini` and that you have the AI-Thinker version of the board. Also check that the camera's ribbon cable is fully seated. |
| The landing page at `http://marpy-cam.local/` opens, but the stream is broken | Look at the serial monitor. `[HTTP] camera_fb_get failed` means the sensor is not producing pictures. |
| `marpy-cam.local` cannot be found | mDNS does not work on your network. Use the IP address printed on the serial monitor. On Linux, the `avahi-daemon` service must be running. |
| Upload fails | The programmer board should reset the camera by itself. If it does not, press the RST button on the camera board when the upload shows `Connecting...`. |
| Upload fails with `Permission denied` on `/dev/ttyUSB0` | Run `sudo usermod -aG dialout $USER`, then log out and back in. |
| The camera restarts in the middle of a stream | The power supply is too weak. The ESP32-CAM draws more than a thin USB cable on a hub can deliver. Use a good cable plugged straight into a wall adapter. |
| The stream stutters, or the camera takes 1-2 seconds to respond, although RSSI is good | The WiFi router probably has client isolation (also called AP isolation) switched on. This is common on travel routers such as GL.iNet. Switch it off in the router's settings, or put the PC and the camera on a router without isolation. |
