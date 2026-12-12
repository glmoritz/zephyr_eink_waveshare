# E-ink display: assembly guide

This guide is for the case in `Case-v2.FCStd`: key plates (2026-12-11) and the
wiring plan (2026-12-11). The pictures come from the model.

From step 1 onward, the shell lies **screen face down** on the table, and you build up
through the open back. Every wire runs in the 3 mm gap between the support's underside
and the lid. Nothing is printed around a wire; the lid closes over it.

## Parts and hardware

| Part | Qty | Material | Notes |
|---|---|---|---|
| Shell (OuterShell) | 1 | PLA | Screen face down. |
| Support (IntermediateSupport) | 1 | PLA | Flat. Front-switch pockets, plate rails, MCP23017 pocket. |
| Back lid (BackLid) | 1 | PLA | Outside face down. Key posts, battery tray. |
| Top switch bar (TopSwitchBar) | 1 | PLA | Open side down, no supports. Holds the 7 top switches. |
| Top key plate (TopKeyPlate) | 1 | **PETG** | Flat. 7 keys on flexure arms. |
| Front key plates A and B | 1 + 1 | **PETG** | Flat. A = front keys 1–2, B = keys 3–8. |
| Tact switch 6×6 mm THT, 4.3 mm tall | 15 | | 7 on top, 8 on the front. |
| Waveshare ESP32-S3 e-paper 3.97 board | 1 | | |
| LiPo 43 × 24.6 × 8.9 mm, leads from one corner | 1 | | MX1.25 plug for the BAT connector. |
| MCP23017 module (CJMCU-2317 type, 27 × 21 mm) | 1 | | Without header pins: wires go straight into the holes. |
| M2.5 × 12, pan or low head | 4 | | Lid → support → board standoffs. |
| Round-head self-tapping screw | 4 | | Side walls into the lid, 2 per side. |
| Wire 30 AWG (Kynar) | ~1.5 m | | Keys and board cable. |
| Bare tinned copper wire, 0.5–0.6 mm | ~20 cm | | The two GND buses. |
| Kapton tape, 0.5 mm double-sided foam tape | | | |

Plates (`case/tools/build.sh`): `keyplates-petg`, `reprint-2` (the PLA parts that
changed) and `full` (all PLA parts).

**Tools:** soldering iron with a fine tip, multimeter, small screwdriver.

## How the keys work

![Top key plate](img/keyplates_top.png)
![Front key plates](img/keyplates_front.png)

Each key is a paddle on PETG flexure arms, part of one plate. There are no loose caps and
no springs. The arms bend in the print plane, so the layers don't take the load. The
switch actuator presses 0.2 mm into its paddle, so nothing rattles, and the switch body
is the hard stop.

![Top key section](img/top_key_section.png)
![Front key section](img/front_key_section.png)

## Before you start

- **Check the switches.** Beep the legs at rest. On a standard 6×6 switch, the legs facing
  each other across the body (6.5 mm apart) are always connected. Pressing joins the two
  pairs. The wiring below uses one pair as GND and the other as the signal.
- **Check the MCP23017 module.**
  - A0, A1 and A2 must read 0 V and RESET must read VCC. If they float, bridge them on
    the module.
  - Measure from the back face (no chip) to the top of the tallest part on the chip side.
    It must be 4.5 mm or less; the reference module measures 3.5 mm.
  - The back face doesn't have to be flat once it's wired. Only a 9 mm band between the
    two pin rows touches the support. The joints and wire ends sit in open slots over
    the rows (see Step 6).
- **Pre-wire the 7 top switches.** Solder a 30 AWG wire, about 15 cm long, to one
  **upper** leg of each switch. The lower legs get the GND bus later.

## Wiring plan

![Wiring plan](img/wiring_plan.png)

The drawing is the case seen from the back with the lid off, so USB-C is on the **left**.

| From | To the MCP23017 module |
|---|---|
| Front keys F1–F8 (left to right seen from the front), back leg | A0–A7 |
| Top keys T1–T7 (left to right seen from the front), upper leg | B0–B6 |
| Front GND bus: bare wire over all the front-row legs | GND on the 2×10 row |
| Top GND bus: bare wire in the bar's groove, on the lower legs | the same GND hole |
| Board 3V3 / GND / SDA / SCL test points | 1×10 VCC / GND / SI / SCK |
| Board GP1 test point | ITA |

- Power the module from **3V3, never 5V**. At 5V the MCP would drive SDA, SCL and INT
  above the ESP32's 3.3 V limit.
- INT goes on GP1, not GP0: GP0 is the BOOT pin, and a low level at reset would start
  download mode.
- The board's test points are in the corner between the SD socket and the board top
  edge: 5V GND 3V3 RX TX SDA SCL GP0 GP1.
- **Firmware:** `int-gpios` moves from GPIO4 to GPIO1. The keys that were on GPIO5–8 move
  to MCP pins 8–14. Zephyr's driver sets IOCON.MIRROR, so ITA covers both ports.

---

## Steps

### Step 1: front key plates
- Lay the shell screen face down.
- Drop plate A (keys 1–2) and plate B (keys 3–8) stems first into the front button
  holes. Seen from the back, plate A is on the **right**.

