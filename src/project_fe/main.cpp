#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include <DHT.h>
#include <Servo.h>
#include <util/atomic.h>

// D12, D13과 활성 극성이 확인되지 않은 A4 릴레이는 제어하지 않는다.
constexpr byte WINDOW_PIN = 9, MOTOR_STBY = A2, MOTOR_PWMA = 5;
constexpr byte WINDOW_CLOSED_ANGLE = 0, WINDOW_OPEN_ANGLE = 90;
constexpr unsigned long WINDOW_MOVE_MS = 1000;
Servo windowServo;
unsigned long windowStarted;
constexpr byte BUTTON_A = 2, BUTTON_B = 3, BUZZER = 4, RING = 6;
constexpr byte DHT_PIN = 7, LAMP = 8, TRIG = 10, ECHO = 11;
constexpr byte LIGHT_SENSOR = A0, POT = A1, PIXELS = 16;
// 조도센서 보정 및 가림 판정 설정
constexpr unsigned long LDR_SAMPLE_MS = 50, LDR_HOLD_MS = 500;
constexpr unsigned long SENSOR_REPORT_MS = 1000;
constexpr byte LDR_SAMPLES = 20;
constexpr byte LDR_COVER_PERCENT = 60, LDR_RELEASE_PERCENT = 75;
constexpr int LDR_MIN_BASELINE = 10;  // 이 값 미만이면 가림 판정 대신 재보정
constexpr unsigned long DEBOUNCE_MS = 200, HOLD_MS = 1000;
constexpr unsigned long BREAK_DELAY_MS = 2000, AC_SAMPLE_MS = 50;
constexpr int AC_STEPS = 3;
unsigned long chapter1ClearedAt, chapter2ClearedAt;
DHT dht(DHT_PIN, DHT22);
Adafruit_NeoPixel ring(PIXELS, RING, NEO_GRB + NEO_KHZ800);

// VENT 세 상태는 PC에서 서로 다른 대사를 표시하지만 선택지는 같다.
enum State {
  IDLE, WAKE, WAIT_DARK, READ_DHT, VENT_COLD, VENT_NORMAL, VENT_HOT,
  WINDOW_OPENING, CHAPTER1_CLEAR,
  AC_CHOICE, AC_ADJUST, CHAPTER2_CLEAR, CHIME, SUPPLY_CHOICE, WAIT_HAND, FINISHED
};
State state = IDLE;
const char *const stateNames[] = {
  "IDLE", "WAKE", "WAIT_DARK", "READ_DHT", "VENT_COLD", "VENT_NORMAL",
  "VENT_HOT", "WINDOW_OPENING", "CHAPTER1_CLEAR",
  "AC_CHOICE", "AC_ADJUST", "CHAPTER2_CLEAR", "CHIME", "SUPPLY_CHOICE",
  "WAIT_HAND", "FINISHED"
};
bool windowOpen = false;
volatile bool pressedA = false, pressedB = false;
bool armed = false, holding = false;
unsigned long lastButton, lastDht, lastSample, holdStart;
float roomTemp;  // 제1장에서 성공한 DHT22 측정값
int acLevel, acBaseline, acTarget;
bool raiseAC;

void onA() { pressedA = true; }
void onB() { pressedB = true; }

void reportState() {
  Serial.print(F("<STATE,"));
  Serial.print(stateNames[state]);
  Serial.println('>');
}

unsigned long ldrSum, ldrLastSample, ldrCoveredSince;
unsigned long lastSensorReport;
byte ldrCount;
int ldrThreshold, ldrRelease;
bool ldrCovered, ldrErrorReported;

// 각 상태에서 측정과 성공 판정은 계속하고 UART 출력만 제한한다.
bool sensorReportDue() {
  const unsigned long now = millis();
  if (now - lastSensorReport < SENSOR_REPORT_MS) return false;
  lastSensorReport = now;
  return true;
}

void beginLightCalibration() {
  ldrSum = 0;
  ldrCount = 0;
  ldrCovered = false;
  ldrErrorReported = false;
  ldrLastSample = millis();
  Serial.println(F("Calibrating light sensor. Do not cover the sensor."));
}

// 전이 직전의 인터럽트와 이전 단계의 유지 시간을 버린다.
void enter(State next) {
  state = next;
  holding = false;
  armed = false;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    pressedA = pressedB = false;
  }
  reportState();
  if (next == WAIT_DARK) beginLightCalibration();
  if (next == WAIT_HAND) lastSensorReport = millis() - SENSOR_REPORT_MS;
}

