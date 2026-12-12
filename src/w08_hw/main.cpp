#include <Arduino.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

const int FIRST_PIN = 2;
const int LED_COUNT = 8;

const byte ALL_ON = 0xFF;
const byte ALL_OFF = 0x00;

// -------------------- LED 출력 --------------------

void led_write(byte value) {
  value = ~value;

  for (int i = 0; i < LED_COUNT; i++) {
    digitalWrite(FIRST_PIN + i, (value >> i) & 1);
  }
}

// -------------------- UART 출력 --------------------

void tx_char(char txChar) {
  Serial.write(txChar);
}

void tx_str(char* txStr, int len) {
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

// -------------------- LED 동작 --------------------

void led_all_onoff(int count) {
  for (int i = 0; i < count; i++) {
    led_write(ALL_ON);
    delay(300);

    led_write(ALL_OFF);
    delay(300);
  }
}

void led_alternating(byte pattern, int count) {
  for (int i = 0; i < count; i++) {
    led_write(pattern);
    delay(300);

    led_write(~pattern);
    delay(300);
  }
}

void led_shift(int count) {
  for (int c = 0; c < count; c++) {
    for (int i = 0; i < LED_COUNT; i++) {
      led_write(1 << i);
      delay(80);
    }

    for (int i = LED_COUNT - 2; i > 0; i--) {
      led_write(1 << i);
      delay(80);
    }
  }

  led_write(1 << 0);
  delay(80);
}

// -------------------- 프로토콜 설정 --------------------

const byte STX = '<';
const byte ETX = '>';

const byte CMD_ALL_ONOFF = '1';
const byte CMD_ALT = '2';
const byte CMD_SHIFT = '4';

// FSM 상태
// 0 : STX 대기
// 1 : COMMAND 수신
// 2 : DATA 수신 후 ETX 대기

byte decode = 0;
byte command = 0;

const byte DATA_SIZE = 16;
char data_buffer[DATA_SIZE];
byte data_length = 0;

bool ready = false;

// -------------------- 패킷 수신 --------------------

void rx_decode() {
  while (Serial.available() > 0 && !ready) {
    char c = Serial.read();

    if (decode == 0) {
      // STX를 받으면 COMMAND 수신 상태로 이동
      if (c == STX) {
        decode = 1;
        command = 0;
        data_length = 0;
      }
    }

    else if (decode == 1) {
      // COMMAND 한 글자 수신
      command = c;
      decode = 2;
    }

    else if (decode == 2) {
      // ETX를 받으면 패킷 완성
      if (c == ETX) {
        data_buffer[data_length] = '\0';
        ready = true;
        decode = 0;
      }
      else {
        // ETX가 아니면 DATA 저장
        if (data_length < DATA_SIZE - 1) {
          data_buffer[data_length++] = c;
        }
        else {
          Printf("RX error: DATA too long\n");
          decode = 0;
          data_length = 0;
        }
      }
    }
  }
}

// -------------------- 명령 실행 --------------------

void run_command(byte cd, char* data) {
  char* endptr;
  unsigned long count;

  if (cd == CMD_ALL_ONOFF) {
    count = strtoul(data, &endptr, 10);

    if (data[0] == '\0' || *endptr != '\0' ||
        count == 0 || count > 32767UL) {
      Printf("Invalid DATA for command 1\n");
      return;
    }

    Printf("CMD 1: LED ALL ON/OFF %lu times\n", count);
    led_all_onoff((int)count);
  }

  else if (cd == CMD_ALT) {
    byte pattern;

    if (strcmp(data, "AA") == 0) {
      pattern = 0xAA;
    }
    else if (strcmp(data, "55") == 0) {
      pattern = 0x55;
    }
    else {
      Printf("Invalid DATA for command 2\n");
      return;
    }

    Printf("CMD 2: LED ALT, start pattern %s, 3 times\n", data);
    led_alternating(pattern, 3);
  }

  else if (cd == CMD_SHIFT) {
    count = strtoul(data, &endptr, 10);

    if (data[0] == '\0' || *endptr != '\0' ||
        count == 0 || count > 32767UL) {
      Printf("Invalid DATA for command 4\n");
      return;
    }

    Printf("CMD 4: LED SHIFT %lu times\n", count);
    led_shift((int)count);
  }

  else {
    Printf("Invalid command: %c\n", cd);
  }
}

// -------------------- 초기화 --------------------

void setup() {
  for (int i = 0; i < LED_COUNT; i++) {
    pinMode(FIRST_PIN + i, OUTPUT);
  }

  led_write(ALL_OFF);
  Serial.begin(9600);

  Printf("UART LED controller ready\n");
}

// -------------------- 메인 루프 --------------------

void loop() {
  rx_decode();

  if (ready) {
    run_command(command, data_buffer);

    ready = false;
    command = 0;
    data_length = 0;

    led_write(ALL_OFF);
  }
}
