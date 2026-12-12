#include <Arduino.h>
#include <avr/pgmspace.h>
#include <Adafruit_NeoPixel.h>
#include <DHT.h>
#include <Servo.h>
#include <util/atomic.h>

constexpr byte WINDOW_PIN = 9, MOTOR_STBY = A2, MOTOR_PWMA = 5;
constexpr byte MOTOR_AIN1 = 12, MOTOR_AIN2 = 13, RELAY_PIN = A4;
constexpr bool RELAY_ACTIVE_LOW = false;  // 실제 모듈이 HIGH에서 켜지면 false
// 송풍팬 레벨 1~4, 5~8, 9~12, 13~16 순서
constexpr byte FAN_PWM[] = {255, 180, 180, 255};
constexpr byte FAN_START_PWM = 255;
constexpr unsigned long FAN_START_MS = 300;
constexpr byte MOTOR_TEST_PWM = 150;
constexpr unsigned long MOTOR_TEST_MS = 200;
constexpr unsigned long RELAY_SETTLE_MS = 200, MOTOR_STOP_MS = 100;
constexpr byte WINDOW_CLOSED_ANGLE = 0, WINDOW_OPEN_ANGLE = 90;
constexpr unsigned long WINDOW_MOVE_MS = 1000;
Servo windowServo;
unsigned long windowStarted;
constexpr byte BUTTON_A = 2, BUTTON_B = 3, BUZZER = 4, RING = 6;
constexpr byte DHT_PIN = 7, LAMP = 8, TRIG = 10, ECHO = 11;
constexpr byte LIGHT_SENSOR = A0, POT = A1, PIXELS = 16;
// 조도센서 보정 및 가림 판정 설정
constexpr unsigned long LDR_SAMPLE_MS = 50, LDR_HOLD_MS = 500;
constexpr unsigned long SENSOR_REPORT_MS = 2000;
constexpr byte LDR_SAMPLES = 20;
constexpr byte LDR_COVER_PERCENT = 60, LDR_RELEASE_PERCENT = 75;
constexpr int LDR_MIN_BASELINE = 10;  // 이 값 미만이면 가림 판정 대신 재보정
constexpr unsigned long DEBOUNCE_MS = 200, HOLD_MS = 1000;
constexpr unsigned long BREAK_DELAY_MS = 2000, AC_SAMPLE_MS = 50;
constexpr int AC_STEPS = 3;
unsigned long chapter1ClearedAt, chapter2ClearedAt;
DHT dht(DHT_PIN, DHT22);
// Color 입력은 R,G,B,W 순서이며 링에는 픽셀당 4바이트(G,R,B,W)로 전송한다.
Adafruit_NeoPixel ring(PIXELS, RING, NEO_GRBW + NEO_KHZ800);
const uint32_t blueColor = ring.Color(0, 0, 128, 0);
const uint32_t redColor = ring.Color(128, 0, 0, 0);
const uint32_t greenColor = ring.Color(0, 128, 0, 0);

