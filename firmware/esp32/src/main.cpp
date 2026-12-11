#include <Arduino.h>
#include <TinyGPSPlus.h>

// ----- Inputs: each switch is wired between its GPIO and GND -----
const int MANUAL_BUTTON_PIN       = 11;   // manual push button
const int OPEN_LIMIT_SWITCH_PIN   = 6;   // limit switch hit when the door is fully open
const int CLOSED_LIMIT_SWITCH_PIN = 7;   // limit switch hit when the door is fully closed

// ----- Outputs: Cytron MDD3A motor channel 1 (header pins) -----
const int MOTOR_DRIVER_M1A_PIN = 13;     // MDD3A header pin M1A
const int MOTOR_DRIVER_M1B_PIN = 18;     // MDD3A header pin M1B

// ----- GPS module: the ESP32 only listens to it -----
const int GPS_RX_PIN = 46;                // connect to the GPS TX pin
const unsigned long GPS_BAUD = 9600;     // most GPS modules talk at 9600

// ----- Schedule -----
const int OPEN_HOUR  = 6;                // door opens at 6 a.m.
const int CLOSE_HOUR = 18;               // door closes at 6 p.m.

// ----- Timing -----
// Full travel measured at about 9-13 s on the bench (2026-12-04); stop well
// before a failed limit switch can strain the gear for long.
const unsigned long MOTOR_TIMEOUT_MS = 20000;
const unsigned long RETRY_PAUSE_MS = 3000;     // rest between a failed attempt and the retry
const unsigned long STATUS_PRINT_MS = 1000;    // how often the status prints to the serial monitor
const unsigned long GPS_MESSAGE_REPEAT_MS = 30000;  // a GPS problem message repeats every 30 seconds
const unsigned long LOOP_DELAY_MS = 20;        // also stops one button press from counting twice
const int MAX_FAILED_ATTEMPTS = 2;             // the door locks out after this many timeouts in a row

// ----- Time -----
// USE_GPS_TIME: true = the door uses the GPS time.
//               false = the door uses the fake clock below (for demos).
const bool USE_GPS_TIME = true;
// The GPS gives UTC time. Eastern is UTC-5 in winter, UTC-4 in summer.
const int UTC_OFFSET_HOURS = -5;

// ----- Fake clock, for demos -----
// TEST_HOUR: set it to an hour (0 to 23) and upload, and the door acts as if
// it is always that hour. Set it to -1 to let the clock run on its own.
const int TEST_HOUR = -1;
// When the clock runs on its own, it starts at CLOCK_START_HOUR.
// Set MS_PER_HOUR to 60000 to test with one "hour" per minute.
const int CLOCK_START_HOUR = 5;
const unsigned long MS_PER_HOUR = 3600000;

enum DoorState { CLOSED, OPEN, OPENING, CLOSING };
enum MotorDirection { MOTOR_STOPPED, MOTOR_OPENING, MOTOR_CLOSING };

DoorState doorState = CLOSED;                  // what the door is doing right now
MotorDirection motorDirection = MOTOR_STOPPED; // what the motor is doing right now
unsigned long motorStartMs = 0;                // millis() when the motor last started
bool lastButtonPressed = false;                // button reading from the previous loop
bool ownerClosedDoor = false;                  // owner closed the door; cleared at 6 a.m. or when the owner opens it
int failedAttempts = 0;                        // motor timeouts in a row; back to 0 when the door reaches its switch
bool doorLockedOut = false;                    // on after 2 failed attempts or a wiring fault; stays on until a power cycle
int lastHour = -1;                             // hour from the previous loop, to catch the moment it changes
unsigned long lastStatusPrintMs = 0;           // millis() when the status last printed
TinyGPSPlus gps;                               // reads the time out of the GPS messages
const char *lastGpsMessage = "";               // GPS problem message printed last
unsigned long lastGpsMessageMs = 0;            // millis() when it was printed

bool isSwitchPressed(int switchPin) {
 // NC limit switches:
  // Pressed = HIGH
  if (switchPin == OPEN_LIMIT_SWITCH_PIN ||
      switchPin == CLOSED_LIMIT_SWITCH_PIN) {
    return digitalRead(switchPin) == HIGH;
  }

  // Manual button:
  // Pressed = LOW
  return digitalRead(switchPin) == LOW;
}

