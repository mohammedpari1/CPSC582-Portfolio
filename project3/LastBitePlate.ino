/*
  ==================================================================
   THE LAST BITE PLATE  -  CPSC 581 Group Project 3
   "Augmented Eating Experience"
  ==================================================================

  THE PROBLEM
    When people share a plate, the last piece often sits there for
    ages. Everyone wants it, but nobody wants to look greedy.

  WHAT THE PLATE DOES
    1. Five foil "pads" on the plate feel which spots still have fruit.
       Juicy fruit conducts a tiny bit of electricity, so a piece that
       sits across the centre foil and a pad closes a small circuit.
    2. When only ONE piece is left and nobody takes it for a few
       seconds, a "LAST BITE!" flag pops up (servo motor) and the seat
       lights spin like a game-show wheel, ticking as they slow down.
    3. The light stops on one seat: that person gets the last bite.
       The plate never picks the same person twice in a row.
    4. If the chosen person doesn't take it within 20 seconds, it
       spins again and picks someone else.
    5. When the last piece is taken, the plate plays a happy tune and
       gets ready for the next round.

  PARTS (ELEGOO UNO R3 Super Starter Kit + kitchen foil)
    - ELEGOO UNO R3 board (Arduino Uno compatible)
    - 5 x 1 MOhm resistors (brown-black-black-yellow-brown), one per pad
    - 4 x 5 mm LEDs (red, yellow, green, blue) + 4 x 220 Ohm resistors
    - 1 x passive buzzer + 1 x 100 Ohm resistor
    - 1 x SG90 micro servo (moves the paper flag)
    - 1 x push button (backup "spin now" button for demos)

  PINS
    A0..A4  fruit pads 1..5 (each pad pin also has 1 MOhm to GND)
    5V      the centre foil "hub" that every piece of fruit touches
    D2..D5  seat lights: red, yellow, green, blue (each through 220 Ohm)
    D7      demo button (other leg to GND)
    D8      passive buzzer + leg (through 100 Ohm), - leg to GND
    D9      servo signal (orange wire). Red wire -> 5V, brown -> GND

  Written by our team with help from Claude (Anthropic AI), Nov 2026.
  See the "Use of AI" section of our write-up for details.
*/

#include <Servo.h>

// ------------------------------------------------------------------
// 1. PINS (only change these if you wire things differently)
// ------------------------------------------------------------------
const byte NUM_PADS = 5;
const byte PAD_PINS[NUM_PADS] = {A0, A1, A2, A3, A4};

const byte NUM_SEATS = 4;
const byte SEAT_LED_PINS[NUM_SEATS] = {2, 3, 4, 5};
const char* const SEAT_NAMES[NUM_SEATS] = {"RED", "YELLOW", "GREEN", "BLUE"};

const byte BUTTON_PIN = 7;
const byte BUZZER_PIN = 8;
const byte SERVO_PIN  = 9;

// ------------------------------------------------------------------
// 2. SETTINGS YOU CAN TUNE
// ------------------------------------------------------------------
// A pad reading goes from 0 (nothing there) to 1023 (perfect contact).
// Open Tools > Serial Monitor (set to 9600 baud) to see your numbers.
const int FRUIT_ABOVE = 2;   // reading above this -> "fruit is here"
const int EMPTY_BELOW = 3;    // reading below this -> "pad is empty"
                               // in between: keep the last answer
                               // (this gap stops the answer flickering)

const unsigned long STEADY_MS   = 400;    // a pad must stay changed this long before we believe it
const unsigned long SETTLE_MS   = 300;    // "one piece left" must hold this long (two hands grabbing at once won't count)
const unsigned long HESITATE_MS = 4000;   // the last piece must sit alone this long before the plate steps in
const unsigned long RESPIN_MS   = 20000;  // the chosen person has this long to take it, then we spin again

const int FLAG_DOWN = 10;      // servo angle when the flag is hidden
const int FLAG_UP   = 100;     // servo angle when the flag pops up

// true  = print only numbers, for Tools > Serial Plotter (graphs for the write-up)
// false = print readable messages, for Tools > Serial Monitor
const bool PLOTTER_MODE = false;

