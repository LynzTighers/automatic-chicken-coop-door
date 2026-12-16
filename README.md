# Automatic Chicken Coop Door

<a href="https://lynztighers.github.io/automatic-chicken-coop-door/"><img src="media/gifs/wiring-sim.gif" width="100%" alt="Simulator of the ESP32 wiring: the door opens at 6 a.m., then the button closes it, with the motor and switch wires lighting up"></a>

**[Try the live wiring simulator](https://lynztighers.github.io/automatic-chicken-coop-door/)**: press the button, skip to 6 p.m., unplug a motor wire and watch the jam lockout. It runs the same rules as the firmware.

A solar-powered coop door that opens and closes on a GPS schedule, closes when a camera sees a predator, and can be watched and controlled from a website.

Capstone project, Electrical and Computer Engineering, The Ohio State University (Fall 2026). Built by a team of four. **I designed and built the ESP32 controller (control logic, wiring, GPS timekeeping and their tests) and modeled the door mechanism in Onshape.**

**Live dashboard:** [chicken-coop-observation.vercel.app](https://chicken-coop-observation.vercel.app/)
**Final presentation:** [docs/final-presentation.pdf](docs/final-presentation.pdf) (45 slides: wiring, control logic, power, mechanical, AI, tests)

<p>
  <img src="media/gifs/door-moving.gif" width="49%" alt="The door sliding along its rack and track">
  <img src="media/photos/full-prototype.jpg" width="49%" alt="The full prototype: door, rack, camera and solar panel on a plywood wall">
</p>

## The problem

The client keeps chickens in Ohio. The old coop door used a light sensor, which the neighbor's garage light kept setting off, and it couldn't report whether it was open or closed. A door left open at night lets in raccoons and foxes.

The client wanted a door that:
- runs by itself, with no trips outside
- can be checked and controlled from a phone
- is easy enough for the whole family to use
- runs on battery and solar
- doesn't use a light sensor

## How it works

```
Solar panel → charge controller → 12 V LiFePO4 battery
                                        ├── 12 V → motor driver (Cytron MDD3A) → worm gear motor → door
                                        └── buck converter → 5 V → ESP32-S3 and Raspberry Pi

GPS ──────────► ESP32-S3 ◄──── limit switches, push button
                  ▲
Camera → Raspberry Pi (AI) ──► website
```

The work is split between two boards on purpose:
- **ESP32-S3 (my part):** the only board that moves the motor. It runs the schedule, reads the limit switches and button, and handles jams.
- **Raspberry Pi (team part):** runs the camera, the predator-detection AI and the website connection. It can ask the ESP32 to close, but the ESP32 decides.

**If the Pi, the Wi-Fi or the website fails, the door keeps working on its own.**

## My part: the ESP32 controller

Code: [`firmware/esp32/src/main.cpp`](firmware/esp32/src/main.cpp) (C++, Arduino framework, PlatformIO)

<p>
  <img src="media/photos/control-box-inside.jpg" width="32%" alt="Inside the control box: ESP32-S3, GPS antenna, motor driver, charge controller and Raspberry Pi">
  <img src="media/photos/gps-module.jpg" width="32%" alt="GPS module and antenna on the breadboard">
  <img src="media/photos/serial-monitor-gps-time.jpg" width="32%" alt="Serial monitor printing GPS time in Eastern time with the door state and limit switches">
</p>

### Behavior

| Event | Door closed | Door open | Door opening | Door closing |
|---|---|---|---|---|
| 6 a.m. | Opens | Stays open | Keeps opening | Finishes closing, then opens |
| 6 p.m. | Stays closed | Closes | Reverses and closes | Keeps closing |
| Button pressed | Opens | Closes | Reverses and closes | Reverses and opens |
| Reaches open switch | – | – | Stops, now open | – |
| Reaches closed switch | – | – | – | Stops, now closed |
| Internet goes out | No effect | No effect | No effect | No effect |

### Design decisions

| Decision | Why |
|---|---|
| **GPS for the time** | Real time with no internet, and no light sensor to be fooled by the neighbor's light. |
| **Normally closed limit switches** | A broken wire reads as "pressed," so the motor stops instead of running past the end. |
| **Both switches pressed = lockout** | The door can't be fully open and fully closed at once, so that means a wiring fault. |
| **20-second motor limit** | A full trip takes 9 to 13 seconds. If it hasn't reached a switch by 20, it stops, waits 3 seconds and tries once more. A second failure locks it out until the power is cycled. |
| **Worm gear motor** | Hard to push backwards, so the door stays shut without power. |
| **State machine** | Four states (closed, opening, open, closing) make every event's result predictable and testable. |

### Wiring

| ESP32-S3 pin | Connected to |
|---|---|
| 6 | Open limit switch (normally closed, to GND) |
| 7 | Closed limit switch (normally closed, to GND) |
| 11 | Push button (to GND) |
| 13, 18 | Motor driver inputs M1A and M1B |
| 46 | GPS module TX |
| 5V, GND | Buck converter output |

Board: ESP32-S3-DevKitC-1 N16R8. Signal pins are 3.3 V only.

### Tests

| Test | How | Result |
|---|---|---|
| Control logic | Pressed the button and switches, watched the serial monitor | Passed |
| Limit switches | Ran the door 3 times each way | Passed |
| Jam and timeout | Unplugged a motor wire so the door couldn't move | Passed: stopped, retried, locked out |
| GPS time | Compared it with the real time | Passed outside; no satellite signal inside the lab |
| Schedule without internet | 6 a.m. and 6 p.m. with Wi-Fi off | Passed |

### Challenges and fixes

| Challenge | Cause | Fix | Result |
|---|---|---|---|
| **Protecting the controller** | The ESP32's signal pins only take 3.3 V. Five boards were lost during the build to probe slips, a wire in the wrong spot and a failed buck converter. | Traced each failure to its cause. Kept the 12 V motor wiring separate from the 5 V logic, and made checking the 5 V rail a required step before connecting a board. | The final build keeps 12 V and 5 V wiring separate. v2 adds a fuse and input protection. |
| **Tracing the wiring** | Many same-colored jumper wires on one breadboard. | Traced and verified every connection against the pin table by hand. | Wiring matched the pin table. Next build uses color-coded wires. |
| **Motor direction** | The motor leads were reversed relative to the code. | Swapped the two motor driver pins in the firmware instead of rewiring. | Correct direction with no rewiring. Next time: check direction before mounting. |
| **GPS indoors** | The GPS module can't see satellites inside the lab. | Tested the schedule outdoors, and added a fake clock (`TEST_HOUR`) for indoor demos. | Schedule verified outside; demos work anywhere. |

## Team work: predator-detection AI and web app

Beyond the door controller, our team's system has a camera that tells chickens from predators and a web app to watch and control the door. This section covers the team's work as a whole. The source code is in a private repository; the [dashboard](https://chicken-coop-observation.vercel.app/) is public and shows "Pi offline" when the prototype is unplugged.

<p>
  <img src="media/photos/dashboard-chicken-detection.jpg" width="49%" alt="Dashboard showing the live camera with a chicken in a green box and the door status">
  <img src="media/photos/door-and-dashboard.jpg" width="49%" alt="The dashboard on a laptop next to the prototype door">
</p>
<p>
  <img src="media/photos/dashboard-skunk-detection.jpg" width="49%" alt="Dashboard showing a skunk picture in a red box with a predator alert">
</p>

*Green box: an animal was detected. Red box: a predator that scored high enough to close the door. From the December 8 lab demo, using animal pictures.*

### From camera to door

1. A USB camera sends images to the Raspberry Pi.
2. An object-detection model (ONNX, eight animal classes, 416 × 416 input) finds animals and scores how sure it is.
3. A policy decides whether the detection counts: the score must pass that animal's threshold, the image must be fresh, and it must be daytime.
4. If it's a predator, the Pi asks the ESP32 to close the door. Close requests always win over open requests.
5. If the camera data goes missing or gets too old, the hold is released and the ESP32 goes back to its schedule.
6. Detections, camera images and door status go to the web app (Flask and SQLite on the Pi, React dashboard on Vercel).

### Web app features

| Feature | What it does |
|---|---|
| **Live camera** | Shows the coop entrance with detection boxes; falls back to the last saved image when the Pi is offline |
| **Door controls** | Open, close, or go back to automatic control from a phone or laptop |
| **Door status** | Open, closed, opening, closing, unknown or error, based on the limit switches rather than on what was requested |
| **Predator alert** | Names the animal when a detection passes the threshold |
| **Event history** | Recent activity with saved camera snapshots |
| **Daily schedule** | Dawn and dusk reference times for Columbus, Ohio |

Door status came back from the ESP32 to the Pi over Bluetooth in the capstone build. A reading older than 5 seconds shows as unknown instead of a stale answer.

### Choosing the model

The team trained a newer model and compared it with the current one (v6) on the same saved images. The newer one was better at naming wildlife, but it missed more skunks and closed the door by mistake more often, so **v6 stayed**.

| Same saved-image tests | v6 (kept) | Newer model |
|---|---|---|
| Training images | 417 | 486 |
| Skunk photo: correct close and release | **39 of 39** | 36 of 39 |
| Blank photo: wrong close | **1 of 39** | 7 of 39 |
| Chicken photo: wrong close | **0 of 39** | 3 of 39 |
| People photos: wrong close | **0 of 39** | 2 of 39 |
| Wildlife photos: right species and box | 14 of 59 | **28 of 59** |

Speed on the Pi: 0.34 s per image (95th percentile). On December 8 the dashboard showed live camera images and ESP32 feedback together.

**Limits:** these tests used saved photos and pictures held up to the camera in the lab, not live animals at the coop. Next would be retraining on images from the real coop, including night and snow.

## Mechanical design

A worm gear motor turns a pinion along a gear rack to slide the 12 × 12 in door sideways on rollers in a U-channel track. I modeled the mechanism in Onshape, including the motor mount, pinion and door assembly, with custom FeatureScript features. The team built it from the model. [View the CAD model](https://cad.onshape.com/documents/e8cfc05a87e29f0d4e452059/w/d644112ce222ffe401f05c87/e/36215b23c55766e2477a3104).

<p>
  <img src="media/gifs/cad-model.gif" width="49%" alt="Onshape model of the pinion turning along the rack">
  <img src="media/photos/door-mechanism.jpg" width="49%" alt="The built door with its rack, motor mount and track">
</p>

## What's next

- **v2.0:** my own Raspberry Pi and app code, and new Pi-to-ESP32 wiring. The ESP32 code here has no Pi connection yet, so it runs on the schedule, button and switches alone.
- Close automatically if the door missed 6 p.m. (for example, after a power cut).
- Calculate sunrise and sunset from GPS instead of fixed times, and handle daylight saving time.
- Current sensing to catch a jam faster than the 20-second limit.
- Test outdoors over a winter at the client's coop.

## Repository

```
firmware/esp32/   ESP32-S3 controller (PlatformIO)
docs/             Live wiring simulator (index.html) and final presentation (PDF)
media/photos/     Build and test photos
media/gifs/       Door moving, CAD model
```

To build: install [PlatformIO](https://platformio.org/), then run `pio run` in `firmware/esp32`.