// MDD3A truth table: M1A and M1B both LOW = stop, one of them HIGH = run.
// If the motor turns the wrong way, swap the two motor wires on the
// MDD3A output terminal.
void stopMotor() {
  motorDirection = MOTOR_STOPPED;
  digitalWrite(MOTOR_DRIVER_M1A_PIN, LOW);
  digitalWrite(MOTOR_DRIVER_M1B_PIN, LOW);
}

void runMotorOpening() {
  digitalWrite(MOTOR_DRIVER_M1B_PIN, LOW);
  digitalWrite(MOTOR_DRIVER_M1A_PIN, HIGH);
}

void runMotorClosing() {
  digitalWrite(MOTOR_DRIVER_M1A_PIN, LOW);
  digitalWrite(MOTOR_DRIVER_M1B_PIN, HIGH);
}

// Hands every character the GPS sent to TinyGPSPlus, which pulls out the time.
void readGps() {
  while (Serial1.available() > 0) {
    gps.encode(Serial1.read());
  }
}

// The GPS hour in Eastern time.
int getGpsHour() {
  return (gps.time.hour() + UTC_OFFSET_HOURS + 24) % 24;
}

// Returns -1 while the GPS has no time yet, so the schedule waits.
int getCurrentHour() {
  if (TEST_HOUR != -1) {
    return TEST_HOUR;
  }
  if (USE_GPS_TIME) {
    return gps.time.isValid() ? getGpsHour() : -1;
  }
  return (CLOCK_START_HOUR + millis() / MS_PER_HOUR) % 24;
}

// Prints the GPS time on its own line, above the status line.
// A problem message prints once, then again only every 30 seconds.
void printGpsTime() {
  if (gps.time.isValid()) {
    Serial.printf("GPS time: %02d:%02d:%02d Eastern\n", getGpsHour(), gps.time.minute(), gps.time.second());
    lastGpsMessage = "";   // so a problem message prints right away if one comes up
    return;
  }

  const char *message = gps.charsProcessed() == 0 ? "no data from the GPS" : "waiting for satellites";
  bool sameMessage = strcmp(message, lastGpsMessage) == 0;
  if (sameMessage && millis() - lastGpsMessageMs < GPS_MESSAGE_REPEAT_MS) {
    return;
  }

  Serial.print("GPS time: ");
  Serial.println(message);
  lastGpsMessage = message;
  lastGpsMessageMs = millis();
}

// Both endpoints cannot be reached at once. Recheck before every drive,
// including a retry after the blocking pause.
bool stopOnConflictingLimits() {
  if (!isSwitchPressed(OPEN_LIMIT_SWITCH_PIN) || !isSwitchPressed(CLOSED_LIMIT_SWITCH_PIN)) {
    return false;
  }
  stopMotor();
  doorLockedOut = true;
  return true;
}

// Starts the door opening, unless it is already fully open.
void openDoor() {
  if (stopOnConflictingLimits()) return;
  if (isSwitchPressed(OPEN_LIMIT_SWITCH_PIN)) {
    stopMotor();
    doorState = OPEN;
    return;
  }
  doorState = OPENING;
  motorDirection = MOTOR_OPENING;
  motorStartMs = millis();
  runMotorOpening();
}

// Starts the door closing, unless it is already fully closed.
void closeDoor() {
  if (stopOnConflictingLimits()) return;
  if (isSwitchPressed(CLOSED_LIMIT_SWITCH_PIN)) {
    stopMotor();
    doorState = CLOSED;
    return;
  }
  doorState = CLOSING;
  motorDirection = MOTOR_CLOSING;
  motorStartMs = millis();
  runMotorClosing();
}

// Stops the motor when the door reaches the switch it was heading for.
void checkLimitSwitches() {
  bool reachedOpen = motorDirection == MOTOR_OPENING && isSwitchPressed(OPEN_LIMIT_SWITCH_PIN);
  bool reachedClosed = motorDirection == MOTOR_CLOSING && isSwitchPressed(CLOSED_LIMIT_SWITCH_PIN);

  if (reachedOpen || reachedClosed) {
    stopMotor();
    doorState = reachedOpen ? OPEN : CLOSED;
    failedAttempts = 0;
  }
}

