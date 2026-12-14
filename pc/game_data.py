"""펌웨어가 보낸 상태와 마지막 수신값만 보관한다."""
import re

CHAPTERS = ("아침 기상", "일과 중 휴식", "보급품 수령")
STATES = (
    ("IDLE",),
    ("WAKE", "WAIT_DARK", "READ_DHT", "VENT_COLD", "VENT_NORMAL", "VENT_HOT",
     "WINDOW_OPENING", "CHAPTER1_CLEAR"),
    ("AC_CHOICE", "AC_ADJUST", "CHAPTER2_CLEAR"),
    ("CHIME", "SUPPLY_CHOICE", "WAIT_HAND", "CHAPTER3_CLEAR"),
    ("FINISHED",),
)
CHAPTER = {state: n for n, group in enumerate(STATES) for state in group}
VENT = ("창문을 연다.", "못 들은 척한다.")
CHOICES = {
    "VENT_COLD": VENT, "VENT_NORMAL": VENT, "VENT_HOT": VENT,
    "AC_CHOICE": ("냉난방 온도를 조절한다.", "무시한다."),
    "SUPPLY_CHOICE": ("보급품을 수령하러 간다.", "계속 누워 있는다."),
}
# 화자, 대사, 행동 안내. 선택지는 화면에 표시만 하고 실제 버튼으로 입력한다.
LINES = {
    "IDLE": ("생활관", "오늘도 평화로운 병영생활이 시작됩니다.", "버튼 1 또는 게임 시작 버튼을 눌러주세요."),
    "WAKE": ("기상 방송", "기상! 기상!\n전 생활관은 기상하시기 바랍니다.", "기상나팔이 끝날 때까지 기다리세요."),
    "WAIT_DARK": ("정 병장", "야, 기상나팔 안 들리냐? 불 좀 켜라.", "조도센서 보정 중입니다. 센서를 가리지 마세요."),
    "READ_DHT": ("생활관", "생활관의 온도와 습도를 확인하고 있습니다.", "측정 결과를 기다리세요."),
    "VENT_COLD": ("정 병장", "아침부터 춥네. 그래도 환기는 해야지.\n창문 좀 열어라.", ""),
    "VENT_NORMAL": ("정 병장", "생활관 공기가 답답하다.\n창문 좀 열어서 환기해라.", ""),
    "VENT_HOT": ("정 병장", "아침부터 왜 이렇게 덥냐?\n창문 좀 열어라.", ""),
    "WINDOW_OPENING": ("생활관", "창문을 열고 있습니다.", "창문이 열릴 때까지 기다리세요."),
    "CHAPTER1_CLEAR": ("제1장 완료", "아침 기상과 생활관 환기를 완료했습니다.", "잠시 후 휴식 시간이 시작됩니다."),
    "AC_CHOICE": ("정 병장", "냉난방 설정을 확인해라.", ""),
    "AC_ADJUST": ("냉난방기", "가변저항을 돌려 목표 단계에 맞추세요.", "보드의 목표 단계 수신을 기다리세요."),
    "CHAPTER2_CLEAR": ("제2장 완료", "냉난방 설정을 완료했습니다.", "잠시 후 행정반 방송이 시작됩니다."),
    "CHIME": ("행정반", "행정반에서 안내방송이 시작됩니다.", "방송을 들어보세요."),
    "SUPPLY_CHOICE": ("정 병장", "야, 행정반 가서 우리 생활관 보급품 좀 받아와라.", ""),
    "WAIT_HAND": ("보급품 수령처", "초음파센서 앞에 손을 놓으세요.", "센서에서 2~10cm 거리에 손을 1초간 유지하세요."),
    "CHAPTER3_CLEAR": ("제3장 완료", "보급품 수령을 완료했습니다.", "모든 임무를 마쳤습니다."),
    "FINISHED": ("임무 완료", "모든 임무를 완료했습니다.\n오늘도 무사히 하루를 넘겼습니다.", "다시 하려면 게임 초기화를 누르세요."),
}
FIELDS = {"LDR": (0, 1023), "LDR_BASELINE": (10, 1023), "LDR_THRESHOLD": (0, 1023),
          "AC_LEVEL": (1, 16), "AC_BASELINE": (1, 16), "AC_TARGET": (1, 16),
          "SERVO": (0, 180), "FAN_PWM": (0, 255), "PWM": (0, 255)}
CODES = {
    "STATE": CHAPTER, "ACK": ("START", "RESET", "PIXEL_RED", "PIXEL_GREEN", "PIXEL_BLUE", "PIXEL_OFF", "PIXEL_TEST"),
    "LIGHT": ("ON",), "WINDOW": ("OPEN",), "FAN": ("ON", "OFF", "HOLD"),
    "ERR": ("INVALID_CMD", "LDR_TOO_DARK"), "CLEAR": ("1", "2", "3"),
    "DEBUG": ("BUZZER_START", "BUZZER_STOP"), "RELAY": ("ON", "OFF"),
    "RELAY_POLARITY": ("ACTIVE_HIGH", "ACTIVE_LOW"), "MOTOR": ("START", "STOP"),
    **{k: ("HIGH", "LOW") for k in ("RELAY_PIN", "STBY", "AIN1", "AIN2")},
}


