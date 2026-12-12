
/*
  마이크로컨트롤러응용 - PCINT 기반 LED 제어
  대상: Arduino Uno (ATmega328P)

  LED 8개 : D2 ~ D9 (Active Low)
  SW1 : D10 (PB2) - 모드 순환
  SW2 : D11 (PB3) - 주기 증가
  SW3 : D12 (PB4) - 주기 감소

  각 모드의 프레임 진행 상태를 저장하고,
  다시 해당 모드로 돌아오면 이어서 실행한다.
*/

#include <Arduino.h>
#include <avr/interrupt.h>

const byte FIRST_LED_PIN = 2;
const byte LED_COUNT = 8;

const byte SW1_PIN = 10;
const byte SW2_PIN = 11;
const byte SW3_PIN = 12;

const unsigned long DEBOUNCE_MS = 200;
const unsigned int START_INTERVAL_MS = 300;
const unsigned int MIN_INTERVAL_MS = 100;
const unsigned int MAX_INTERVAL_MS = 500;
const unsigned int INTERVAL_STEP_MS = 50;

volatile byte sw_event = 0;
volatile unsigned long last_press =
    (unsigned long)(-DEBOUNCE_MS);
volatile byte prev_pb = 0x1C;

// PCINT0: Port B 핀 변화 인터럽트
ISR(PCINT0_vect) {
  const byte now = PINB & 0x1C;
  const byte fell = prev_pb & ~now;
  prev_pb = now;

  const unsigned long current_time = millis();

  if (current_time - last_press < DEBOUNCE_MS) {
    return;
  }

  last_press = current_time;

  if (fell & (1 << PB2)) sw_event |= 0x01;
  if (fell & (1 << PB3)) sw_event |= 0x02;
  if (fell & (1 << PB4)) sw_event |= 0x04;
}

// LED 출력
void led_write(byte value) {
  const byte output = ~value;

  for (byte i = 0; i < LED_COUNT; ++i) {
    digitalWrite(
      FIRST_LED_PIN + i,
      (output >> i) & 1
    );
  }
}

// 모드 상수
const byte MODE_DEFAULT = 0;
const byte MODE_PATTERN_1 = 1;
const byte MODE_PATTERN_2 = 2;
const byte MODE_SHIFT = 3;
const byte MODE_COUNT = 4;

// 현재 모드
byte mode = MODE_DEFAULT;

// 각 모드의 진행 프레임을 개별 저장
byte frame_index[MODE_COUNT] = {0, 0, 0, 0};

// 공통 점멸 주기
unsigned int interval_ms = START_INTERVAL_MS;
unsigned long last_frame = 0;

// 기본 점멸
byte frame_default(byte frame) {
  return (frame & 1) ? 0x55 : 0xAA;
}

// 동작 1
byte frame_pattern_1(byte frame) {
  return (frame & 1) ? 0x0F : 0xF0;
}

// 동작 2
byte frame_pattern_2(byte frame) {
  return (frame & 1) ? 0x3C : 0xC3;
}

// 동작 3: LED 왕복 이동, 총 14프레임
byte frame_shift(byte frame) {
  const byte phase = frame % 14;
  const byte led_index =
      (phase <= 7) ? phase : 14 - phase;

  return (1 << led_index);
}

// 현재 모드의 저장된 프레임을 출력
void draw_frame() {
  byte value;
  byte current_frame = frame_index[mode];

  switch (mode) {
    case MODE_PATTERN_1:
      value = frame_pattern_1(current_frame);
      break;

    case MODE_PATTERN_2:
      value = frame_pattern_2(current_frame);
      break;

    case MODE_SHIFT:
      value = frame_shift(current_frame);
      break;

    default:
      value = frame_default(current_frame);
      break;
  }

  led_write(value);
}

// 모드 전환
// 기존 프레임 번호는 초기화하지 않음
void start_mode(byte new_mode) {
  mode = new_mode;
  last_frame = millis();

  // 저장해 둔 프레임부터 표시
  draw_frame();
}

// 주기 증가
void increase_interval() {
  interval_ms += INTERVAL_STEP_MS;

  if (interval_ms > MAX_INTERVAL_MS) {
    interval_ms = MIN_INTERVAL_MS;
  }
}

// 주기 감소
void decrease_interval() {
  if (interval_ms <= MIN_INTERVAL_MS) {
    interval_ms = MAX_INTERVAL_MS;
  } else {
    interval_ms -= INTERVAL_STEP_MS;
  }
}

void setup() {
  for (byte i = 0; i < LED_COUNT; ++i) {
    pinMode(FIRST_LED_PIN + i, OUTPUT);
  }

  pinMode(SW1_PIN, INPUT_PULLUP);
  pinMode(SW2_PIN, INPUT_PULLUP);
  pinMode(SW3_PIN, INPUT_PULLUP);

  // PCINT 그룹 0 활성화
  PCICR |= (1 << PCIE0);

  // PB2, PB3, PB4의 핀 변화 감지 활성화
  PCMSK0 |=
      (1 << PCINT2) |
      (1 << PCINT3) |
      (1 << PCINT4);

  draw_frame();
  last_frame = millis();
}

void loop() {
  // 이벤트를 안전하게 읽고 초기화
  noInterrupts();
  const byte event = sw_event;
  sw_event = 0;
  interrupts();

  // SW1: 다음 모드로 전환
  if (event & 0x01) {
    start_mode((mode + 1) % MODE_COUNT);
    return;
  }

  // SW2: 주기 증가
  if (event & 0x02) {
    increase_interval();
  }

  // SW3: 주기 감소
  if (event & 0x04) {
    decrease_interval();
  }

  // 현재 모드의 프레임 갱신
  if (millis() - last_frame >= interval_ms) {
    ++frame_index[mode];

    // 모드별 프레임 순환
    if (mode == MODE_SHIFT) {
      if (frame_index[mode] >= 14) {
        frame_index[mode] = 0;
      }
    } else {
      if (frame_index[mode] >= 2) {
        frame_index[mode] = 0;
      }
    }

    draw_frame();
    last_frame = millis();
  }
}
