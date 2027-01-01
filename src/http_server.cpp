#include "http_server.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_camera.h>
#include <esp_http_server.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>

#include "camera.h"
#include "wifi_config.h"

// =================== Config ===========================
static const char *MDNS_HOSTNAME = "marpy-cam";

// Cap on the stream rate. The sensor can deliver more, but the cam shares
// the 2.4 GHz channel with the robot's own ESP32, and every frame we send is
// airtime /cmd_vel and /joint_states cannot use. 20 fps is smooth for teleop.
static const uint32_t STREAM_MAX_FPS = 20;

// The boundary string can be anything that won't appear in JPEG payload.
#define PART_BOUNDARY "123456789000000000000987654321"

// We write the HTTP response ourselves, straight to the socket, instead of
// going through httpd_resp_send_chunk(). Chunked encoding turned every frame
// into nine small send() calls, and with Nagle's algorithm on (the lwIP
// default) the tail of each frame sat in the cam waiting for the PC to ACK
// the head. That wait, not the radio, was most of the old "send" time.
static const char STREAM_RESPONSE[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: multipart/x-mixed-replace;boundary=" PART_BOUNDARY "\r\n"
    "Access-Control-Allow-Origin: *\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n"
    "\r\n";
static const char STREAM_PART[] =
    "\r\n--" PART_BOUNDARY "\r\n"
    "Content-Type: image/jpeg\r\nContent-Length: %u\r\nX-Timestamp: %d.%06d\r\n\r\n";

// Two separate httpd instances per the reference: stream on its own port
// so a long-lived stream connection doesn't starve the index page handler.
static httpd_handle_t s_stream_httpd = NULL;
static httpd_handle_t s_index_httpd  = NULL;

// =================== Wi-Fi ============================
static bool connect_wifi(unsigned long timeout_ms = 30000) {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);                 // no Modem-sleep (Arduino API)
  // Crank TX power. AI-Thinker's PCB antenna is weak; every dB matters.
  WiFi.setTxPower(WIFI_POWER_19_5dBm);
  WiFi.begin(WIFI_SSID, WIFI_PSK);

  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - t0 > timeout_ms) return false;
    delay(250);
  }
  // Belt + suspenders: also call the IDF API directly. Streaming workloads
  // suffer badly from any power-save state.
  esp_wifi_set_ps(WIFI_PS_NONE);
  Serial.printf("[WiFi] RSSI %d dBm, BSSID %s, ch %d\n",
                WiFi.RSSI(), WiFi.BSSIDstr().c_str(), WiFi.channel());
  return true;
}

// =================== Stream handler ===================
// Write the whole buffer to the socket. send() may accept only part of it,
// and fails (returns <= 0) when the client is gone or when nothing could be
// sent for send_wait_timeout seconds.
static bool send_all(int fd, const void *data, size_t len) {
  const char *p = (const char *)data;
  while (len > 0) {
    int n = send(fd, p, len, 0);
    if (n <= 0) return false;
    p   += n;
    len -= (size_t)n;
  }
  return true;
}

// One long-lived response: an HTTP header, then JPEG after JPEG, each
// wrapped in a multipart boundary, until the client disconnects.
static esp_err_t stream_handler(httpd_req_t *req) {
  int fd = httpd_req_to_sockfd(req);
  if (fd < 0) return ESP_FAIL;

  // Send each frame the moment it is written instead of waiting for ACKs.
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

  if (!send_all(fd, STREAM_RESPONSE, sizeof(STREAM_RESPONSE) - 1)) return ESP_FAIL;

  Serial.printf("[HTTP] stream client connected, RSSI=%d dBm\n", WiFi.RSSI());
  const uint32_t min_frame_ms = 1000 / STREAM_MAX_FPS;
  uint32_t frame_n = 0;         // frames since connect
  uint32_t frames_in_log = 0;   // frames since the last log line
  uint32_t last_log_ms = millis();
  char part_buf[160];

  while (true) {
    uint32_t t0 = millis();
    camera_fb_t *fb = camera_grab();
    uint32_t t_grab = millis() - t0;
    if (!fb) {
      Serial.println("[HTTP] camera_grab failed");
      break;
    }
    if (fb->format != PIXFORMAT_JPEG) {
      // camera.cpp always configures JPEG output; anything else is a bug.
      Serial.println("[HTTP] sensor is not producing JPEG");
      camera_release(fb);
      break;
    }

    struct timeval ts;
    gettimeofday(&ts, NULL);
    size_t jpg_len = fb->len;
    size_t hlen = snprintf(part_buf, sizeof(part_buf), STREAM_PART,
                           (unsigned)jpg_len, (int)ts.tv_sec, (int)ts.tv_usec);

    uint32_t t1 = millis();
    bool ok = send_all(fd, part_buf, hlen) && send_all(fd, fb->buf, jpg_len);
    uint32_t t_send = millis() - t1;

    // Always hand the frame back, also when the send failed. A leaked frame
    // buffer wedges the camera for every later client.
    camera_release(fb);

    if (!ok) {
      Serial.printf("[HTTP] stream end after %u frames\n", (unsigned)frame_n);
      break;
    }

    frame_n++;
    frames_in_log++;
    uint32_t since_log = millis() - last_log_ms;
    if (since_log >= 2000) {
      Serial.printf("[HTTP] %.1f fps, last frame: grab=%ums send=%ums size=%uB RSSI=%d\n",
                    frames_in_log * 1000.0f / since_log, (unsigned)t_grab,
                    (unsigned)t_send, (unsigned)jpg_len, WiFi.RSSI());
      frames_in_log = 0;
      last_log_ms = millis();
    }

    // Sleep out the rest of the frame period (rate cap), and always at
    // least one tick so the lwIP / Wi-Fi tasks get to run. Without any
    // yield, ping/RTT to the cam blows up to seconds while the loop runs.
    uint32_t elapsed = millis() - t0;
    uint32_t wait_ms = (elapsed < min_frame_ms) ? (min_frame_ms - elapsed) : 1;
    vTaskDelay(pdMS_TO_TICKS(wait_ms) > 0 ? pdMS_TO_TICKS(wait_ms) : 1);
  }

  // We wrote the response by hand, so httpd must not append anything.
  // Returning an error makes it close the socket, which ends the stream.
  return ESP_FAIL;
}