void checkLight() {
  const unsigned long now = millis();
  if (now - ldrLastSample < LDR_SAMPLE_MS) return;
  ldrLastSample = now;
  const int adc = analogRead(LIGHT_SENSOR);

  // 진입 50ms 후부터 1초까지 20회 측정한다. 보정 중에는 점등하지 않는다.
  if (ldrCount < LDR_SAMPLES) {
    ldrSum += adc;
    if (++ldrCount < LDR_SAMPLES) return;
    const int baseline = ldrSum / LDR_SAMPLES;
    if (baseline < LDR_MIN_BASELINE) {
      // 연속 실패 중에는 한 번만 알리고 다음 20개 표본으로 재시도한다.
      if (!ldrErrorReported) Serial.println(F("<ERR,LDR_TOO_DARK>"));
      ldrErrorReported = true;
      ldrCount = 0;
      ldrSum = 0;
      return;
    }
    Serial.print(F("<LDR_BASELINE,"));
    Serial.print(baseline);
    Serial.println('>');
    // UNO의 16비트 int 오버플로를 피하고, 해제 기준은 올림한다.
    ldrThreshold = baseline * 1UL * LDR_COVER_PERCENT / 100;
    ldrRelease = (baseline * 1UL * LDR_RELEASE_PERCENT + 99) / 100;
    Serial.print(F("<LDR_THRESHOLD,"));
    Serial.print(ldrThreshold);
    Serial.println('>');
    Serial.println(F("Cover the light sensor to turn on the lights."));
    lastSensorReport = millis();
    return;
  }

  if (sensorReportDue()) {
    Serial.print(F("<LDR,"));
    Serial.print(adc);
    Serial.println('>');
  }

  // 두 기준 사이에서는 가림 상태와 최초 감지 시각을 유지한다.
  if (adc >= ldrRelease) {
    ldrCovered = false;
  } else if (!ldrCovered && adc <= ldrThreshold) {
    ldrCovered = true;
    ldrCoveredSince = now;
  }
  if (ldrCovered && now - ldrCoveredSince >= LDR_HOLD_MS) {
    digitalWrite(LAMP, LOW);  // 생활관 LED 점등
    Serial.println(F("<LIGHT,ON>"));
    Serial.println(F("Barracks lights are now on."));
    enter(READ_DHT);
  }
}

// 음높이(Hz)와 한 음의 전체 길이(ms). 끝 15%는 쉼표로 둔다.
struct Note { unsigned int hz, ms; };
const Note wake[] = {
  {392,150},{523,150},{659,150},{784,450},
  {659,150},{784,150},{659,150},{523,450},
  {392,150},{523,150},{659,150},{784,300},
  {659,150},{523,150},{392,300},{523,600}
};
const Note chime[] = {{659,400},{523,400},{587,400},{392,700}};
const Note success[] = {{523,140},{659,140},{784,140},{1047,550}};
const Note *song = nullptr;
byte noteIndex = 0, noteCount = 0;
unsigned long noteStart = 0;

// 리셋과 곡 종료 시 타이머, 출력 핀, 재생 위치를 함께 초기화한다.
void stopSong() {
  noTone(BUZZER);
  digitalWrite(BUZZER, LOW);
  song = nullptr;
  noteIndex = noteCount = 0;
  noteStart = 0;
}

void playNote() {
  const Note &note = song[noteIndex];
  noteStart = millis();
  tone(BUZZER, note.hz, note.ms * 85UL / 100);
}

void startSong(const Note *notes, byte count) {
  if (state == IDLE || song || !notes || !count) return;
  Serial.println(F("<DEBUG,BUZZER_START>"));
  song = notes;
  noteCount = count;
  noteIndex = 0;
  playNote();
}

// 매 루프에서 음이 끝났는지만 검사하므로 재생 중에도 RESET을 받는다.
void updateSong() {
  if (!song) return;
  if (state == IDLE) {
    stopSong();
    return;
  }
  if (millis() - noteStart < song[noteIndex].ms) return;
  if (++noteIndex < noteCount) {
    noTone(BUZZER);
    playNote();
    return;
  }
  stopSong();
  // 초기화나 RESET으로 중단된 경우와 정상 종료를 구분한다.
  Serial.println(F("<DEBUG,BUZZER_STOP>"));
  if (state == WAKE) {
    enter(WAIT_DARK);
  } else if (state == CHIME) {
    enter(SUPPLY_CHOICE);
  }
}

