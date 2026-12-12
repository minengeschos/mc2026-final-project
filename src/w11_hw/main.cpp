/*
  7차시 NeoPixel - 별 모양 회전

  NeoPixel 링 (16개, RGBW)
    IN (Data In) -> A4
    V+           -> 5V
    G            -> GND

  한 번의 로테이션
    1. 별의 꼭짓점을 1 → 2 → 3 → 4 → 5 순서로 켠다.
    2. 완성된 별 모양을 한 칸씩 이동하며 한 바퀴 회전한다.

  반복 속도
    중간 → 빠르게 → 느리게 → 중간 → ...

  라이브러리 : platformio.ini의 해당 환경 아래에 추가
    lib_deps =
      adafruit/Adafruit NeoPixel@1.15.5
*/

#include <Arduino.h>
#include <Adafruit_NeoPixel.h>

const int NEO_PIN = A4;
const int LED_COUNT = 16;
const int STAR_POINTS = 5;

Adafruit_NeoPixel ring(
  LED_COUNT,
  NEO_PIN,
  NEO_GRBW + NEO_KHZ800
);

// LED 0번이 맨 위이고 번호가 시계 방향으로 증가한다고 가정
//
//                 0  (1번)
//          13 (4번)   3 (3번)
//            10 (5번) 6 (2번)
//
// 이미지에서 별을 그리는 순서대로 배치
const int star[STAR_POINTS] = {0, 6, 13, 3, 10};

// 속도별 간격: 숫자가 작을수록 빠름
const int SPEED_MEDIUM = 150;
const int SPEED_FAST = 60;
const int SPEED_SLOW = 300;

// 중간 → 빠르게 → 느리게 → 중간 반복
const int speeds[] = {
  SPEED_MEDIUM,
  SPEED_FAST,
  SPEED_SLOW
};

const int SPEED_COUNT = sizeof(speeds) / sizeof(speeds[0]);

// 별 색상: 노란색
uint32_t starColor;

// 별의 꼭짓점을 순서대로 하나씩 켠다
void draw_star(int interval) {
  ring.clear();
  ring.show();

  for (int i = 0; i < STAR_POINTS; i++) {
    ring.setPixelColor(star[i], starColor);
    ring.show();
    delay(interval);
  }
}

// offset만큼 이동한 별 모양을 출력한다
void show_star(int offset) {
  ring.clear();

  for (int i = 0; i < STAR_POINTS; i++) {
    int position = (star[i] + offset) % LED_COUNT;
    ring.setPixelColor(position, starColor);
  }

  ring.show();
}

// 완성된 별 모양을 지정한 속도로 한 바퀴 회전한다
void rotate_star(int interval) {
  for (int offset = 1; offset <= LED_COUNT; offset++) {
    show_star(offset);
    delay(interval);
  }
}

void setup() {
  ring.begin();
  ring.clear();
  ring.show();

  // Color(빨강, 초록, 파랑, 흰색)
  starColor = ring.Color(128, 128, 0, 0);
}

void loop() {
  for (int i = 0; i < SPEED_COUNT; i++) {
    // 별 그리기 + 한 바퀴 회전 = 한 번의 로테이션
    draw_star(speeds[i]);
    rotate_star(speeds[i]);
  }
}