// =================== Index handler ====================
static esp_err_t index_handler(httpd_req_t *req) {
  static const char *html =
      "<!doctype html><meta charset=utf-8><title>marpy-cam</title>"
      "<style>body{font-family:sans-serif;margin:2em;max-width:40em}</style>"
      "<h1>marpy-cam</h1>"
      "<p>MJPEG: <a href=\"http://marpy-cam.local:81/stream\">"
      "http://marpy-cam.local:81/stream</a> "
      "(also available at the cam IP)</p>";
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}

// =================== Public API =======================
bool http_server_setup() {
  Serial.print("[WiFi] connecting to "); Serial.println(WIFI_SSID);
  if (!connect_wifi()) {
    Serial.println("[WiFi] connect failed");
    return false;
  }
  Serial.print("[WiFi] IP: "); Serial.println(WiFi.localIP());

  if (MDNS.begin(MDNS_HOSTNAME)) {
    MDNS.addService("http", "tcp", 80);
    MDNS.addService("http", "tcp", 81);
    Serial.printf("[mDNS] http://%s.local/  (stream on :81/stream)\n", MDNS_HOSTNAME);
  } else {
    Serial.println("[mDNS] start failed (use the IP instead)");
  }

  // Index server on :80
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 80;
  config.ctrl_port   = 32768;
  config.max_uri_handlers = 4;
  // Force-evict oldest dead/idle connection when full. Without this, half-
  // closed streaming sockets pile up and the cam stops accepting new GETs.
  config.lru_purge_enable = true;
  // 7 is the practical IDF httpd ceiling with default LWIP (CONFIG_LWIP_MAX_SOCKETS=10
  // minus a few reserved). Larger pool plus shorter waits = faster recovery
  // when a client dies mid-stream.
  config.max_open_sockets = 7;
  // 5s send tolerance: the AI-Thinker antenna and crowded 2.4GHz mean a
  // single frame can take >2s to push under load. A tighter timeout fires
  // mid-stream and looks to the bridge like the cam died. recv stays short
  // since stream clients never send anything after the GET.
  config.send_wait_timeout = 5;
  config.recv_wait_timeout = 2;

  if (httpd_start(&s_index_httpd, &config) != ESP_OK) {
    Serial.println("[HTTP] index httpd_start failed");
    return false;
  }
  httpd_uri_t index_uri = {
      .uri = "/", .method = HTTP_GET, .handler = index_handler, .user_ctx = NULL,
  };
  httpd_register_uri_handler(s_index_httpd, &index_uri);

  // Stream server on :81 with its own task (matches the reference)
  config.server_port = 81;
  config.ctrl_port   = 32769;

  if (httpd_start(&s_stream_httpd, &config) != ESP_OK) {
    Serial.println("[HTTP] stream httpd_start failed");
    return false;
  }
  httpd_uri_t stream_uri = {
      .uri = "/stream", .method = HTTP_GET, .handler = stream_handler, .user_ctx = NULL,
  };
  httpd_register_uri_handler(s_stream_httpd, &stream_uri);

  Serial.println("[HTTP] :80/  and  :81/stream  ready");
  return true;
}