void printTitle() {
  Serial.println(F("================================"));
  Serial.println(F("    WISE MILITARY LIFE"));
  Serial.println(F("================================"));
}

// 버튼 1과 UART 명령 모두 기상나팔을 한 번만 시작한다.
void startGame() {
  enter(WAKE);
  startSong(wake, sizeof(wake) / sizeof(Note));
}

void resetGame() {
  stopSong();
  digitalWrite(LAMP, HIGH);  // 생활관 LED 소등
  // 최초 설정과 RESET 모두 닫힘 위치로 복귀한다.
  windowServo.write(WINDOW_CLOSED_ANGLE);
  ring.clear();
  ring.show();
  windowOpen = false;
  acLevel = acBaseline = acTarget = 0;
  lastButton = millis() - DEBOUNCE_MS;
  enter(IDLE);
  printTitle();
  Serial.println(F("Press Button 1 to start."));
}

// 진행 중 START를 다시 받아도 현재 진행 상황을 유지한다.
void command(const char *cmd) {
  if (!strcmp(cmd, "START") && state == IDLE) {
    Serial.println(F("<ACK,START>"));
    startGame();
  } else if (!strcmp(cmd, "RESET")) {
    Serial.println(F("<ACK,RESET>"));
    resetGame();
  } else if (!strcmp(cmd, "STATUS")) {
    reportState();
    if (windowOpen) Serial.println(F("<WINDOW,OPEN>"));
  } else {
    Serial.println(F("<ERR,INVALID_CMD>"));
  }
}

// 프레임 밖의 CR/LF 등은 무시한다. 초과한 프레임은 부분 명령으로 실행하지 않는다.
void readSerial() {
  static char buf[12];
  static byte len = 0;
  static bool receiving = false, invalid = false;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '<') {
      if (receiving) Serial.println(F("<ERR,INVALID_CMD>"));
      receiving = true;
      invalid = false;
      len = 0;
    } else if (receiving && c == '>') {
      receiving = false;
      buf[len] = '\0';
      if (invalid) Serial.println(F("<ERR,INVALID_CMD>"));
      else command(buf);
    } else if (receiving) {
      if (len >= sizeof(buf) - 1 || c < 'A' || c > 'Z') invalid = true;
      else buf[len++] = c;
    }
  }
}

void printVentChoices() {
  Serial.println(F("1. Open the window."));
  Serial.println(F("2. Ignore the order."));
  Serial.println();
  Serial.println(F("Press Button 1 or Button 2."));
}

// 개방 명령은 상태 진입 시 한 번만 보내고, 이동 중에도 RESET을 받는다.
void openWindow() {
  enter(WINDOW_OPENING);
  Serial.println(F("Opening the window..."));
  windowServo.write(WINDOW_OPEN_ANGLE);
  windowStarted = millis();
  Serial.print(F("<SERVO,"));
  Serial.print(WINDOW_OPEN_ANGLE);
  Serial.println('>');
}

void updateWindow() {
  if (millis() - windowStarted < WINDOW_MOVE_MS) return;
  windowOpen = true;
  Serial.println(F("<WINDOW,OPEN>"));
  Serial.println(F("<CLEAR,1>"));
  Serial.println();
  Serial.println(F("================================"));
  Serial.println(F("       CHAPTER 1 CLEAR"));
  Serial.println(F("================================"));
  Serial.println();
  enter(CHAPTER1_CLEAR);
  chapter1ClearedAt = millis();
}

void printACChoices() {
  Serial.println(F("1. Adjust the air conditioner."));
  Serial.println(F("2. Ignore the order."));
  Serial.println();
  Serial.println(F("Press Button 1 or Button 2."));
}

