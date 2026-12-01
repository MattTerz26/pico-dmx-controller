// SPDX-License-Identifier: CC-BY-NC-SA-4.0
// Copyright (c) 2026 MattTerz26
// =====================================================================
//  Raspberry Pi Pico DMX Lights Controller
//  Art-Net → DMX512 node for Raspberry Pi Pico (RP2040 / RP2350)
//
//  - Receives ArtDmx from the PC (QLC+) over W5500 Ethernet, OUT universe.
//  - Generates DMX512 on two identical outputs (GP0 and GP4) using PIO.
//  - Blackout button (GP13): press once to black out, press again
//    to return to normal.
//  - Reads a DMX IN (fader controller) and sends it to the PC as ArtDmx
//    on the IN universe, so QLC+ can use it as a control surface.
//  - Answers ArtPoll, so QLC+ discovers the node automatically.
//
//  Core 0: network (lwIP is not thread-safe: all traffic stays here).
//  Core 1: DMX (outputs on PIO0 + DMA, input on PIO1 + interrupt).
//
//  Environment: Arduino IDE + "Raspberry Pi Pico/RP2040/RP2350" core
//               by Earle Philhower, board "Raspberry Pi Pico 2".
//               No external libraries: PIO DMX is in dmx_pio.h.
//  Settings to edit: config.h
// =====================================================================

#include <SPI.h>
#include <W5500lwIP.h>
#include <WiFiUdp.h>
#include "dmx_pio.h"
#include <pico/critical_section.h>
#include "config.h"

// ---------------------------------------------------------------------
//  Art-Net constants
// ---------------------------------------------------------------------
static const uint16_t ARTNET_PORT       = 6454;
static const uint16_t OP_POLL           = 0x2000;
static const uint16_t OP_POLL_REPLY     = 0x2100;
static const uint16_t OP_DMX            = 0x5000;
static const uint8_t  ARTNET_ID[8]      = {'A','r','t','-','N','e','t',0};
static const size_t   ARTDMX_HEADER     = 18;
static const size_t   POLL_REPLY_LEN    = 239;

static const uint16_t DMX_CHANNELS      = 512;

// ---------------------------------------------------------------------
//  State shared between the two cores (protected by a critical section)
// ---------------------------------------------------------------------
static critical_section_t shared_lock;
static uint8_t  artnet_buf[DMX_CHANNELS];       // last universe from the PC
static volatile uint32_t last_artnet_ms = 0;    // 0 = never received
static volatile bool core0_ready = false;
static volatile bool blackout_forced = false;  // blackout button
static volatile uint8_t dmx_init_errors = 0;   // bit0 OUT A, bit1 OUT B, bit2 IN

// Written by the DMX IN interrupt (core 1), read by core 0 to
// forward it to the PC. dmxin_buf[0] = channel 1.
static volatile uint8_t dmxin_buf[DMX_CHANNELS];
static volatile uint32_t last_dmxin_ms = 0;     // last valid frame

// ---------------------------------------------------------------------
//  Objects
// ---------------------------------------------------------------------
#if W5500_USE_INT
Wiznet5500lwIP eth(PIN_W5500_CS, SPI, PIN_W5500_INT);
#else
Wiznet5500lwIP eth(PIN_W5500_CS, SPI);
#endif
WiFiUDP udp;

dmxpio::Output dmx_out[2];     // [0] = output A, [1] = output B
dmxpio::Input  dmx_in;

static uint8_t   rx_packet[600];
static IPAddress pc_ip(PC_IP_DEFAULT);
static uint8_t   node_mac[6];
static uint8_t   dmxin_seq = 1;

// Statistics for the serial monitor
static uint32_t stat_artdmx = 0, stat_poll = 0, stat_dmxin_sent = 0;

// ---------------------------------------------------------------------
//  Helpers
// ---------------------------------------------------------------------
static inline bool recent(uint32_t stamp, uint32_t timeout) {
  return stamp != 0 && (uint32_t)(millis() - stamp) < timeout;
}

static inline bool artnet_active() { return recent(last_artnet_ms, ARTNET_TIMEOUT_MS); }
static inline bool dmxin_active()  { return recent(last_dmxin_ms,  DMX_IN_TIMEOUT_MS); }

static inline uint16_t rd16le(const uint8_t *p) { return p[0] | (p[1] << 8); }
static inline uint16_t rd16be(const uint8_t *p) { return (p[0] << 8) | p[1]; }

