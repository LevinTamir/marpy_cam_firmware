#include "dongle_link.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>

#include "camera.h"
#include "marpy_link.h"
#include "marpy_radio.h"
#include "stream_util.h"

#define FW_VERSION_MAJOR 1
#define FW_VERSION_MINOR 0

// =================== Config ===========================
// The small red LED on the back of the AI-Thinker board (on when LOW).
// It is the only feedback a user has without a serial cable:
//   blinking = looking for a dongle to pair with
//   off      = joining the dongle's network
//   on       = connected
static const int      STATUS_LED_PIN     = 33;
static const uint32_t HOP_DWELL_MS       = 450;    // time spent asking on each channel
static const uint8_t  FIRST_CHANNEL      = 1;
static const uint8_t  LAST_CHANNEL       = 13;
// A paired cam that cannot find its dongle asks for a new pairing for this
// long, then reboots and tries its own dongle again.
static const uint32_t REPAIR_WINDOW_MS   = 20000;
static const uint32_t RECONNECT_DELAY_MS = 1000;
static const int      SEND_TIMEOUT_S     = 5;

// =================== State ============================
static Preferences prefs;   // small key/value store in flash

// Filled by the radio callback (Wi-Fi task), read by pair_with_dongle()
// (main task), so guarded by a spinlock.
static portMUX_TYPE        lock = portMUX_INITIALIZER_UNLOCKED;
static bool                accept_pending = false;
static marpy_pair_accept_t accept_msg;

static void led(bool on) { digitalWrite(STATUS_LED_PIN, on ? LOW : HIGH); }

// =================== Pairing ==========================
static void on_radio_rx(const uint8_t src[6], int8_t rssi,
                        const uint8_t *data, size_t len) {
  (void)src; (void)rssi;
  if (data[2] != MARPY_MSG_PAIR_ACCEPT) return;
  marpy_pair_accept_t accept;
  if (!marpy_pair_accept_unpack(data + MARPY_RADIO_HEADER_LEN,
                                len - MARPY_RADIO_HEADER_LEN, &accept)) return;
  portENTER_CRITICAL(&lock);
  accept_msg     = accept;
  accept_pending = true;
  portEXIT_CRITICAL(&lock);
}

static void send_pair_request(uint8_t seq) {
  marpy_pair_request_t req;
  req.device_kind = MARPY_DEVICE_CAMERA;
  req.fw_major    = FW_VERSION_MAJOR;
  req.fw_minor    = FW_VERSION_MINOR;
  uint8_t packet[MARPY_RADIO_MAX_LEN];
  size_t n = marpy_radio_pack(packet, MARPY_MSG_PAIR_REQUEST, seq, &req, sizeof(req));
  if (n) marpy_radio_send(MARPY_BROADCAST_ADDR, packet, n);
}

// Hop over the Wi-Fi channels asking "does any dongle want me?". A dongle
// answers only while it is in pairing mode and the cam is held close to it.
// On an answer, store the dongle's network in flash and reboot; the next
// boot joins it. With window_ms > 0, give up after that long and reboot.
// Never returns.
static void pair_with_dongle(uint32_t window_ms) {
  Serial.println("[Link] looking for a dongle: put the dongle in pairing mode "
                 "and hold the cam next to it");
  if (!marpy_radio_begin(on_radio_rx, FIRST_CHANNEL)) {
    Serial.println("[Link] ESP-NOW init failed; rebooting");
    delay(1000);
    ESP.restart();
  }

  const uint32_t start_ms = millis();
  uint8_t channel = FIRST_CHANNEL;
  uint8_t seq = 0;
  bool led_on = false;

  while (true) {
    marpy_radio_set_channel(channel);
    send_pair_request(seq++);
    led_on = !led_on;
    led(led_on);
    delay(HOP_DWELL_MS);

    bool got;
    marpy_pair_accept_t accept;
    portENTER_CRITICAL(&lock);
    got    = accept_pending;
    accept = accept_msg;
    portEXIT_CRITICAL(&lock);

    if (got) {
      prefs.putString("ssid", accept.ssid);
      prefs.putString("pass", accept.password);
      prefs.putBytes("bssid", accept.bssid, 6);
      prefs.putUChar("channel", accept.channel);
      Serial.printf("[Link] paired with network %s on channel %d; rebooting\n",
                    accept.ssid, accept.channel);
      delay(200);
      ESP.restart();
    }

    if (window_ms > 0 && millis() - start_ms > window_ms) {
      Serial.println("[Link] no dongle answered; rebooting to try my own dongle again");
      delay(200);
      ESP.restart();
    }

    channel = (channel >= LAST_CHANNEL) ? FIRST_CHANNEL : channel + 1;
  }
}