def parse(frame):
    # 잘못된 값이나 일반 텍스트는 화면 상태에 반영하지 않는다.
    if not (frame.isascii() and frame.startswith("<") and frame.endswith(">")):
        return None
    key, *args = frame[1:-1].split(",")
    if key in ("WRONG", "FINISH") and not args:
        return key, True
    if key in ("TEMP", "DIST"):
        if not all(re.fullmatch(r"-?\d{1,4}(?:\.\d+)?", x) for x in args):
            return None
        values = tuple(map(float, args))
        if key == "TEMP" and len(values) == 2 and -40 <= values[0] <= 80 and 0 <= values[1] <= 100:
            return key, values
        if key == "DIST" and len(values) == 1 and 0 <= values[0] <= 432:
            return key, values[0]
    if len(args) == 1:
        arg = args[0]
        if key in CODES and arg in CODES[key]:
            return key, arg
        if key in FIELDS and arg.isdigit() and len(arg) <= 4:
            low, high = FIELDS[key]
            if low <= int(arg) <= high:
                return key, int(arg)
    return None


class Game:
    def __init__(self):
        self.state = None
        self.values = {}
        self.cleared = 0
        self.message = ""

    def receive(self, frame):
        packet = parse(frame)
        if packet is None:
            return False
        key, value = packet
        if (key, value) in (("ACK", "RESET"), ("STATE", "IDLE")):
            self.__init__()
            if key == "STATE":
                self.state = value
        elif key == "STATE":
            if value != self.state:
                self.message = ""
            self.state = value
            # 이미 지난 챕터는 수신한 FSM 순서로만 표시한다.
            self.cleared = max(self.cleared, CHAPTER[value] - 1)
            if value.endswith("_CLEAR"):
                self.cleared = CHAPTER[value]
        elif key == "CLEAR":
            self.cleared = int(value)
        elif key == "FINISH":
            # 종료 프레임도 보드가 직접 보내는 완료 확인이다.
            self.state = "FINISHED"
            self.cleared = 3
            self.message = ""
        elif key == "WRONG":
            self.message = "정 병장   “뭐 하냐? 다시 생각해 봐라.”"
        elif key == "ERR":
            self.message = ("너무 어둡습니다. 센서 주변을 밝게 해 주세요." if value == "LDR_TOO_DARK"
                            else "보드가 명령을 거부했습니다. 상태를 조회하세요.")
        else:
            if key == "LDR_THRESHOLD":
                self.message = ""
            if key == "AC_BASELINE":
                self.values.pop("AC_TARGET", None)
                self.values.pop("AC_LEVEL", None)
            self.values[key] = value
        return True

    def scene(self):
        s, v = self.state, self.values
        speaker, text, action = LINES.get(s, ("생활관", "오늘도 평화로운 병영생활이 시작됩니다.", ""))
        context = ""
        if s in CHOICES:
            action = "실제 보드의 버튼 1 또는 버튼 2를 누르세요."
        # 중간 연결로 보정 결과를 놓쳐도 LDR 로그는 보정 완료 후에만 수신된다.
        if s == "WAIT_DARK" and ("LDR_THRESHOLD" in v or "LDR" in v):
            action = "조도센서를 손으로 가리고 0.5초간 유지하세요."
        if s == "SUPPLY_CHOICE":
            context = "행정반 방송    각 생활관에서는 보급품을 수령하시기 바랍니다."
        temp = v.get("TEMP", (None, None))[0]
        if s == "AC_CHOICE" and temp is not None:
            context = f"현재 생활관 온도는 {temp:.1f}℃입니다."
            text = ("야, 너무 춥다. 난방 온도 좀 올려라." if temp < 16 else
                    "야, 좀 덥다. 에어컨 온도 좀 내려라." if temp < 26 else
                    "야, 너무 덥다. 에어컨 온도 좀 내려라.")
        if s == "AC_ADJUST":
            base, goal, now = (v.get(k) for k in ("AC_BASELINE", "AC_TARGET", "AC_LEVEL"))
            if goal and base:
                up = goal > base
                reached = now is not None and (now >= goal if up else now <= goal)
                if reached:
                    action = "목표 범위입니다. 1초간 유지하고 보드의 판정을 기다리세요."
                else:
                    action = (f"{goal}단계 이상으로 올리고" if up else f"{goal}단계 이하로 내리고") + " 1초간 유지하세요."
            elif base and temp is not None:
                if temp < 16 and base > 13:
                    action = "기준을 다시 잡도록 먼저 13단계 이하로 내리세요."
                elif temp >= 16 and base < 4:
                    action = "기준을 다시 잡도록 먼저 4단계 이상으로 올리세요."
        return speaker, text, context, action