// =====================================================================
//  CORE 0 — network
// =====================================================================
void setup() {
  critical_section_init(&shared_lock);
  memset(artnet_buf, 0, sizeof(artnet_buf));
  core0_ready = true;                     // core 1 may start from here on

  pinMode(PIN_LED_STATUS, OUTPUT);
#if USE_EXTRA_LEDS
  pinMode(PIN_LED_ARTNET, OUTPUT);
  pinMode(PIN_LED_DMXIN, OUTPUT);
#endif
#if USE_BLACKOUT_BTN
  pinMode(PIN_BLACKOUT, INPUT_PULLUP);
#endif
  Serial.begin(115200);
  delay(1500);                            // time to open the serial monitor
  Serial.println(F("\n=== Raspberry Pi Pico DMX Lights Controller ==="));

  // W5500 hardware reset
  pinMode(PIN_W5500_RST, OUTPUT);
  digitalWrite(PIN_W5500_RST, LOW);
  delay(10);
  digitalWrite(PIN_W5500_RST, HIGH);
  delay(200);

  SPI.setRX(PIN_W5500_MISO);
  SPI.setSCK(PIN_W5500_SCK);
  SPI.setTX(PIN_W5500_MOSI);
  eth.setSPISpeed(W5500_SPI_HZ);

  eth.config(IPAddress(NODE_IP), IPAddress(NODE_GATEWAY), IPAddress(NODE_MASK));
  if (!eth.begin()) {
    Serial.println(F("ERROR: W5500 not responding. Check SPI, CS, RST and the 5 V supply."));
    while (true) {                        // fast blinking = Ethernet error
      digitalWrite(PIN_LED_STATUS, !digitalRead(PIN_LED_STATUS));
      delay(100);
    }
  }
  eth.macAddress(node_mac);

  Serial.print(F("IP: "));   Serial.println(eth.localIP());
  Serial.printf("MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
                node_mac[0], node_mac[1], node_mac[2],
                node_mac[3], node_mac[4], node_mac[5]);
  Serial.printf("OUT universe %d, IN universe %d\n",
                ARTNET_UNIVERSE_OUT, ARTNET_UNIVERSE_IN);

  udp.begin(ARTNET_PORT);
}

// ---------------------------------------------------------------------
//  ArtPollReply: describes the node with 2 ports (0 = output, 1 = input)
// ---------------------------------------------------------------------
static void send_poll_reply(const IPAddress &dest) {
  uint8_t r[POLL_REPLY_LEN];
  memset(r, 0, sizeof(r));
  IPAddress ip = eth.localIP();

  memcpy(r, ARTNET_ID, 8);
  r[8]  = OP_POLL_REPLY & 0xFF;  r[9] = OP_POLL_REPLY >> 8;
  r[10] = ip[0]; r[11] = ip[1]; r[12] = ip[2]; r[13] = ip[3];
  r[14] = ARTNET_PORT & 0xFF;    r[15] = ARTNET_PORT >> 8;
  r[16] = 0;                     r[17] = FW_VERSION;
  r[18] = (ARTNET_UNIVERSE_OUT >> 8) & 0x7F;     // Net
  r[19] = (ARTNET_UNIVERSE_OUT >> 4) & 0x0F;     // Sub-Net
  r[20] = 0x00;                  r[21] = 0xFF;   // OEM unknown
  r[22] = 0;                                     // UBEA
  r[23] = 0xD0;                                  // Status1: indicators normal
  r[24] = 0xF0;                  r[25] = 0x7F;   // ESTA 0x7FF0 = prototype
  strncpy((char *)&r[26], NODE_SHORT_NAME, 17);
  strncpy((char *)&r[44], NODE_LONG_NAME, 63);
  snprintf((char *)&r[108], 64, "#0001 [%04lu] ArtDmx %lu, DMX IN %s",
           (unsigned long)(stat_poll % 10000), (unsigned long)stat_artdmx,
           dmxin_active() ? "active" : "absent");
  r[172] = 0;  r[173] = 2;                       // NumPorts
  r[174] = 0x80;                                 // port 0: DMX512 output
  r[175] = 0x40;                                 // port 1: DMX512 input
  r[179] = dmxin_active()  ? 0x80 : 0x00;        // GoodInput port 1
  r[182] = artnet_active() ? 0x80 : 0x00;        // GoodOutputA port 0
  r[187] = ARTNET_UNIVERSE_IN  & 0x0F;           // SwIn port 1
  r[190] = ARTNET_UNIVERSE_OUT & 0x0F;           // SwOut port 0
  r[200] = 0x00;                                 // Style: StNode
  memcpy(&r[201], node_mac, 6);
  r[207] = ip[0]; r[208] = ip[1]; r[209] = ip[2]; r[210] = ip[3]; // BindIp
  r[211] = 1;                                    // BindIndex
  r[212] = 0x08;                                 // Status2: 15-bit Port-Address

  udp.beginPacket(dest, ARTNET_PORT);
  udp.write(r, sizeof(r));
  udp.endPacket();
}