// ------------------------------------------------------------------
// 3. WHAT THE PLATE REMEMBERS
// ------------------------------------------------------------------
Servo flag;

int  padReading[NUM_PADS];              // latest number from each pad (0..1023)
bool padHasFruit[NUM_PADS];             // what we believe right now
bool padLooks[NUM_PADS];                // what the pad seems to say at this moment
unsigned long padLooksSince[NUM_PADS];  // when padLooks last changed

enum Mode { WAITING, EATING, LAST_PIECE, CHOSEN };
Mode mode = WAITING;
unsigned long modeStartedAt = 0;

int  piecesLeft = 0;
int  lastCount = 0;
unsigned long countChangedAt = 0;   // when the number of pieces last changed
bool armed = false;        // true once the plate has held 2+ pieces (a real shared plate)
int  chosenSeat = -1;      // seat picked this round (-1 = nobody yet)
int  lastWinner = -1;      // seat that got the last bite in the previous round
bool buttonWasDown = false;

// ------------------------------------------------------------------
// 4. SMALL HELPERS: lights, sounds, flag, messages
// ------------------------------------------------------------------
void showOnly(int seat) {                  // turn on one seat light (or none if seat = -1)
  for (byte s = 0; s < NUM_SEATS; s++) {
    digitalWrite(SEAT_LED_PINS[s], (s == seat) ? HIGH : LOW);
  }
}

void allLightsOff() { showOnly(-1); }

void allLightsOn() {
  for (byte s = 0; s < NUM_SEATS; s++) digitalWrite(SEAT_LED_PINS[s], HIGH);
}

void playNote(int freq, int ms) {          // play one note and wait until it ends
  tone(BUZZER_PIN, freq, ms);
  delay(ms + 20);
}

void playReady() { playNote(659, 90);  playNote(784, 140); }   // plate is full
void playNom()   { playNote(1319, 40); playNote(1568, 40); }   // someone took a piece
void playUhOh()  { playNote(392, 160); playNote(330, 260); }   // only one piece left

void moveFlag(int angle) {
  flag.write(angle);          // set the angle first so the servo doesn't twitch
  flag.attach(SERVO_PIN);
  delay(450);                 // give the servo time to get there
  flag.detach();              // then let it rest: no buzzing, less electrical noise
}

void say(const __FlashStringHelper* msg) {
  if (!PLOTTER_MODE) Serial.println(msg);
}

const char* modeName(Mode m) {
  switch (m) {
    case WAITING:    return "WAITING";
    case EATING:     return "EATING";
    case LAST_PIECE: return "LAST_PIECE";
    default:         return "CHOSEN";
  }
}

void setMode(Mode m) {
  mode = m;
  modeStartedAt = millis();
  if (!PLOTTER_MODE) {
    Serial.print(F(">> mode: "));
    Serial.println(modeName(m));
  }
}

// ------------------------------------------------------------------
// 5. READING THE FRUIT PADS
// ------------------------------------------------------------------
int readPad(byte p) {
  analogRead(PAD_PINS[p]);          // throw-away read: lets the measuring circuit switch over to this pad
  delayMicroseconds(200);
  long total = 0;
  for (byte k = 0; k < 8; k++) {    // 8 readings spread over ~16 ms smooth out electrical hum in the room
    total += analogRead(PAD_PINS[p]);
    delay(2);
  }
  return total / 8;
}

void readAllPads() {
  unsigned long now = millis();
  for (byte p = 0; p < NUM_PADS; p++) {
    padReading[p] = readPad(p);

    bool looks = padLooks[p];                      // in the gap: keep the last answer
    if (padReading[p] > FRUIT_ABOVE) looks = true;
    else if (padReading[p] < EMPTY_BELOW) looks = false;

    if (looks != padLooks[p]) {                    // the pad just changed its mind
      padLooks[p] = looks;
      padLooksSince[p] = now;
    }
    // only believe the change once it has stayed the same for STEADY_MS
    if (padHasFruit[p] != padLooks[p] && now - padLooksSince[p] >= STEADY_MS) {
      padHasFruit[p] = padLooks[p];
    }
  }
}

int countPieces() {
  int n = 0;
  for (byte p = 0; p < NUM_PADS; p++) if (padHasFruit[p]) n++;
  return n;
}

