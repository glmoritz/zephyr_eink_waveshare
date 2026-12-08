# E-ink display: assembly guide

This guide is for the case in `Case-v2.FCStd`. The pictures come from the model. Orange arrows show which way each part moves.

From step 3 onward, the shell lies **screen face down** on the table, and you build up through the open back.

![Parts](img/parts.png)

## Parts and hardware

| Part | Qty | Notes |
|---|---|---|
| Shell (OuterShell) | 1 | Print it screen face down. |
| Support (IntermediateSupport) | 1 | Print it flat. |
| Back lid (BackLid) | 1 | Print it flat with the outside face down. The rib arches bridge up to 6.4 mm. |
| Button bar (TopButtonBar) | 1 | Print it **open side down**, with the end wings on the bed. It needs no supports. |
| Top cap | 7 | Print stem-down with tree supports; the flange then overhangs about 1.3 mm. Each flange has two spring tongues with bumps on the back. |
| Front cap | 8 | Print flange down. Each flange has two thin spring tongues with bumps on top. Cap 2 has a notched inner edge to clear the board's joystick. |
| Tact switch 6×6 mm THT, 4.3 mm tall | 15 | 7 on top, 8 on the front. |
| Waveshare e-paper board | 1 | |
| Battery | 1 | |
| I2C expander | 1 | |
| M2.5 × 12, pan or low head | 4 | Lid → support → board standoffs. |
| Round-head self-tapping screw (as on the first print) | 4 | Through the side walls into the lid, 2 per side. The seat is a Ø5.0 × 0.5 mm counterbore over a 45° cone, so the head sits flush. |
| Thin wire, solder, double-sided tape | — | |

**Tools:** soldering iron, small screwdriver.

---

## A. Button-bar sub-assembly (on the bench)

### Step 1: switches into the bar
![Step 1](img/step01.png)

- First solder wires to the legs of each of the 7 top switches.
- Hold the bar **open side up**.
- Drop each switch into its pocket with the actuator facing the slotted front edge.
- The legs go into the side channels, and the wires leave through the open bottom or back of those channels.

### Step 2: caps into the bar
![Step 2](img/step02.png)

- Slide a top cap into each slot in front of a switch.
- The two small bumps on the back of the flange ride on the slot's back wall: push the cap in firmly until it is fully seated. That light pressure is what stops the rattle.
- The flange goes into the wide slot, with the nub toward the switch. The stem sits in the U-cut of the front lip.
- Keep the bar open side up from now on. Gravity holds the caps and switches in place.

---

## B. Main assembly (shell screen face down)

### Step 3: front caps
![Step 3](img/step03.png)

- Lay the shell screen face down.
- Drop the 8 front caps, stem first, into the button holes along the bottom edge of the screen face. The spring bumps face the inside of the front wall.
- The cap with the notched edge is **button 2**: second hole from the left seen from the front, so second from the **right** while the shell lies face down. The notch points toward the screen.

### Step 4: e-paper board
![Step 4](img/step04.png)

- Lower the board **display side down** onto the ledge around the screen window.
- The USB connector goes toward the USB hole in the right-hand wall.

### Step 5: support with the front switches
![Step 5](img/step05.png)

- The 8 front switches go in the support's pockets, with their legs through the support. Wire them before this step.
- Lower the support onto the board, so its 4 corner bosses sit on the board's standoffs.
- Each front switch now sits under its front cap.

### Step 6: lower the button bar
![Step 6](img/step06.png)

- Take the button bar from step 2, still open side up.
- Lower it through the long cut-out in the support, about **3.5 mm away from the top wall**. This keeps the cap stems clear of the wall.
- The wings on each end of the bar come to rest on the support.

### Step 7: slide the bar to the wall
![Step 7](img/step07.png)

- Push the bar toward the top wall until it stops.
- All 7 cap stems pop through the holes in the top wall.
- Press each cap from outside: it should move and click freely.

### Step 8: battery
![Step 8](img/step08.png)

- Put the battery into the large pocket in the support.

> The battery fit is still an open design item and may change.

### Step 9: expander on the lid (on the bench)
![Step 9](img/step09.png)

- Put the lid on the bench with its inside face up: pads, rib and blocks pointing up.
- Fix the I2C expander in its place near the right-hand edge, for example with double-sided tape.
- Wire it: front switches, top switches (through the arches under the rib) and the I2C cable to the board.

### Step 10: close the lid
![Step 10](img/step10.png)

- Turn the lid over, so its inside faces the case, and lower it into the open back.
- Three things must line up:
  - the **rib** drops into the gap behind the button bar and locks the bar in place;
  - the side blocks pass through the notches in the support;
  - the 7 pads on the lid touch the underside of the support, under the front buttons.
- Make sure no wire is caught under the lid edge.

### Step 11: lid screws
![Step 11](img/step11.png)

- Put 4 × **M2.5 × 12** screws through the counterbored holes in the lid corners.
- Each one passes through the lid pillar and the support boss, into a board standoff.
- Tighten gently: this clamps the board against the ledge.

### Step 12: side screws
![Step 12](img/step12.png)

- Put the 4 round-head screws through the side walls, **2 on the left and 2 on the right**. The heads should end flush with the wall.
- They go into the blocks on the lid, cutting their own thread in the 2.2 mm holes.
- These screws hold the lid in the shell. Nothing shows on the screen face.

### Step 13: done
![Step 13](img/step13.png)

---

## Taking it apart

1. Remove the 4 side screws and the 4 lid screws.
2. Lift the lid out, and unplug or unsolder the wiring if needed.
3. Take out the battery.
4. Slide the button bar about 3.5 mm away from the top wall, then lift it out with the caps and switches in it.
5. Lift out the support, then the board.

## Assumptions to check

These aren't confirmed yet:

- The switches are 6×6 THT, 4.3 mm tall.
- The board's standoffs accept M2.5 screws from below.
- The expander is fixed with tape.
- Wire routing isn't in the model; it's described in the text only.
- The battery fit is not final (see step 8).