// ---------------------------------------------------------------------
//  Incoming packet handling
// ---------------------------------------------------------------------
static void handle_artdmx(const uint8_t *p, int len) {
  if (len < (int)ARTDMX_HEADER) return;
  uint16_t port_addr = p[14] | ((p[15] & 0x7F) << 8);   // SubUni + Net
  if (port_addr != ARTNET_UNIVERSE_OUT) return;
  uint16_t n = rd16be(&p[16]);
  if (n == 0 || n > DMX_CHANNELS) return;
  if ((int)(ARTDMX_HEADER + n) > len) n = len - ARTDMX_HEADER;

  critical_section_enter_blocking(&shared_lock);
  memcpy(artnet_buf, &p[ARTDMX_HEADER], n);   // channels beyond n keep their value
  last_artnet_ms = millis() | 1;              // |1: never 0 after the first packet
  critical_section_exit(&shared_lock);

  stat_artdmx++;
}

static void poll_network() {
  int size;
  while ((size = udp.parsePacket()) > 0) {
    int len = udp.read(rx_packet, sizeof(rx_packet));
    if (len < 12 || memcmp(rx_packet, ARTNET_ID, 8) != 0) continue;

    IPAddress from = udp.remoteIP();
    if (from == eth.localIP()) continue;      // our own broadcast

    uint16_t op = rd16le(&rx_packet[8]);
    switch (op) {
      case OP_DMX:
        pc_ip = from;                          // learn the PC's IP
        handle_artdmx(rx_packet, len);
        break;
      case OP_POLL:
        pc_ip = from;
        stat_poll++;
        send_poll_reply(from);
        break;
      default:
        break;                                 // other OpCodes ignored
    }
  }
}

// ---------------------------------------------------------------------
//  Forwarding DMX IN to the PC
// ---------------------------------------------------------------------
static void forward_dmx_in() {
  static uint8_t  last_sent[DMX_CHANNELS];
  static uint32_t last_send_ms = 0;
  static uint8_t  pkt[ARTDMX_HEADER + DMX_CHANNELS];

  if (!dmxin_active()) return;
  uint32_t now = millis();
  if ((uint32_t)(now - last_send_ms) < DMX_IN_SEND_MIN_MS) return;

  // Copy (the interrupt may write meanwhile: at worst one mixed frame,
  // harmless for faders).
  uint8_t snapshot[DMX_CHANNELS];
  for (int i = 0; i < DMX_CHANNELS; i++) snapshot[i] = dmxin_buf[i];

  bool changed = memcmp(snapshot, last_sent, DMX_CHANNELS) != 0;
  if (!changed && (uint32_t)(now - last_send_ms) < DMX_IN_KEEPALIVE_MS) return;

  memcpy(pkt, ARTNET_ID, 8);
  pkt[8]  = OP_DMX & 0xFF;  pkt[9] = OP_DMX >> 8;
  pkt[10] = 0;              pkt[11] = 14;          // protocol version
  pkt[12] = dmxin_seq;                              // Sequence 1..255
  dmxin_seq = (dmxin_seq == 255) ? 1 : dmxin_seq + 1;
  pkt[13] = 1;                                      // Physical: port 1
  pkt[14] = ARTNET_UNIVERSE_IN & 0xFF;              // SubUni
  pkt[15] = (ARTNET_UNIVERSE_IN >> 8) & 0x7F;       // Net
  pkt[16] = DMX_CHANNELS >> 8;  pkt[17] = DMX_CHANNELS & 0xFF;
  memcpy(&pkt[ARTDMX_HEADER], snapshot, DMX_CHANNELS);

  udp.beginPacket(pc_ip, ARTNET_PORT);
  udp.write(pkt, sizeof(pkt));
  udp.endPacket();

  memcpy(last_sent, snapshot, DMX_CHANNELS);
  last_send_ms = now;
  stat_dmxin_sent++;
}

// ---------------------------------------------------------------------
//  Status LED (GP25):
//    very fast blinking    = blackout active (button)
//    steady on             = Art-Net received
//    slow blinking         = no Art-Net, DMX IN present (backup mode)
//    short flash every 2 s = powered, waiting for the PC
//  Optional LEDs: GP14 = Art-Net received, GP15 = DMX IN present.
// ---------------------------------------------------------------------
static void update_led() {
  uint32_t t = millis();
  bool on;
  if (blackout_forced)      on = (t / 100) % 2;
  else if (artnet_active()) on = true;
  else if (dmxin_active())  on = (t / 500) % 2;
  else                      on = (t % 2000) < 60;
  digitalWrite(PIN_LED_STATUS, on);
#if USE_EXTRA_LEDS
  digitalWrite(PIN_LED_ARTNET, artnet_active());
  digitalWrite(PIN_LED_DMXIN,  dmxin_active());
#endif
}