// VENT 세 상태는 PC에서 서로 다른 대사를 표시하지만 선택지는 같다.
enum State {
  IDLE, WAKE, WAIT_DARK, READ_DHT, VENT_COLD, VENT_NORMAL, VENT_HOT,
  WINDOW_OPENING, CHAPTER1_CLEAR,
  AC_CHOICE, AC_ADJUST, CHAPTER2_CLEAR, CHIME, SUPPLY_CHOICE, WAIT_HAND,
  CHAPTER3_CLEAR, FINISHED
};
State state = IDLE;
const char *const stateNames[] = {
  "IDLE", "WAKE", "WAIT_DARK", "READ_DHT", "VENT_COLD", "VENT_NORMAL",
  "VENT_HOT", "WINDOW_OPENING", "CHAPTER1_CLEAR",
  "AC_CHOICE", "AC_ADJUST", "CHAPTER2_CLEAR", "CHIME", "SUPPLY_CHOICE",
  "WAIT_HAND", "CHAPTER3_CLEAR", "FINISHED"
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

// 송풍과 IDLE 단독 진단은 같은 정방향 구동 순서를 사용한다.
byte fanPwm = 0;
bool chapter2Completed = false;
byte finalAcLevel = 0;
bool motorTestActive = false;
enum MotorPhase { MOTOR_IDLE, RELAY_SETTLING, FAN_STARTING, MOTOR_RUNNING, FAN_HOLD, MOTOR_STOPPING };
MotorPhase motorPhase = MOTOR_IDLE;
unsigned long motorPhaseStart;

void setRelay(bool on) {
  digitalWrite(RELAY_PIN, on == RELAY_ACTIVE_LOW ? LOW : HIGH);
}

void stopDrive() {
  fanPwm = 0;
  analogWrite(MOTOR_PWMA, 0);
  digitalWrite(MOTOR_STBY, LOW);
  digitalWrite(MOTOR_AIN1, LOW);
  digitalWrite(MOTOR_AIN2, LOW);
}

void resetMotor() {
  stopDrive();
  setRelay(false);
  motorTestActive = false;
  motorPhase = MOTOR_IDLE;
}

void setupMotor() {
  // 출력 모드 전환 전에 비활성 레벨을 먼저 기록한다.
  digitalWrite(MOTOR_STBY, LOW);
  setRelay(false);
  digitalWrite(MOTOR_PWMA, LOW);
  digitalWrite(MOTOR_AIN1, LOW);
  digitalWrite(MOTOR_AIN2, LOW);
  pinMode(MOTOR_STBY, OUTPUT);
  pinMode(RELAY_PIN, OUTPUT);
  pinMode(MOTOR_PWMA, OUTPUT);
  pinMode(MOTOR_AIN1, OUTPUT);
  pinMode(MOTOR_AIN2, OUTPUT);
}

// 제어 핀은 UNO에서 다시 읽고, PWM은 구동을 방해하지 않도록 설정값을 출력한다.
// 핀 상태만으로 릴레이 접점이나 모터의 실제 회전을 확인할 수는 없다.
void reportDrivePins() {
  Serial.println(digitalRead(MOTOR_STBY) ? F("<STBY,HIGH>") : F("<STBY,LOW>"));
  Serial.println(digitalRead(MOTOR_AIN1) ? F("<AIN1,HIGH>") : F("<AIN1,LOW>"));
  Serial.println(digitalRead(MOTOR_AIN2) ? F("<AIN2,HIGH>") : F("<AIN2,LOW>"));
}

void reportDrive(byte pwm) {
  reportDrivePins();
  Serial.print(F("<PWM,"));
  Serial.print(pwm);
  Serial.println('>');
}

void reportRelayPin() {
  Serial.println(digitalRead(RELAY_PIN) ? F("<RELAY_PIN,HIGH>") : F("<RELAY_PIN,LOW>"));
}

// 게임 구동은 제2장 성공 후에만 허가하고 단독 진단은 IDLE로 한정한다.
bool motorAllowed(bool diagnostic) {
  if (diagnostic) return state == IDLE;
  return chapter2Completed && state != IDLE && state != FINISHED &&
         finalAcLevel >= 1 && finalAcLevel <= PIXELS;
}

void startMotor(bool diagnostic) {
  if (motorPhase != MOTOR_IDLE || !motorAllowed(diagnostic)) return;
  motorTestActive = diagnostic;
  stopDrive();
  if (state == IDLE) {
    Serial.println(RELAY_ACTIVE_LOW ? F("<RELAY_POLARITY,ACTIVE_LOW>") : F("<RELAY_POLARITY,ACTIVE_HIGH>"));
    reportDrive(0);
  }
  setRelay(true);
  motorPhase = RELAY_SETTLING;
  motorPhaseStart = millis();
  Serial.println(F("<RELAY,ON>"));
  reportRelayPin();
}

// PWM과 STBY를 먼저 끄고, 릴레이는 정지 대기 후 해제한다.
void stopMotor() {
  stopDrive();
  motorPhase = MOTOR_STOPPING;
  motorPhaseStart = millis();
  if (state == IDLE) {
    Serial.println(F("<MOTOR,STOP>"));
    reportDrive(0);
  } else {
    Serial.println(F("<FAN,OFF>"));
  }
}

void showRingLevel(int ledCount);
void playEnding();

// 기동이 끝난 뒤에만 레벨을 반영한다. 유지 중에는 PWM을 다시 쓰지 않는다.
void applyFanLevel() {
  const byte speed = FAN_PWM[(finalAcLevel - 1) / 4];
  if (speed == fanPwm) return;
  fanPwm = speed;
  analogWrite(MOTOR_PWMA, fanPwm);
}

void updateMotor() {
  // 릴레이 안정화 이후에도 구동 허가를 재확인한다. 정상 정지 대기는 유지한다.
  if (motorPhase != MOTOR_IDLE && motorPhase != MOTOR_STOPPING &&
      !motorAllowed(motorTestActive)) {
    resetMotor();
    return;
  }
  const unsigned long elapsed = millis() - motorPhaseStart;
  switch (motorPhase) {
    case RELAY_SETTLING:
      if (elapsed < RELAY_SETTLE_MS) return;
      digitalWrite(MOTOR_AIN1, HIGH);
      digitalWrite(MOTOR_AIN2, LOW);
      digitalWrite(MOTOR_STBY, HIGH);
      fanPwm = state == IDLE ? MOTOR_TEST_PWM : FAN_START_PWM;
      analogWrite(MOTOR_PWMA, fanPwm);
      motorPhase = state == IDLE ? MOTOR_RUNNING : FAN_STARTING;
      motorPhaseStart = millis();
      if (state == IDLE) {
        reportDrive(fanPwm);
        Serial.println(F("<MOTOR,START>"));
      } else {
        reportDrivePins();
        Serial.println(F("<FAN,ON>"));
      }
      break;
    case FAN_STARTING:
      if (elapsed < FAN_START_MS) return;
      motorPhase = FAN_HOLD;
      applyFanLevel();
      showRingLevel(finalAcLevel);
      Serial.println(F("<FAN,HOLD>"));
      break;
    case MOTOR_RUNNING:
      if (state == IDLE && elapsed >= MOTOR_TEST_MS) stopMotor();
      break;
    case MOTOR_STOPPING:
      if (elapsed < MOTOR_STOP_MS) return;
      setRelay(false);
      motorPhase = MOTOR_IDLE;
      motorTestActive = false;
      Serial.println(F("<RELAY,OFF>"));
      if (state == IDLE) reportRelayPin();
      if (state == FINISHED) playEnding();
      break;
    case FAN_HOLD: break;
    case MOTOR_IDLE: break;
  }
}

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

// 기상나팔 10초 분량을 플래시에 저장한다. {주파수(Hz), 길이(ms)}, 0Hz는 무음이다.
struct Note { unsigned int hz, ms; };
const Note wake[] PROGMEM = {
  {0, 900}, {720, 340}, {0, 160}, {595, 340}, {0, 60},
  {595, 90}, {0, 110}, {595, 100}, {0, 100}, {595, 400},
  {600, 100}, {0, 100}, {718, 110}, {0, 90}, {595, 110},
  {0, 90}, {475, 130}, {0, 70}, {595, 110}, {0, 90},
  {720, 130}, {595, 60}, {470, 140}, {0, 120}, {595, 100},
  {0, 100}, {725, 110}, {0, 90}, {595, 110}, {0, 90},
  {598, 280}, {0, 120}, {600, 50}, {475, 120}, {0, 80},
  {475, 100}, {470, 440}, {0, 110}, {600, 100}, {0, 100},
  {600, 110}, {0, 90}, {598, 400}, {0, 50}, {600, 100},
  {0, 100}, {722, 110}, {0, 90}, {600, 110}, {0, 90},
  {476, 120}, {0, 130}, {595, 100}, {0, 70}, {720, 100},
  {0, 30}, {590, 70}, {0, 30}, {475, 100}, {0, 100},
  {595, 110}, {0, 90}, {724, 120}, {0, 130}, {598, 100},
  {0, 100}, {598, 250}, {0, 150}, {475, 130}, {0, 120},
  {475, 450},
};
const Note chime[] = {{659,400},{523,400},{587,400},{392,700}};
const Note success[] = {{523,140},{659,140},{784,140},{1047,550}};
const Note *song = nullptr;
byte noteIndex = 0, noteCount = 0;
unsigned long noteStart = 0;
unsigned int noteDuration = 0;

// 리셋과 곡 종료 시 타이머, 출력 핀, 재생 위치를 함께 초기화한다.
void stopSong() {
  noTone(BUZZER);
  digitalWrite(BUZZER, LOW);
  song = nullptr;
  noteIndex = noteCount = 0;
  noteStart = 0;
}

void playNote() {
  Note note;
  if (song == wake) memcpy_P(&note, &wake[noteIndex], sizeof(Note));
  else note = song[noteIndex];
  noteDuration = note.ms;
  noteStart = millis();
  if (note.hz == 0) {
    noTone(BUZZER);
  } else if (song == wake) {
    // 다음 구간까지 계속 재생한다. 무음은 배열에 지정된 구간에만 적용한다.
    tone(BUZZER, note.hz);
  } else {
    // 행정반 방송과 성공음은 기존 15% 쉼표를 유지한다.
    tone(BUZZER, note.hz, note.ms * 85UL / 100);
  }
}

void startSong(const Note *notes, byte count) {
  if (state == IDLE || song || !notes || !count) return;
  Serial.println(F("<DEBUG,BUZZER_START>"));
  song = notes;
  noteCount = count;
  noteIndex = 0;
  playNote();
}

void printSupplyChoices() {
  Serial.println(F("1. Collect the supplies."));
  Serial.println(F("2. Ignore the order."));
  Serial.println();
  Serial.println(F("Press Button 1 or Button 2."));
}

// 방송음이 끝날 때만 지문을 출력하고 오답이면 선택지만 다시 표시한다.
void announceSupplies() {
  enter(SUPPLY_CHOICE);
  Serial.println(F("================================"));
  Serial.println(F("  CHAPTER 3 - Supply Pickup"));
  Serial.println(F("================================"));
  Serial.println();
  Serial.println(F("Administration Office:"));
  Serial.println(F("All barracks must collect their supplies."));
  Serial.println();
  Serial.println(F("Sgt. Jung: Go to the administration office"));
  Serial.println(F("and collect our supplies."));
  Serial.println();
  printSupplyChoices();
}

// 매 루프에서 음이 끝났는지만 검사하므로 재생 중에도 RESET을 받는다.
void updateSong() {
  if (!song) return;
  if (state == IDLE) {
    stopSong();
    return;
  }
  if (millis() - noteStart < noteDuration) return;
  if (++noteIndex < noteCount) {
    if (song != wake) noTone(BUZZER);
    playNote();
    return;
  }
  stopSong();
  // 초기화나 RESET으로 중단된 경우와 정상 종료를 구분한다.
  Serial.println(F("<DEBUG,BUZZER_STOP>"));
  if (state == WAKE) {
    enter(WAIT_DARK);
  } else if (state == CHIME) {
    announceSupplies();
  }
}

void printTitle() {
  Serial.println(F("================================"));
  Serial.println(F("    WISE MILITARY LIFE"));
  Serial.println(F("================================"));
}

// IDLE 색상 진단은 게임 레벨이나 밝기를 변경하지 않는다.
bool runPixelTest(const char *cmd) {
  if (state != IDLE) return false;
  if (!strcmp(cmd, "PIXEL_TEST")) {
    showRingLevel(PIXELS);  // 실제 게임과 동일한 분할 점등 경로
    return true;
  }
  if (!strcmp(cmd, "PIXEL_RED")) ring.fill(redColor);
  else if (!strcmp(cmd, "PIXEL_GREEN")) ring.fill(greenColor);
  else if (!strcmp(cmd, "PIXEL_BLUE")) ring.fill(blueColor);
  else if (!strcmp(cmd, "PIXEL_OFF")) ring.clear();
  else return false;
  ring.show();
  return true;
}

// 버튼 1과 UART 명령 모두 기상나팔을 한 번만 시작한다.
void startGame() {
  // 테스트 색상이 제1장에 남지 않도록 소등한다.
  ring.clear();
  ring.show();
  enter(WAKE);
  startSong(wake, sizeof(wake) / sizeof(Note));
}

void resetGame(bool acknowledge = false) {
  resetMotor();  // UART 전송보다 먼저 구동을 차단한다.
  chapter2Completed = false;
  finalAcLevel = 0;
  if (acknowledge) Serial.println(F("<ACK,RESET>"));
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
  if (!strcmp(cmd, "MOTOR_TEST") && state == IDLE && motorPhase == MOTOR_IDLE) {
    startMotor(true);  // IDLE 전용 MOTOR_TEST
  } else if (!strcmp(cmd, "START") && state == IDLE && motorPhase == MOTOR_IDLE) {
    Serial.println(F("<ACK,START>"));
    startGame();
  } else if (!strcmp(cmd, "RESET")) {
    resetGame(true);
  } else if (!strcmp(cmd, "STATUS")) {
    reportState();
    if (windowOpen) Serial.println(F("<WINDOW,OPEN>"));
  } else if (runPixelTest(cmd)) {
    Serial.print(F("<ACK,"));
    Serial.print(cmd);
    Serial.println('>');
  } else {
    Serial.println(F("<ERR,INVALID_CMD>"));
  }
}

// 프레임 밖의 CR/LF 등은 무시한다. 초과한 프레임은 부분 명령으로 실행하지 않는다.
void readSerial() {
  static char buf[sizeof("PIXEL_GREEN")];  // 가장 긴 명령 11자와 널 문자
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
      if (len >= sizeof(buf) - 1 || (c != '_' && (c < 'A' || c > 'Z'))) invalid = true;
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

// 제2장과 엔딩 모두 인덱스 0~7은 파란색, 8~15는 빨간색으로 고정한다.
void showRingLevel(int ledCount) {
  ring.clear();
  for (int i = 0; i < ledCount; ++i) {
    ring.setPixelColor(i, i < 8 ? blueColor : redColor);
  }
  ring.show();
}

// ADC 64칸마다 LED 한 개를 추가한다.
void readACLevel() {
  const int level = 1 + analogRead(POT) / 64;
  if (level == acLevel) return;
  acLevel = level;
  showRingLevel(acLevel);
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
  if (state == IDLE && motorPhase != MOTOR_IDLE) {
    armed = false;
    return;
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
    else if (state == SUPPLY_CHOICE)
      printSupplyChoices();
  } else if (state == AC_CHOICE) {
    enter(AC_ADJUST);
    lastSample = lastSensorReport = millis();
    readACLevel();
    setACBaseline();
  } else if (state == SUPPLY_CHOICE) {
    enter(WAIT_HAND);
    Serial.println(F("Place your hand in front of the supply sensor."));
    Serial.println(F("Keep your hand within 2-10 cm for one second."));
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
    Serial.print(F("<FAN_PWM,"));
    Serial.print(fanPwm);
    Serial.println('>');
  }
  // 끝에서 시작한 경우에만 이동할 여유가 생긴 첫 위치로 기준을 한 번 재설정한다.
  if (acTarget == 0) {
    if (hasACRange()) setACBaseline();
    return;
  }
  if (heldForSecond(raiseAC ? acLevel >= acTarget : acLevel <= acTarget)) {
    finalAcLevel = acLevel;
    Serial.println(F("<CLEAR,2>"));
    Serial.println();
    Serial.println(F("================================"));
    Serial.println(F("       CHAPTER 2 CLEAR"));
    Serial.println(F("================================"));
    Serial.println();
    enter(CHAPTER2_CLEAR);
    chapter2ClearedAt = millis();
    chapter2Completed = true;
    startMotor(false);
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
  if (heldForSecond(echoUs != 0 && cm >= 2 && cm <= 10)) {
    enter(CHAPTER3_CLEAR);
    Serial.println(F("Supplies collected successfully!"));
    Serial.println(F("<CLEAR,3>"));
    Serial.println();
    Serial.println(F("================================"));
    Serial.println(F("       CHAPTER 3 CLEAR"));
    Serial.println(F("================================"));
    Serial.println();
  }
}

// 엔딩 문구 전송으로 릴레이 차단이 지연되지 않게 정지 절차부터 시작한다.
void finishGame() {
  enter(FINISHED);
  stopMotor();
  showRingLevel(PIXELS);
}

// 릴레이가 꺼진 직후 한 번만 실행한다.
void playEnding() {
  Serial.println(F("================================"));
  Serial.println(F("         GAME CLEAR"));
  Serial.println(F("================================"));
  Serial.println();
  Serial.println(F("All missions completed."));
  Serial.println(F("You survived another day in the barracks!"));
  Serial.println();
  Serial.println(F("<FINISH>"));
  startSong(success, sizeof(success) / sizeof(Note));
}

void setup() {
  setupMotor();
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
  updateMotor();
  // 송풍 중에도 가변저항 측정과 통과 판정을 계속한다.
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
    case CHAPTER3_CLEAR: finishGame(); break;
    case FINISHED: break;  // 창문, 생활관 LED와 파란색·빨간색 링을 유지하며 RESET 대기
    default: break;  // 나머지 상태는 명령, 멜로디 종료 또는 버튼을 기다린다.
  }
}