// If the door never reached its switch: log it, stop, and retry once.
// A second failure locks the door out. The door status does not change.
void checkMotorTimeout() {
  if (motorDirection == MOTOR_STOPPED || millis() - motorStartMs < MOTOR_TIMEOUT_MS) {
    return;
  }

  bool wasOpening = motorDirection == MOTOR_OPENING;
  Serial.println(wasOpening ? "ERROR: issue while opening" : "ERROR: issue while closing");
  stopMotor();
  failedAttempts++;

  if (failedAttempts >= MAX_FAILED_ATTEMPTS) {
    doorLockedOut = true;
    Serial.println("ERROR: door locked out, needs repair");
    return;
  }

  delay(RETRY_PAUSE_MS);
  if (wasOpening) {
    openDoor();
  } else {
    closeDoor();
  }
}

// A press sends the door the other way, even mid-travel.
// It does nothing during a lockout.
void checkManualButton() {
  bool buttonPressed = isSwitchPressed(MANUAL_BUTTON_PIN);
  bool justPressed = buttonPressed && !lastButtonPressed;
  lastButtonPressed = buttonPressed;

  if (!justPressed || doorLockedOut) {
    return;
  }

  if (doorState == CLOSED || doorState == CLOSING) {
    ownerClosedDoor = false;
    openDoor();
  } else {
    ownerClosedDoor = true;
    closeDoor();
  }
}

// These run once, at the moment the hour changes.
void checkScheduleEvents(int currentHour) {
  if (currentHour == lastHour) {
    return;
  }
  lastHour = currentHour;

  if (currentHour == OPEN_HOUR) {
    ownerClosedDoor = false;
  }
  if (currentHour == CLOSE_HOUR && !doorLockedOut) {
    closeDoor();
  }
}

// Covers the normal 6 a.m. opening and a morning missed because the power was off.
// It never reopens a door the owner closed with the button that day.
void checkShouldOpen(int currentHour) {
  bool isDaytime = currentHour >= OPEN_HOUR && currentHour < CLOSE_HOUR;

  if (isDaytime && doorState == CLOSED && !ownerClosedDoor && !doorLockedOut) {
    openDoor();
  }
}

const char *doorStateName() {
  switch (doorState) {
    case CLOSED:  return "CLOSED";
    case OPEN:    return "OPEN";
    case OPENING: return "OPENING";
    default:      return "CLOSING";
  }
}

void printStatus() {
  if (millis() - lastStatusPrintMs < STATUS_PRINT_MS) {
    return;
  }
  lastStatusPrintMs = millis();

  printGpsTime();
  Serial.print("hour=");
  Serial.print(getCurrentHour());
  Serial.print("  door=");
  Serial.print(doorStateName());
  Serial.print("  open_limit_switch=");
  Serial.print(isSwitchPressed(OPEN_LIMIT_SWITCH_PIN) ? "PRESSED" : "-");
  Serial.print("  closed_limit_switch=");
  Serial.print(isSwitchPressed(CLOSED_LIMIT_SWITCH_PIN) ? "PRESSED" : "-");
  Serial.print("  manual_button=");
  Serial.print(isSwitchPressed(MANUAL_BUTTON_PIN) ? "PRESSED" : "-");
  Serial.print("  locked_out=");
  Serial.println(doorLockedOut ? "YES" : "-");
}

void setup() {
  // Motor pins first, so the motor is held stopped as early as possible.
  pinMode(MOTOR_DRIVER_M1A_PIN, OUTPUT);
  pinMode(MOTOR_DRIVER_M1B_PIN, OUTPUT);
  stopMotor();

  pinMode(MANUAL_BUTTON_PIN, INPUT_PULLUP);
  pinMode(OPEN_LIMIT_SWITCH_PIN, INPUT_PULLUP);
  pinMode(CLOSED_LIMIT_SWITCH_PIN, INPUT_PULLUP);

  Serial.begin(115200);
  delay(2000);
  Serial.println("ESP32 STARTED!");

  // Listen to the GPS. -1 = no send pin, because the ESP32 never talks to it.
  Serial1.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, -1);
}

void loop() {
  readGps();
  int currentHour = getCurrentHour();

  if (stopOnConflictingLimits()) {
    // A held button must not restart motion when the wiring fault clears.
    lastButtonPressed = isSwitchPressed(MANUAL_BUTTON_PIN);
    printStatus();
    delay(LOOP_DELAY_MS);
    return;
  }

  checkLimitSwitches();
  checkMotorTimeout();
  checkManualButton();
  checkScheduleEvents(currentHour);
  checkShouldOpen(currentHour);
  printStatus();

  delay(LOOP_DELAY_MS);
}