// ------------------------------------------------------------------
// 6. THE BIG MOMENTS: spin, fanfare, celebration
// ------------------------------------------------------------------
void playFanfare(byte seat) {             // winner's light flashes with each note
  const int notes[] = {523, 659, 784, 1047};
  const int lens[]  = {110, 110, 110, 380};
  for (byte k = 0; k < 4; k++) {
    showOnly(seat);
    tone(BUZZER_PIN, notes[k], lens[k]);
    delay(lens[k]);
    allLightsOff();
    delay(60);
  }
  showOnly(seat);
}

void spinAndChoose(int avoidSeat) {
  if (piecesLeft >= 1) armed = true;
  moveFlag(FLAG_UP);
  randomSeed(micros());     // the exact moment (human timing) makes the pick unpredictable

  // Fairness: never the person who won last round, and never the seat we are spinning away from.
  byte options[NUM_SEATS];
  byte n = 0;
  for (byte s = 0; s < NUM_SEATS; s++) {
    if (s != avoidSeat && s != lastWinner) options[n++] = s;
  }
  if (n == 0) {                                   // (only happens with very few seats)
    for (byte s = 0; s < NUM_SEATS; s++) if (s != avoidSeat) options[n++] = s;
  }
  byte winner = options[random(n)];

  // The spin: 3 full laps, then land on the winner, slowing down like a game-show wheel.
  byte start = random(NUM_SEATS);
  int steps = 3 * NUM_SEATS + ((winner - start + NUM_SEATS) % NUM_SEATS);
  for (int i = 0; i <= steps; i++) {
    showOnly((start + i) % NUM_SEATS);
    tone(BUZZER_PIN, 1800, 12);                                      // tick
    delay(50 + (350L * i * i) / ((long)steps * steps));              // 50 ms -> 400 ms
  }

  playFanfare(winner);
  chosenSeat = winner;
  if (!PLOTTER_MODE) {
    Serial.print(F("*** The plate chose the "));
    Serial.print(SEAT_NAMES[winner]);
    Serial.println(F(" seat! ***"));
  }
  setMode(CHOSEN);
}

void celebrate() {                        // lights chase along with a happy tune
  const int notes[] = {784, 880, 988, 1047, 784, 1047};
  const int lens[]  = {100, 100, 100, 160, 100, 380};
  for (byte k = 0; k < 6; k++) {
    showOnly(k % NUM_SEATS);
    playNote(notes[k], lens[k]);
  }
  for (byte r = 0; r < 2; r++) {
    allLightsOn();  delay(150);
    allLightsOff(); delay(150);
  }
}

void finishRound() {
  if (chosenSeat >= 0) lastWinner = chosenSeat;   // remember them, so they're skipped next time
  celebrate();
  moveFlag(FLAG_DOWN);
  allLightsOff();
  chosenSeat = -1;
  armed = false;
  setMode(WAITING);
}

void helloShow() {                        // power-on check: every light, the buzzer and the flag
  const int notes[] = {523, 659, 784, 1047};
  for (byte s = 0; s < NUM_SEATS; s++) {
    showOnly(s);
    playNote(notes[s], 150);
  }
  allLightsOff();
  moveFlag(FLAG_UP);
  delay(500);
  moveFlag(FLAG_DOWN);
}

// ------------------------------------------------------------------
// 7. WHAT TO DO IN EACH MODE
// ------------------------------------------------------------------
void idleChase() {                        // one light slowly walks around: "I'm ready for food"
  static unsigned long lastStep = 0;
  static byte pos = 0;
  if (millis() - lastStep >= 600) {
    lastStep = millis();
    pos = (pos + 1) % NUM_SEATS;
    showOnly(pos);
  }
}

void blinkAll(unsigned long period) {     // all lights blink together: "hmm..."
  bool on = ((millis() / period) % 2) == 0;
  for (byte s = 0; s < NUM_SEATS; s++) digitalWrite(SEAT_LED_PINS[s], on ? HIGH : LOW);
}

void whileWaiting() {
  idleChase();
  if (piecesLeft >= 2) {
    armed = true;
    allLightsOff();
    playReady();
    say(F("Plate is full. Enjoy!"));
    setMode(EATING);
  }
}

