# Firmware: Art-Net → DMX node (Raspberry Pi Pico)

First version. It compiles with Arduino-Pico 6.4.0 and has been bench-tested (QLC+ and a GP0 → GP5 loopback), but not yet with real fixtures.

## What it does

- Receives **ArtDmx** packets for Art-Net universe **0** from the PC (QLC+) and sends them **identically** to two DMX outputs: **A on GP0**, **B on GP4**, each with its own MAX485.
- Reads **DMX IN** on **GP5** (fader controller) and sends it to the PC as ArtDmx on Art-Net universe **1**. In QLC+ you map it as a control surface.
- Answers **ArtPoll**, so QLC+ finds the node by itself (name "Pico DMX Node").
- **Backup**: if the PC stops sending Art-Net for 3 s and the controller is transmitting, the outputs follow the controller directly. With neither PC nor controller, the last state is held.
- **Blackout button** on GP13 (press once to black out everything, press again to restore).
- **LEDs**: GP25 general status, GP14 Art-Net received, GP15 DMX IN present.

Everything is set in `config.h` (IP, universes, pins, timeouts, behaviour). The DMX driver is in `dmx_pio.h`.

## Design choices

**Arduino (C++) with Earle Philhower's Arduino-Pico core**, rather than MicroPython or the bare Pico SDK:
- DMX has tight timing (break of at least 88 µs, 250 kbit/s, 512 channels roughly every 25 ms). In C++ with PIO and DMA the CPU stays almost idle; in MicroPython it is doable but fragile alongside networking.
- The core already includes the **W5500lwIP** driver (full lwIP TCP/IP stack, so UDP, ping, broadcast), **dual-core** support (`setup1()`/`loop1()`) and supports the **Pico 2 (RP2350)**.
- The Arduino IDE is easier to install and use than the Pico SDK with CMake.

**Libraries**
- `W5500lwIP` + `WiFiUdp` (bundled with the core): network and UDP.
- **Custom PIO DMX driver** (`dmx_pio.h`) instead of the Pico-DMX library, whose RP2350 support is not confirmed. It uses only the Pico SDK bundled with the core, so **no libraries to install**. The PIO generates the bits at 250 kbit/s, DMA feeds it the data, and the CPU only does the break (120 µs) and MAB (12 µs). On the input, the PIO detects the break from the missing stop bit, so it also accepts controllers that send fewer than 512 channels. Since the input has no bias resistors, the firmware only accepts DMX IN after 3 consecutive frames with start code 0, at least 8 channels and the same length: this way noise on an unplugged cable doesn't trigger the backup.
- **Hand-written Art-Net** instead of a library: only three packets are needed (ArtDmx, ArtPoll, ArtPollReply), which avoids extra dependencies and keeps everything under control.

**Core split**
- **Core 0**: network. lwIP is not thread-safe, so all traffic stays on one core.
- **Core 1**: DMX. The two outputs use two PIO0 state machines, the input one PIO1 state machine. The cores exchange the universe buffer through a critical section.

**Art-Net rather than sACN**: QLC+ supports both, but Art-Net has automatic discovery (ArtPoll) and is also used to send DMX IN back to the PC. sACN can be added later.

## Hardware assumptions (to be verified)

1. Pinout as in the wiring diagram: W5500 on spi0 (SCK GP18, MOSI GP19, MISO GP16, CS GP17, RST GP20), INT GP21 wired but **not used** (polling, `W5500_USE_INT 0`).
2. Output MAX485s with **DE/RE tied to VCC**, input with **DE/RE tied to GND** and RO to GP5 through a 1k/2k divider.
3. **Pico 2 without wireless** (RP2350, on-board LED on GP25). The code also works on a Pico 1 (RP2040).
4. Erratum **RP2350-E9**: no pin uses the internal pull-down. GP13 uses the pull-up, GP5 has no pull because it is driven by the divider.
5. The state machines run at 1 MHz derived from the system clock (150 MHz on the Pico 2): if you change the clock in the Tools menu they adapt automatically.

## Installation

1. Arduino IDE → Preferences → Additional boards manager URLs:
   `https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json`
2. Boards Manager → install **"Raspberry Pi Pico/RP2040/RP2350"** (Earle Philhower).
3. No libraries to install.
4. Open `dmx_node/dmx_node.ino` (the folder must have the same name as the file).
5. Tools → Board: **Raspberry Pi Pico 2**. Tools → IP/Bluetooth Stack: **IPv4 Only**.
6. Upload (the first time, hold BOOTSEL while plugging in the micro-USB).

## Testing, step by step

1. **Pico + W5500 only**. Serial monitor at 115200: it should print IP and MAC. From the PC (Ethernet at 2.0.0.1/255.0.0.0) run `ping 2.0.0.10`.
2. **QLC+**: Inputs/Outputs → Universe 1 → **Art-Net** output on the 2.0.0.1 interface; the node should appear in the list. Set the destination IP to **2.0.0.10** (unicast). Moving a fader, the ArtDmx counter on the serial monitor should increase and the GP14 LED should light up.
3. **Outputs**: one fixture at a time on A and on B (with a 120 Ω terminator at the end of the line). If you have an oscilloscope or logic analyser, check GP0: a low break of about 120 µs, then 4 µs bits.
4. **DMX IN**: connect the fader controller; the GP15 LED lights up. In QLC+ add a second universe with **Art-Net input, universe 1** and use "Configure → Profiles/Auto-detect" on the faders.
5. **Backup**: close QLC+ with the controller on; after 3 s the fixtures should follow the faders.

## Universe numbering

QLC+ counts universes from 1, Art-Net from 0: **QLC+ "Universe 1" = Art-Net universe 0**.
