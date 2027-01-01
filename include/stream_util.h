// Small helpers shared by the two ways the cam can ship frames:
// http_server.cpp (MJPEG over HTTP) and dongle_link.cpp (push to the dongle).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <lwip/sockets.h>

// Cap on the stream rate. The sensor can deliver more, but the cam shares
// the 2.4 GHz channel with the robot's own ESP32, and every frame we send is
// airtime the driving commands cannot use. 20 fps is smooth for teleop.
static const uint32_t STREAM_MAX_FPS = 20;

// Write the whole buffer to a TCP socket. send() may accept only part of it,
// and fails (returns <= 0) when the other side is gone or when nothing could
// be sent before the socket's send timeout.
static inline bool send_all(int fd, const void *data, size_t len) {
  const char *p = (const char *)data;
  while (len > 0) {
    int n = send(fd, p, len, 0);
    if (n <= 0) return false;
    p   += n;
    len -= (size_t)n;
  }
  return true;
}
