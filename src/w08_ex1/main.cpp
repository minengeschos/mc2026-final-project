
/*
  UART Protocol - Command + Data

  Protocol:
    | STX('<') | COMMAND | DATA | ETX('>') |

  Command:
    '1' : LED ALL ON/OFF
    '2' : LED ALTERNATING ON/OFF
    '4' : LED SHIFT

  Examples:
    <13>  : LED ALL ON/OFF 3회
    <2AA> : LED ALT, 0xAA 패턴, 3회 고정
    <45>  : LED 왕복 SHIFT 5회

  LED : D2 ~ D9 (Active Low)
  UART: D0(RX), D1(TX)
*/

#include <Arduino.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

const int FIRST_PIN = 2;
const int LED_COUNT = 8;

const byte ALL_ON  = 0xFF;
const byte ALL_OFF = 0x00;

// 프로토콜 상수
const byte STX = '<';
const byte ETX = '>';

const byte CMD_ALL_ONOFF = '1';
const byte CMD_ALT       = '2';
const byte CMD_SHIFT     = '4';

// 수신 데이터
const int DATA_SIZE = 16;

int decode = 0;
// 0: STX 대기
// 1: COMMAND 수신
// 2: DATA 수신

byte command = 0;
char dataBuffer[DATA_SIZE];
int dataLength = 0;
bool ready = false;

// --------------------------------------------------
// LED 제어
// --------------------------------------------------

void led_write(byte value) {
  // Active Low
  value = ~value;

  for (int i = 0; i < LED_COUNT; i++) {
    digitalWrite(FIRST_PIN + i, (value >> i) & 1);
  }
}

// 전체 LED ON/OFF
void led_all_onoff(int count) {
  for (int i = 0; i < count; i++) {
    led_write(ALL_ON);
    delay(300);

    led_write(ALL_OFF);
    delay(300);
  }
}

// LED 교대 점멸
void led_alternating(byte pattern, int count) {
  for (int i = 0; i < count; i++) {
    led_write(pattern);
    delay(300);

    led_write(~pattern);
    delay(300);
  }
}

// LED 왕복 SHIFT
void led_shift(int count) {
  for (int c = 0; c < count; c++) {

    // D2 -> D9
    for (int i = 0; i < LED_COUNT; i++) {
      led_write((byte)(1U << i));
      delay(80);
    }

    // D8 -> D2
    for (int i = LED_COUNT - 2; i >= 0; i--) {
      led_write((byte)(1U << i));
      delay(80);
    }
  }
}

// --------------------------------------------------
// UART 출력 함수
// --------------------------------------------------

void tx_char(char txChar) {
  Serial.write(txChar);
}

void tx_str(const char* txStr, int len) {
  for (int i = 0; i < len; i++) {
    tx_char(txStr[i]);
  }
}

void Printf(const char* fmt, ...) {
  char text[96];
  va_list args;

  va_start(args, fmt);
  vsnprintf(text, sizeof(text), fmt, args);
  va_end(args);

  tx_str(text, strlen(text));
}

// --------------------------------------------------
// 프로토콜 수신 FSM
// --------------------------------------------------

void rx_decode() {
  while (Serial.available() > 0 && !ready) {

    byte c = Serial.read();

    // 상태 0: STX 대기
    if (decode == 0) {
      if (c == STX) {
        decode = 1;
        command = 0;
        dataLength = 0;
        dataBuffer[0] = '\0';
      }
    }

    // 상태 1: COMMAND 수신
    else if (decode == 1) {
      if (c == CMD_ALL_ONOFF ||
          c == CMD_ALT ||
          c == CMD_SHIFT) {

        command = c;
        decode = 2;
      }
      else {
        Printf("RX error: invalid command\n");
        decode = 0;
      }
    }

    // 상태 2: DATA 수신
    else if (decode == 2) {

      // ETX를 만나면 패킷 완성
      if (c == ETX) {

        if (dataLength > 0) {
          dataBuffer[dataLength] = '\0';
          ready = true;
        }
        else {
          Printf("RX error: empty data\n");
        }

        decode = 0;
      }

      // 데이터 저장
      else {
        if (dataLength < DATA_SIZE - 1) {
          dataBuffer[dataLength++] = (char)c;
          dataBuffer[dataLength] = '\0';
        }
        else {
          Printf("RX error: data too long\n");
          decode = 0;
          dataLength = 0;
        }
      }
    }
  }
}

// --------------------------------------------------
// 명령 실행
// --------------------------------------------------

void run_command(byte cd, const char* data) {

  char* endptr;
  unsigned long value;

  // COMMAND 1: 10진수 반복 횟수
  if (cd == CMD_ALL_ONOFF) {

    value = strtoul(data, &endptr, 10);

    if (*data == '\0' || *endptr != '\0' ||
        value == 0 || value > 1000) {
      Printf("Invalid repeat count\n");
      return;
    }

    Printf("CMD 1: LED ALL ON/OFF x %lu\n", value);
    led_all_onoff((int)value);
  }

  // COMMAND 2: 16진수 패턴, 3회 고정
  else if (cd == CMD_ALT) {

    value = strtoul(data, &endptr, 16);

    if (*data == '\0' || *endptr != '\0' ||
        value > 0xFF) {
      Printf("Invalid HEX pattern\n");
      return;
    }

    Printf("CMD 2: LED ALT, pattern = 0x%02lX\n", value);
    led_alternating((byte)value, 3);
  }

  // COMMAND 4: 10진수 왕복 횟수
  else if (cd == CMD_SHIFT) {

    value = strtoul(data, &endptr, 10);

    if (*data == '\0' || *endptr != '\0' ||
        value == 0 || value > 1000) {
      Printf("Invalid shift count\n");
      return;
    }

    Printf("CMD 4: LED SHIFT x %lu\n", value);
    led_shift((int)value);
  }
}

// --------------------------------------------------
// 초기화 및 메인 루프
// --------------------------------------------------

void setup() {
  for (int i = 0; i < LED_COUNT; i++) {
    pinMode(FIRST_PIN + i, OUTPUT);
  }

  led_write(ALL_OFF);

  Serial.begin(9600);
}

void loop() {
  rx_decode();

  if (ready) {
    run_command(command, dataBuffer);

    ready = false;
    command = 0;
    dataLength = 0;

    led_write(ALL_OFF);
  }
}