// 제1장 클리어 후에도 RESET과 STATUS를 처리하면서 2초간 기다린다.
void waitForBreak() {
  if (millis() - chapter1ClearedAt < BREAK_DELAY_MS) return;
  enter(AC_CHOICE);
  Serial.println(F("================================"));
  Serial.println(F("  CHAPTER 2 - Break Time"));
  Serial.println(F("================================"));
  Serial.println();
  Serial.print(F("Current room temperature: "));
  Serial.print(roomTemp, 1);
  Serial.println(F(" C"));
  raiseAC = roomTemp < 16;
  if (raiseAC) {
    Serial.println(F("Sgt. Jung: It's too cold in here."));
    Serial.println(F("Raise the air conditioner temperature."));
  } else {
    if (roomTemp < 26) Serial.println(F("Sgt. Jung: It's getting warm in here."));
    else Serial.println(F("Sgt. Jung: It's too hot in here."));
    Serial.println(F("Lower the air conditioner temperature."));
  }
  Serial.println();
  printACChoices();
}

// ADC 64칸마다 녹색 LED 한 개를 추가한다.
void readACLevel() {
  const int level = 1 + analogRead(POT) / 64;
  if (level == acLevel) return;
  acLevel = level;
  ring.clear();
  ring.fill(ring.Color(0, 255, 0), 0, acLevel);
  ring.show();
}

bool hasACRange() {
  return raiseAC ? acLevel <= PIXELS - AC_STEPS : acLevel > AC_STEPS;
}

void setACBaseline() {
  acBaseline = acLevel;
  Serial.print(F("<AC_BASELINE,"));
  Serial.print(acBaseline);
  Serial.println('>');
  if (!hasACRange()) {
    acTarget = 0;  // 1~16 밖의 값으로 재설정 대기를 표시한다.
    if (raiseAC) Serial.println(F("Turn the knob down until the LED count is 13 or less."));
    else Serial.println(F("Turn the knob up until the LED count is 4 or more."));
    return;
  }
  acTarget = acBaseline + (raiseAC ? AC_STEPS : -AC_STEPS);
  Serial.print(F("<AC_TARGET,"));
  Serial.print(acTarget);
  Serial.println('>');
  if (raiseAC) Serial.println(F("Raise the temperature by turning the knob."));
  else Serial.println(F("Lower the temperature by turning the knob."));
}

void handleButtons() {
  bool a, b;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    a = pressedA;
    b = pressedB;
    pressedA = pressedB = false;
  }
  if (state != IDLE && state != VENT_COLD && state != VENT_NORMAL && state != VENT_HOT &&
      state != AC_CHOICE && state != SUPPLY_CHOICE) return;

  // 양쪽 버튼을 놓고 마지막 선택 후 200ms가 지나야 다시 허용한다.
  if (!armed) {
    armed = millis() - lastButton >= DEBOUNCE_MS &&
            digitalRead(BUTTON_A) && digitalRead(BUTTON_B);
    return;
  }
  if (a == b) return;  // 입력 없음 또는 동시 입력
  if (state == IDLE && !a) return;
  armed = false;
  lastButton = millis();
  if (state == IDLE) {
    startGame();
  } else if (b) {
    Serial.println(F("<WRONG>"));
    if (state == VENT_COLD || state == VENT_NORMAL || state == VENT_HOT)
      printVentChoices();
    else if (state == AC_CHOICE)
      printACChoices();
  } else if (state == AC_CHOICE) {
    enter(AC_ADJUST);
    lastSample = lastSensorReport = millis();
    readACLevel();
    setACBaseline();
  } else if (state == SUPPLY_CHOICE) {
    enter(WAIT_HAND);
    lastSample = millis() - 100;
  } else {
    openWindow();
  }
}

// 두 값은 같은 DHT22 측정 결과를 사용한다. 오류가 나면 2.1초 뒤 재시도한다.
void readClimate() {
  if (millis() - lastDht < 2100) return;
  lastDht = millis();
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (isnan(t) || isnan(h)) {
    reportState();
    return;
  }
  roomTemp = t;
  Serial.print(F("<TEMP,"));
  Serial.print(t, 1);
  Serial.print(',');
  Serial.print(h, 1);
  Serial.println('>');
  if (t < 16) {
    enter(VENT_COLD);
    Serial.println(F("Sgt. Jung: It's freezing! Open the window for ventilation."));
  } else if (t < 26) {
    enter(VENT_NORMAL);
    Serial.println(F("Sgt. Jung: Open the window for morning ventilation."));
  } else {
    enter(VENT_HOT);
    Serial.println(F("Sgt. Jung: It's too hot! Open the window."));
  }
  Serial.println();
  printVentChoices();
}