// Debounced blackout button: each press toggles the state.
static void poll_button() {
#if USE_BLACKOUT_BTN
  static bool     stable = true;        // true = released (pull-up)
  static bool     last_read = true;
  static uint32_t changed_ms = 0;
  bool r = digitalRead(PIN_BLACKOUT);
  if (r != last_read) { last_read = r; changed_ms = millis(); }
  if (r != stable && millis() - changed_ms > 30) {
    stable = r;
    if (!stable) {                      // press edge
      blackout_forced = !blackout_forced;
      Serial.println(blackout_forced ? F("BLACKOUT on") : F("Blackout off"));
    }
  }
#endif
}

static void print_stats() {
  static uint32_t last = 0;
  if (millis() - last < 5000) return;
  last = millis();
  if (dmx_init_errors)
    Serial.printf("ERROR starting DMX (PIO): %s%s%s\n",
                  (dmx_init_errors & 1) ? "OUT A " : "",
                  (dmx_init_errors & 2) ? "OUT B " : "",
                  (dmx_init_errors & 4) ? "IN" : "");
  Serial.printf("ArtDmx %lu | ArtPoll %lu | DMX IN sent %lu | PC %s | Art-Net %s | DMX IN %s\n",
                (unsigned long)stat_artdmx, (unsigned long)stat_poll,
                (unsigned long)stat_dmxin_sent, pc_ip.toString().c_str(),
                artnet_active() ? "OK" : "absent",
                dmxin_active() ? "OK" : "absent");
}

void loop() {
  poll_network();
  forward_dmx_in();
  poll_button();
  update_led();
  print_stats();
}

// =====================================================================
//  CORE 1 — DMX
// =====================================================================
static void __not_in_flash_func(on_dmx_in_frame)(const uint8_t *ch, uint16_t n) {
  // Called in interrupt context for every valid frame (start code 0). If
  // the controller sends fewer than 512 channels, the rest keep their value.
  for (uint16_t i = 0; i < n; i++) dmxin_buf[i] = ch[i];
  last_dmxin_ms = millis() | 1;
}

void setup1() {
  while (!core0_ready) tight_loop_contents();

  // Outputs on PIO0 (one state machine each), input on PIO1.
  uint8_t err = 0;
  if (!dmx_out[0].begin(PIN_DMX_OUT_A, pio0)) err |= 1;
  if (!dmx_out[1].begin(PIN_DMX_OUT_B, pio0)) err |= 2;
  if (!dmx_in.begin(PIN_DMX_IN, pio1, on_dmx_in_frame)) err |= 4;
  dmx_init_errors = err;   // printed by core 0 with the statistics
}

void loop1() {
  static uint8_t  frame[DMX_CHANNELS + 1];   // frame[0] = start code 0
  static uint32_t last_frame_ms = 0;

  if (!dmx_out[0].idle() || !dmx_out[1].idle()) return;
  uint32_t now = millis();
  if ((uint32_t)(now - last_frame_ms) < DMX_FRAME_INTERVAL_MS) return;
  last_frame_ms = now;

  frame[0] = 0x00;
  bool pc  = artnet_active();
  bool in  = dmxin_active();

  if (blackout_forced) {
    memset(&frame[1], 0, DMX_CHANNELS);
  } else if (pc) {
    critical_section_enter_blocking(&shared_lock);
    memcpy(&frame[1], artnet_buf, DMX_CHANNELS);
    critical_section_exit(&shared_lock);
#if MERGE_DMX_IN_HTP
    if (in) {
      for (int i = 1; i <= DMX_CHANNELS; i++)
        if (dmxin_buf[i - 1] > frame[i]) frame[i] = dmxin_buf[i - 1];
    }
#endif
  } else if (FALLBACK_TO_DMX_IN && in) {
    for (int i = 1; i <= DMX_CHANNELS; i++) frame[i] = dmxin_buf[i - 1];
  } else if (ON_LOSS_BLACKOUT && last_artnet_ms != 0) {
    memset(&frame[1], 0, DMX_CHANNELS);
  }
  // otherwise: frame stays as last sent (hold last look);
  // at startup, before any data, everything is 0.

  // Both outputs read the same buffer via DMA: we don't touch it
  // until both have finished (idle() check at the top).
  dmxpio::send_frame(dmx_out, 2, frame, DMX_CHANNELS + 1);
}
