// Dongle mode: the cam talks to the MARPY USB dongle instead of your home
// Wi-Fi. Nothing to type in: the cam pairs with the dongle once, remembers
// it in flash, and from then on joins the dongle's private network on every
// power-up and pushes JPEG frames to it.
//
// Built only in the `esp32cam_dongle` PlatformIO environment. The protocol
// lives in lib/marpy_link/marpy_link.h.
#pragma once

#include <stdbool.h>

// Join the paired dongle's network. If the cam is not paired yet, or cannot
// find its dongle, ask nearby dongles to pair (this can reboot the cam).
// Returns once the cam is on the dongle's network.
void dongle_link_setup();

// Push frames to the dongle for as long as the connection lasts. Call from
// loop(); it returns when the connection drops so loop() can call it again.
void dongle_link_stream();