// 조건이 한 번이라도 깨지면 다음 유효 표본부터 1초를 다시 센다.
bool heldForSecond(bool valid) {
  if (!valid) holding = false;
  else if (!holding) {
    holding = true;
    holdStart = millis();
  }
  return holding && millis() - holdStart >= HOLD_MS;
}

void adjustAC() {
  if (millis() - lastSample < AC_SAMPLE_MS) return;
  lastSample = millis();
  readACLevel();
  if (sensorReportDue()) {
    Serial.print(F("<AC_LEVEL,"));
    Serial.print(acLevel);
    Serial.println('>');
  }
  // 끝에서 시작한 경우에만 이동할 여유가 생긴 첫 위치로 기준을 한 번 재설정한다.
  if (acTarget == 0) {
    if (hasACRange()) setACBaseline();
    return;
  }
  if (heldForSecond(raiseAC ? acLevel >= acTarget : acLevel <= acTarget)) {
    Serial.println(F("<CLEAR,2>"));
    Serial.println();
    Serial.println(F("================================"));
    Serial.println(F("       CHAPTER 2 CLEAR"));
    Serial.println(F("================================"));
    Serial.println();
    enter(CHAPTER2_CLEAR);
    chapter2ClearedAt = millis();
  }
}

// 제2장의 마지막 점등 개수를 유지한 채 방송을 시작한다.
void startChapter3() {
  enter(CHIME);
  startSong(chime, sizeof(chime) / sizeof(Note));
}

void checkHand() {
  if (millis() - lastSample < 100) return;
  lastSample = millis();
  digitalWrite(TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG, LOW);
  // 응답 대기는 최대 25ms. DIST,0.0은 무응답이며 유지 판정에서 제외한다.
  unsigned long echoUs = pulseIn(ECHO, HIGH, 25000UL);
  float cm = echoUs / 58.0f;
  if (sensorReportDue()) {
    Serial.print(F("<DIST,"));
    Serial.print(cm, 1);
    Serial.println('>');
  }
  if (heldForSecond(cm >= 2 && cm <= 10)) {
    Serial.println(F("<CLEAR,3>"));
    enter(FINISHED);
    ring.fill(ring.Color(0, 255, 0));
    ring.show();
    startSong(success, sizeof(success) / sizeof(Note));
    Serial.println(F("<FINISH>"));
  }
}

void setup() {
  // TB6612FNG는 대기 상태로 고정하고 모터 출력은 0으로 유지한다.
  digitalWrite(MOTOR_STBY, LOW);
  pinMode(MOTOR_STBY, OUTPUT);
  pinMode(MOTOR_PWMA, OUTPUT);
  analogWrite(MOTOR_PWMA, 0);
  pinMode(BUZZER, OUTPUT);
  digitalWrite(BUZZER, LOW);
  Serial.begin(9600, SERIAL_8N1);
  pinMode(BUTTON_A, INPUT_PULLUP);
  pinMode(BUTTON_B, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(BUTTON_A), onA, FALLING);
  attachInterrupt(digitalPinToInterrupt(BUTTON_B), onB, FALLING);
  // D8 생활관 LED는 Active Low 방식이다. 출력 전 HIGH(소등)를 설정해 순간 점등을 막는다.
  digitalWrite(LAMP, HIGH);
  pinMode(LAMP, OUTPUT);
  pinMode(TRIG, OUTPUT);
  digitalWrite(TRIG, LOW);
  pinMode(ECHO, INPUT);
  ring.begin();
  ring.setBrightness(20);
  dht.begin();
  lastDht = millis();
  resetGame();
  // resetGame에서 닫힘 각도를 먼저 설정해 첫 펄스부터 닫힘 위치를 사용한다.
  windowServo.attach(WINDOW_PIN);
}

void loop() {
  readSerial();
  updateSong();
  handleButtons();
  switch (state) {
    case WAIT_DARK: checkLight(); break;
    case READ_DHT: readClimate(); break;
    case WINDOW_OPENING: updateWindow(); break;
    case CHAPTER1_CLEAR: waitForBreak(); break;
    case AC_ADJUST: adjustAC(); break;
    case CHAPTER2_CLEAR:
      if (millis() - chapter2ClearedAt >= BREAK_DELAY_MS) startChapter3();
      break;
    case WAIT_HAND: checkHand(); break;
    default: break;  // 나머지 상태는 명령, 멜로디 종료 또는 버튼을 기다린다.
  }
}
