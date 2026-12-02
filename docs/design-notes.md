# Design notes

Design choices and practical advice that don't live in the code. For the current pinout, [`config.h`](../firmware/dmx_node/config.h) and the [wiring diagram](../hardware/wiring-diagram-it.pdf) are authoritative.

## Network

- PC connected to the node with a direct Ethernet cable, static IP **with no gateway** (PC `2.0.0.1/255.0.0.0`, node `2.0.0.10`). The PC can use Wi-Fi for internet at the same time.
- In QLC+ the Art-Net output goes on the Ethernet interface, preferably **unicast** to the node's IP.
- Possible future feature: Enttec DMX USB Pro emulation over USB (supported by QLC+).

## Power (total draw about 300 mA)

- **5 V** input, for example a USB-C panel socket with a PD trigger board set to 5 V (many chargers don't provide 12 V). Measure the trigger's output before connecting the board.
- 5 V → W5500 5V pin (about 130 mA).
- 5 V → **1N5819 Schottky → VSYS** of the Pico (pin 39). The micro-USB can stay connected for programming without conflicts.
- The MAX485s are powered at **5 V**. The Pico's 3.3 V on DI is enough (VIH about 2 V).
- Common ground; an electrolytic capacitor (100 µF ideal, 10 µF is fine given the low draw, rated ≥ 10 V) + 100 nF ceramic on the 5 V rail, close to the W5500.
- In use, the Pico's VBUS is at 0 V.

## Transceivers

- **Outputs (×2)**: DE and RE tied together to VCC. Desolder the on-board 120 Ω (on the common blue modules it is R7, marked "121"). One transceiver per branch: isolated faults and 32 unit loads per branch.
- **Input (×1)**: DE and RE tied together to GND. Keep the on-board 120 Ω, because the node is the end of the line coming from the controller. The RO output (5 V) goes to the Pico through a 1 kΩ / 2 kΩ divider.
- **Never use AutoDirection modules** (only VCC/TX/RX/GND) on the outputs: they leave the line floating on "1" bits and cause flicker. A MAX13487 can only be used as an input.
- Pico 2 (RP2350), erratum **E9**: don't use internal pull-downs on inputs.
- Possible upgrade: isolated transceivers (ADM2483 / ADM2587E) on the outputs.