void whileEating() {
  if (piecesLeft < lastCount && piecesLeft >= 2) playNom();
  if (piecesLeft == 1 && millis() - countChangedAt >= SETTLE_MS) {
    say(F("Only one piece left... who will take it?"));
    playUhOh();
    setMode(LAST_PIECE);
  } else if (piecesLeft == 0) {
    say(F("Plate emptied."));
    finishRound();
  }
}

void whileLastPiece() {
  blinkAll(400);
  if (piecesLeft == 0) {
    say(F("Someone took the last bite. Brave!"));
    finishRound();
  } else if (piecesLeft >= 2) {
    allLightsOff();
    setMode(EATING);
  } else if (millis() - modeStartedAt >= HESITATE_MS) {
    say(F("Nobody is taking it. The plate will decide!"));
    spinAndChoose(-1);
  }
}

void whileChosen() {
  if (piecesLeft == 0 && armed) {
    say(F("Last bite taken. Yum!"));
    finishRound();
  } else if (piecesLeft >= 2) {
    say(F("More food! Back to eating."));
    moveFlag(FLAG_DOWN);
    allLightsOff();
    chosenSeat = -1;
    setMode(EATING);
  } else if (millis() - modeStartedAt >= RESPIN_MS) {
    if (piecesLeft == 1) {
      say(F("Still there? Spinning again..."));
      spinAndChoose(chosenSeat);
    } else {                                // a demo spin on an empty plate: just reset
      moveFlag(FLAG_DOWN);
      allLightsOff();
      chosenSeat = -1;
      setMode(WAITING);
    }
  }
}

// ------------------------------------------------------------------
// 8. STATUS PRINTING (Serial Monitor or Serial Plotter)
// ------------------------------------------------------------------
void report() {
  static unsigned long lastReport = 0;
  unsigned long every = PLOTTER_MODE ? 200 : 1000;
  if (millis() - lastReport < every) return;
  lastReport = millis();

  if (PLOTTER_MODE) {
    for (byte p = 0; p < NUM_PADS; p++) {
      Serial.print(F("pad"));
      Serial.print(p + 1);
      Serial.print(':');
      Serial.print(padReading[p]);
      Serial.print(' ');
    }
    Serial.print(F("fruit_line:"));
    Serial.println(FRUIT_ABOVE);
  } else {
    Serial.print(F("pads: "));
    for (byte p = 0; p < NUM_PADS; p++) {
      Serial.print(padReading[p]);
      Serial.print(padHasFruit[p] ? F("* ") : F("  "));
    }
    Serial.print(F("| pieces: "));
    Serial.print(piecesLeft);
    Serial.print(F(" | mode: "));
    Serial.println(modeName(mode));
  }
}

// ------------------------------------------------------------------
// 9. SETUP (runs once) AND LOOP (runs forever)
// ------------------------------------------------------------------
void setup() {
  Serial.begin(9600);
  for (byte s = 0; s < NUM_SEATS; s++) pinMode(SEAT_LED_PINS[s], OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);       // reads LOW while the button is pressed
  for (byte p = 0; p < NUM_PADS; p++) {
    pinMode(PAD_PINS[p], INPUT);
    padHasFruit[p] = false;
    padLooks[p] = false;
    padLooksSince[p] = 0;
    padReading[p] = 0;
  }
  helloShow();
  say(F("Last Bite Plate ready. Put 2 or more pieces of fruit on the pads."));
  setMode(WAITING);
}

void loop() {
  readAllPads();
  piecesLeft = countPieces();
  if (piecesLeft != lastCount) countChangedAt = millis();

  // Backup button for demos: press = spin right now
  bool buttonDown = (digitalRead(BUTTON_PIN) == LOW);
  if (buttonDown && !buttonWasDown) {
    say(F("Button pressed: spinning now!"));
    spinAndChoose(chosenSeat);
  }
  buttonWasDown = buttonDown;

  switch (mode) {
    case WAITING:    whileWaiting();   break;
    case EATING:     whileEating();    break;
    case LAST_PIECE: whileLastPiece(); break;
    case CHOSEN:     whileChosen();    break;
  }

  lastCount = piecesLeft;
  report();
}
