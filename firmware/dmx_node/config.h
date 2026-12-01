// SPDX-License-Identifier: CC-BY-NC-SA-4.0
// Copyright (c) 2026 MattTerz26
// =====================================================================
//  config.h — settings for the Art-Net → DMX node (Raspberry Pi Pico)
//  Edit only this file to adapt the node to your setup.
// =====================================================================
#pragma once

// ---------------------------------------------------------------------
//  Network (PC on Ethernet with static IP 2.0.0.1 / 255.0.0.0, no gateway)
// ---------------------------------------------------------------------
#define NODE_IP        2, 0, 0, 10
#define NODE_MASK      255, 0, 0, 0
#define NODE_GATEWAY   2, 0, 0, 1     // irrelevant on a point-to-point link
#define PC_IP_DEFAULT  2, 0, 0, 1     // where DMX IN is sent until the
                                      // first packet from the PC arrives

// ---------------------------------------------------------------------
//  Art-Net universes (Art-Net numbering, starting at 0).
//  NOTE: in QLC+ "Universe 1" is Art-Net universe 0.
//  Both universes must share the same Net and Sub-Net (bits 14..4).
// ---------------------------------------------------------------------
#define ARTNET_UNIVERSE_OUT  0   // from the PC → DMX outputs A and B (identical)
#define ARTNET_UNIVERSE_IN   1   // from the fader controller → PC

// ---------------------------------------------------------------------
//  Pins (see the wiring diagram)
// ---------------------------------------------------------------------
#define PIN_W5500_MISO  16
#define PIN_W5500_CS    17
#define PIN_W5500_SCK   18
#define PIN_W5500_MOSI  19
#define PIN_W5500_RST   20
#define PIN_W5500_INT   21   // used only if W5500_USE_INT = 1
#define W5500_USE_INT   0    // 0 = polling (simpler for the first test)
#define W5500_SPI_HZ    20000000

#define PIN_DMX_OUT_A   0    // → DI of MAX485 #1 (DE/RE to VCC)
#define PIN_DMX_OUT_B   4    // → DI of MAX485 #2 (DE/RE to VCC)
#define PIN_DMX_IN      5    // ← RO of MAX485 #3 via 1k/2k divider (DE/RE to GND)
#define PIN_LED_STATUS  25   // on-board LED of the Pico 2 (non-W): status
#define PIN_LED_ARTNET  14   // optional, active high (330 ohm to GND)
#define PIN_LED_DMXIN   15   // optional, active high (330 ohm to GND)
#define PIN_BLACKOUT    13   // optional, push button to GND (internal pull-up)
#define USE_EXTRA_LEDS  1    // 0 if you don't fit the LEDs on GP14/GP15
#define USE_BLACKOUT_BTN 1   // 0 if you don't fit the button on GP13

// ---------------------------------------------------------------------
//  Behaviour
// ---------------------------------------------------------------------
// After how many ms without ArtDmx the PC is considered "gone".
#define ARTNET_TIMEOUT_MS      3000

// What to do when the PC is gone and the fader controller is NOT sending:
//   0 = hold the last state ("hold last look")
//   1 = blackout (all channels to 0)
#define ON_LOSS_BLACKOUT       0

// If the PC is gone and the fader controller is sending, the outputs
// follow the controller directly (backup without rewiring).
#define FALLBACK_TO_DMX_IN     1

// Local merge of the controller with the PC (HTP: highest value wins).
// Leave at 0 if the controller is mapped in QLC+ (recommended),
// otherwise the faders would be applied twice.
#define MERGE_DMX_IN_HTP       0

// Minimum interval between two DMX output frames (25 ms ≈ 40 Hz).
// A full 512-channel frame already takes about 23 ms.
#define DMX_FRAME_INTERVAL_MS  25

// After how many ms without valid frames DMX IN is considered disconnected.
#define DMX_IN_TIMEOUT_MS      1000

// Sending DMX IN to the PC: at most every N ms when it changes,
// and in any case every KEEPALIVE ms (Art-Net asks for < 4 s).
#define DMX_IN_SEND_MIN_MS     25
#define DMX_IN_KEEPALIVE_MS    1000

// Names shown by QLC+ and other Art-Net software (short name: max 17 chars).
#define NODE_SHORT_NAME  "Pico DMX Node"
#define NODE_LONG_NAME   "Raspberry Pi Pico DMX Lights Controller"
#define FW_VERSION       1