// =================== Joining the dongle's network =====
// Returns true once connected. Gives up after MARPY_PAIR_RETRY_MS.
static bool join_network() {
  String ssid = prefs.getString("ssid", "");
  String pass = prefs.getString("pass", "");
  uint8_t bssid[6];
  uint8_t channel = prefs.getUChar("channel", 0);
  bool have_bssid = prefs.getBytesLength("bssid") == 6;
  if (have_bssid) prefs.getBytes("bssid", bssid, 6);

  Serial.printf("[Link] joining %s (channel %d)\n", ssid.c_str(), channel);
  WiFi.persistent(false);   // our own flash store is enough
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  // The network is hidden, so a plain scan is slow. Telling the radio the
  // channel and the access point's address lets it connect directly.
  if (have_bssid && channel >= FIRST_CHANNEL && channel <= LAST_CHANNEL) {
    WiFi.begin(ssid.c_str(), pass.c_str(), channel, bssid);
  } else {
    WiFi.begin(ssid.c_str(), pass.c_str());
  }

  const uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - t0 > MARPY_PAIR_RETRY_MS) return false;
    delay(100);
  }
  esp_wifi_set_ps(WIFI_PS_NONE);   // power save adds latency to every frame
  Serial.printf("[Link] connected, RSSI %d dBm, IP %s\n",
                WiFi.RSSI(), WiFi.localIP().toString().c_str());
  return true;
}

// =================== Public API =======================
void dongle_link_setup() {
  pinMode(STATUS_LED_PIN, OUTPUT);
  led(false);
  prefs.begin("marpy", /*readOnly=*/false);

  const bool paired = prefs.getString("ssid", "").length() > 0;
  if (!paired) pair_with_dongle(0);              // never returns
  if (!join_network()) pair_with_dongle(REPAIR_WINDOW_MS);  // never returns
  led(true);
}

// Open a TCP connection to the dongle's video port. Returns the socket, or
// -1 if the dongle is not listening.
static int connect_to_dongle() {
  int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) return -1;

  struct sockaddr_in addr = {};
  addr.sin_family      = AF_INET;
  addr.sin_port        = htons(MARPY_VIDEO_TCP_PORT);
  addr.sin_addr.s_addr = (uint32_t)WiFi.gatewayIP();   // the dongle itself

  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    return -1;
  }
  // Send each frame the moment it is written (see the README on Nagle),
  // and don't hang forever if the dongle stops reading.
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  struct timeval tv = {};
  tv.tv_sec = SEND_TIMEOUT_S;
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  return fd;
}

void dongle_link_stream() {
  if (WiFi.status() != WL_CONNECTED) {
    // The dongle was unplugged or is out of range. Rebooting runs the same
    // join-or-pair logic as a power-up, which keeps this code path simple.
    led(false);
    Serial.println("[Link] lost the dongle's network; waiting for it to come back");
    const uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED) {
      if (millis() - t0 > MARPY_PAIR_RETRY_MS) ESP.restart();
      delay(100);
    }
    led(true);
  }

  int fd = connect_to_dongle();
  if (fd < 0) {
    delay(RECONNECT_DELAY_MS);
    return;
  }
  Serial.println("[Link] video connection open");

  const uint32_t min_frame_ms = 1000 / STREAM_MAX_FPS;
  uint32_t frames_in_log = 0;
  uint32_t last_log_ms = millis();

  while (true) {
    uint32_t t0 = millis();
    camera_fb_t *fb = camera_grab();
    if (!fb) {
      Serial.println("[Link] camera_grab failed");
      break;
    }

    // One frame on the wire: 4-byte length (little-endian), then the JPEG.
    uint32_t len = (uint32_t)fb->len;
    uint8_t header[4] = {
        (uint8_t)(len), (uint8_t)(len >> 8), (uint8_t)(len >> 16), (uint8_t)(len >> 24)};
    uint32_t t1 = millis();
    bool ok = send_all(fd, header, sizeof(header)) && send_all(fd, fb->buf, len);
    uint32_t t_send = millis() - t1;
    camera_release(fb);
    if (!ok) break;

    frames_in_log++;
    uint32_t since_log = millis() - last_log_ms;
    if (since_log >= 2000) {
      Serial.printf("[Link] %.1f fps, last frame: send=%ums size=%uB RSSI=%d\n",
                    frames_in_log * 1000.0f / since_log, (unsigned)t_send,
                    (unsigned)len, WiFi.RSSI());
      frames_in_log = 0;
      last_log_ms = millis();
    }

    // Rate cap, and always at least one tick for the Wi-Fi tasks. If the
    // dongle reads slowly, send() above blocks instead, and the next grab
    // returns the newest frame, so old frames are skipped rather than queued.
    uint32_t elapsed = millis() - t0;
    delay(elapsed < min_frame_ms ? (min_frame_ms - elapsed) : 1);
  }

  Serial.println("[Link] video connection closed");
  close(fd);
  delay(RECONNECT_DELAY_MS);
}