### Step 2: e-paper board
![Step 2](img/step04.png)

- Lower the board **display side down** onto the ledge around the screen window, with
  USB-C toward the USB hole.
- Solder the 5-wire board cable (3V3, GND, SDA, SCL, GP1, about 12 cm) to the test
  points. Lay it flat toward the middle of the board.
- Plug the battery into **BAT**: the MX1.25 connector nearest the USB side.

### Step 3: support and front switches
- Put the 8 front switches into the support's pockets, legs through the slots.
- Lower the support onto the board, so its corner bosses sit on the standoffs. Its rails
  clamp the front plate frames, and each switch now presses its paddle.
- Feed the battery lead and the board cable past the support: the plug passes under the
  2 mm strip above the battery opening.

### Step 4: front wiring
- **GND bus:** solder one bare wire across all the front-row legs (the ones nearest the
  front wall), F1 to F8. At F8, continue it in insulated wire to the module position: up
  the corridor between F8 and the corner pillar.
- **Signals:** solder a 30 AWG wire to one back-row leg of each switch. Run all 8 along
  the band between the two leg rows to the right corner seen from the front (left seen
  from the back), then up the same corridor.
- Tape the bundle to the support with Kapton. Keep it in that band, in front of the lid
  pads, so the pads can't pinch it.

### Step 5: top key plate and switch bar
- Stand the top key plate against the inside of the top wall, stems through the 7 holes.
- Slide the pre-wired switches into the bar's pockets from below, actuators toward the
  front edge. The wires leave through the back of the lead channels.
- Lower the bar into the long cut-out, about 0.5 mm away from the key plate, then push it
  against the plate. The switch actuators now press the paddles.
- **GND bus:** lay one bare wire along the groove in the bar's underside. It touches every
  lower leg. Solder it to each switch from below. At T7, continue it in insulated wire
  with the signals.
- Bring the 7 signal wires straight back from each switch, where the gaps between the
  lid posts will be. Run them along the 2 mm strip above the battery opening to the
  right side seen from the front, then down to the module.
- Bring the board cable down through the gap behind the bar, between the post positions
  of T6 and T7.

### Step 6: MCP23017 module
![Fixture details](img/wiring_details.png)

- Cut every wire to the module position with about 25 mm of slack. Strip them and insert
  them from the **chip side**. Solder them on the back.
- Trim every wire end on the back to **1.5 mm or less**. The ends point up through the
  slots toward the board; at the USB end the USB socket is 4.2 mm above the back face.
- If the module's A0–A2 / RESET aren't strapped, add those jumpers now.
- Turn the module chip side toward you (toward the lid) and press it into its pocket. The
  six crush ribs hold it, and its back rests on the band between the pin rows. The joints
  sit in the slots (7.5 mm wide over the 2×10, 4.6 mm over the 1×10), so a blob or a bent
  wire end there doesn't tilt it. If it won't go in square, look for solder outside the
  rows. The chip ends up about 1.1 mm above the lid. The 2×10 row faces the front keys and VCC/GND faces the USB end.
- Fold the slack into the gap and tape it.

### Step 7: battery and lid
- Put 0.5 mm double-sided foam tape on the battery and press it into the lid tray. The
  lead corner goes into one of the two open top corners; flip the battery over if
  needed.
- Close the lid, leaving the battery lead slack folded beside the tray. Three things
  must line up:
  - the posts drop behind the switch bar, between the wires;
  - the side blocks pass through the notches in the support;
  - the pads touch the underside of the support under the front keys.
- Make sure no wire is caught under a post, pad or the lid edge.

### Step 8: lid screws
![Step 8](img/step11.png)

- Put 4 × **M2.5 × 12** screws through the counterbored holes in the lid corners, into
  the board standoffs. Tighten gently.

### Step 9: side screws
![Step 9](img/step12.png)

- Put the 4 round-head screws through the side walls, 2 per side, into the lid blocks.

### Step 10: test
- Press every key: each should click and spring back, with no rattle at rest.
- With the firmware: all 15 keys report, and an i2c scan shows 0x20.

---

## Taking it apart

1. Remove the 4 side screws and the 4 lid screws.
2. Lift the lid: the battery comes with it. Unplug the battery.
3. Lift the module out of its pocket. The wires stay soldered, so it hangs on its slack.
4. Lift out the switch bar, then the top key plate.
5. Unsolder the board cable if needed. Lift out the support, then the board and the
   front plates.

## Assumptions to check

- The switches are 6×6 THT, 4.3 mm tall, and their legs are connected as described above.
- The module layout: pins at 2.54 mm pitch, 2.07 mm from the short edges, rows 1.3 and
  3.84 mm from the long edges. On the 2×10 row, A is the outer row (from the pin order
  given); if not, just swap the A and B wires. The slots leave more than 3 mm on the
  inner side of each row, so a row that is off by up to about 2 mm still clears.
- The key plates are designed around PETG. Flexure strain is about 0.6 % on the top keys
  and up to 1.5 % on front key 1.
