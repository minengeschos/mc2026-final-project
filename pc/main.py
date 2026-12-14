"""슬기로운 병영생활 — Arduino가 보내는 상태를 표시하는 PC 화면."""
import tkinter as tk
from tkinter import ttk
from collections import deque
from queue import Empty
from datetime import datetime

from game_data import Game, CHAPTER, CHAPTERS, CHOICES
from serial_manager import SerialManager, ports

NAVY, BLUE, TEAL, ORANGE = "#102B55", "#2057A1", "#108A8B", "#D97706"
BG, WHITE, MUTED, LINE = "#F3F5F8", "#FFFFFF", "#526782", "#DFE6EF"
FONT = "맑은 고딕"


def font(size, bold=False):
    # 음수 크기는 픽셀 단위다. Windows 배율과 관계없이 캔버스와 비례한다.
    return (FONT, -size, "bold" if bold else "normal")


def button(parent, name, fn, bg=WHITE, fg=NAVY):
    return tk.Button(parent, text=name, command=fn, bg=bg, fg=fg, relief="flat",
                     activebackground="#D9E9FA", activeforeground=NAVY, bd=0,
                     disabledforeground="#95A6BE", cursor="hand2", font=font(15, True))


class App:
    def __init__(self, root):
        self.root = root
        root.title("슬기로운 병영생활")
        root.geometry("1280x720")
        root.minsize(1100, 650)
        root.configure(bg=BG)
        self.io = SerialManager()
        self.game = Game()
        self.history = deque(maxlen=1000)
        self.log = None
        self.status = tk.StringVar(value="연결 안 됨")
        self.notice = ""
        self.ready = False
        self.closing = False
        self.header()
        self.footer()
        self.canvas = tk.Canvas(root, bg=BG, highlightthickness=0)
        self.canvas.pack(fill="both", expand=True)
        self.canvas.bind("<Configure>", self.draw)
        root.protocol("WM_DELETE_WINDOW", self.close)
        self.refresh()
        self.controls()
        root.after(30, self.poll)

    def header(self):
        bar = tk.Frame(self.root, bg=NAVY, height=76)
        bar.pack(fill="x")
        bar.pack_propagate(False)
        badge = tk.Canvas(bar, bg=NAVY, width=40, height=44, highlightthickness=0)
        badge.pack(side="left", padx=(26, 10))
        badge.create_polygon(3, 4, 37, 4, 37, 28, 20, 41, 3, 28, fill="#28B3AE")
        for y in (12, 21):
            badge.create_line(10, y, 20, y+6, 30, y, fill=WHITE, width=3)
        tk.Label(bar, text="슬기로운 병영생활", font=font(25, True), bg=NAVY, fg=WHITE).pack(side="left")
        tk.Label(bar, textvariable=self.status, width=16, font=font(14, True),
                 bg=NAVY, fg="#9DE5DF").pack(side="right", padx=(4, 18))
        self.link = button(bar, "연결", self.toggle, TEAL, WHITE)
        self.link.pack(side="right", ipadx=15, ipady=5)
        self.scan = button(bar, "새로고침", self.refresh, "#24456F", WHITE)
        self.scan.pack(side="right", padx=9, ipadx=10, ipady=5)
        style = ttk.Style()
        style.configure("Port.TCombobox", padding=6)
        self.combo = ttk.Combobox(bar, state="readonly", width=14, font=font(15), style="Port.TCombobox")
        self.combo.pack(side="right")
        self.combo.bind("<<ComboboxSelected>>", lambda e: self.controls())
        tk.Label(bar, text="COM 포트", font=font(14), fg=WHITE, bg=NAVY).pack(side="right", padx=12)

    def footer(self):
        bar = tk.Frame(self.root, bg=WHITE, height=74)
        bar.pack(side="bottom", fill="x")
        bar.pack_propagate(False)
        self.actions = {}
        for title, cmd in (("게임 시작", "START"), ("상태 조회", "STATUS"), ("게임 초기화", "RESET")):
            b = button(bar, title, lambda c=cmd: self.send(c),
                       BLUE if cmd == "START" else BG, WHITE if cmd == "START" else NAVY)
            b.pack(side="left", padx=(26 if cmd == "START" else 9, 0), ipadx=22, ipady=8)
            self.actions[cmd] = b
        button(bar, "통신 로그 보기", self.open_log, "#E7EFFB", BLUE).pack(
            side="right", padx=26, ipadx=18, ipady=8)
        self.info = tk.Label(bar, text="", font=font(13), fg=MUTED, bg=WHITE)
        self.info.pack(side="left", padx=16)

    def controls(self):
        busy = self.io.worker is not None
        self.combo.configure(state="disabled" if busy else "readonly")
        self.scan.configure(state="disabled" if busy else "normal")
        self.link.configure(text="연결 해제" if busy else "연결",
                            state="normal" if busy or self.combo.get() in self.combo["values"] else "disabled")
        for cmd, b in self.actions.items():
            enabled = self.ready and (cmd != "START" or self.game.state == "IDLE")
            b.configure(state="normal" if enabled else "disabled")
        self.draw()

    def refresh(self):
        try:
            names = ports()
        except OSError as exc:
            names = []
            self.record("오류", str(exc))
        self.combo["values"] = names
        if self.combo.get() not in names:
            self.combo.set("포트 선택" if names else "포트 없음")
        self.notice = "" if names else "USB를 연결하고 새로고침을 누르세요."
        self.controls()

    def toggle(self):
        if self.io.worker:
            self.io.disconnect()
            self.ready = False
            self.status.set("연결 해제 중")
        elif self.combo.get() in self.combo["values"] and self.io.connect(self.combo.get()):
            self.game = Game()
            self.status.set("보드 준비 중")
            self.notice = "UNO 초기화를 기다리고 있습니다."
        self.controls()

    def send(self, cmd):
        if not self.ready or not self.io.send(cmd):
            self.notice = "연결 상태를 확인한 뒤 다시 시도하세요."
        else:
            self.notice = "보드 응답 대기 중"
        self.draw()

    def record(self, kind, data, stamp=None):
        stamp = stamp or datetime.now().strftime("%H:%M:%S.%f")[:-3]
        line = f"{stamp}   {kind}   {data}\n"
        self.history.append(line)
        if self.log and self.log.winfo_exists():
            self.log.configure(state="normal")
            self.log.insert("end", line)
            if int(self.log.index("end-1c").split(".")[0]) > 1001:
                self.log.delete("1.0", "2.0")
            self.log.see("end")
            self.log.configure(state="disabled")

    def open_log(self):
        if self.log and self.log.winfo_exists():
            self.log.winfo_toplevel().lift()
            return
        win = tk.Toplevel(self.root)
        win.title("통신 로그 · 최근 1,000줄")
        win.geometry("820x440")
        scroll = ttk.Scrollbar(win)
        scroll.pack(side="right", fill="y")
        self.log = tk.Text(win, font=font(14), bg=NAVY, fg=WHITE, padx=16, pady=12,
                           yscrollcommand=scroll.set, wrap="word")
        self.log.pack(fill="both", expand=True)
        scroll.configure(command=self.log.yview)
        self.log.insert("end", "".join(self.history))
        self.log.see("end")
        self.log.configure(state="disabled")

    def poll(self):
        # 패킷 순서를 보존한다. 모든 위젯 접근은 Tk 메인 스레드에서만 수행한다.
        changed = False
        for _ in range(100):
            try:
                stamp, kind, data = self.io.events.get_nowait()
            except Empty:
                break
            if kind in ("rx", "tx"):
                self.record("수신" if kind == "rx" else "송신", data, stamp)
                if kind == "rx" and self.game.receive(data):
                    if data.startswith(("<STATE,", "<ACK,", "<ERR,")):
                        self.notice = ""
                    changed = True
                continue
            if kind == "ready" and not self.io.stop.is_set():
                self.ready = True
                self.status.set(f"{data} 연결됨")
                self.notice = ""
                self.record("연결", data, stamp)
            elif kind == "closed":
                self.io.worker = None
                self.ready = False
                self.status.set("연결 오류" if data else "연결 안 됨")
                self.notice = "USB 연결과 포트 점유 상태를 확인하세요." if data else ""
                self.record("오류" if data else "연결", data or "연결 해제", stamp)
                self.game = Game()
            changed = True
        if changed:
            self.controls()
        if not self.closing:
            self.root.after(30, self.poll)

    def close(self):
        self.closing = True
        self.io.disconnect()
        self.wait_closed()

    def wait_closed(self):
        if self.io.worker and self.io.worker.is_alive():
            self.root.after(30, self.wait_closed)
        else:
            self.root.destroy()

    def box(self, x, y, w, h, color, r=10):
        c = self.canvas
        r = min(r, w/2, h/2)
        c.create_polygon(x+r,y,x+w-r,y,x+w,y,x+w,y+r,x+w,y+h-r,x+w,y+h,
                         x+w-r,y+h,x+r,y+h,x,y+h,x,y+h-r,x,y+r,x,y,
                         smooth=True, splinesteps=16, fill=color)

    def label(self, x, y, text, size=16, color=NAVY, bold=False, anchor="w", width=0):
        return self.canvas.create_text(x, y, text=text, anchor=anchor, font=font(size, bold),
                                       fill=color, width=width)

    def barracks(self, x, y, w, h):
        # 생활관과 산 능선을 벡터 도형으로 그려 창 너비에 맞춘다.
        c = self.canvas
        self.box(x, y, w, h, NAVY, 14)
        right, floor = x+w, y+h
        sun = right-102
        c.create_oval(sun-24,y+18,sun+24,y+66,fill="#FED299",outline="")
        for offset, shade in ((0, "#294E80"), (22, "#246786")):
            c.create_polygon(right-340,floor-1,right-245,y+50+offset,right-195,y+69+offset,
                             right-126,y+35+offset,right-85,y+60+offset,right-46,y+43+offset,
                             right-1,y+65+offset,right-1,floor-1,fill=shade)
        for d in (48, 66, 258, 277):
            a = right-d
            c.create_polygon(a-12,floor,a,floor-43,a+12,floor,fill="#0C405C")
        a = right-233
        c.create_rectangle(a,floor-51,a+151,floor,fill="#B2CCE3",outline="")
        c.create_polygon(a-8,floor-51,a+9,floor-65,a+142,floor-65,a+159,floor-51,fill="#5495BC")
        for i in range(8):
            b = a+9+17*i
            for j in (0, 1):
                c.create_rectangle(b,floor-42+20*j,b+10,floor-31+20*j,outline="",
                                   fill="#FFDA94" if self.game.values.get("LIGHT") else "#345778")
        c.create_rectangle(a+65,floor-25,a+85,floor,fill=NAVY,outline="")
        c.create_line(a+40,floor-64,a+40,floor-96,fill=WHITE,width=2)
        c.create_polygon(a+41,floor-96,a+69,floor-88,a+41,floor-81,fill="#35C6BA")

    def draw(self, event=None):
        c, game = self.canvas, self.game
        w, h = c.winfo_width(), c.winfo_height()
        if w < 500 or h < 300:
            return
        c.delete("all")
        s, v = game.state, game.values
        chapter = CHAPTER.get(s, 0)
        self.info.configure(text=self.notice or ("보드의 마지막 수신값을 표시합니다." if self.ready else ""))
        step = (w-52-24)/3
        for i, title in enumerate(CHAPTERS, 1):
            done = i <= game.cleared
            color = TEAL if done else ORANGE if chapter == i else "#8494AA"
            x = 26+(i-1)*(step+12)
            self.box(x, 14, step, 56, WHITE)
            self.box(x+12, 25, 36, 34, color, 8)
            self.label(x+30,42,f"{i:02}",15,WHITE,True,"center")
            self.label(x+60,42,f"제{i}장  {title}",17,NAVY,True)
            self.label(x+step-16,42,"완료" if done else "진행 중" if chapter == i else "대기",
                       14,color,True,"e")
        x, y, bottom = 26, 84, h-15
        side = min(420, max(348, w*.305))
        left = w-52-18-side
        self.box(x,y,left,bottom-y,WHITE,14)
        banner = min(166, max(108, (bottom-y)*.28))
        self.barracks(x,y,left,banner)
        self.label(x+26,y+banner*.31,"생활관 임무  /  대기" if not chapter else
                   "생활관 임무  /  완료" if chapter == 4 else f"생활관 임무  /  0{chapter}",
                   14,"#8EDBD9",True)
        title = "GAME CLEAR" if chapter == 4 else f"제{chapter}장 - {CHAPTERS[chapter-1]}" if chapter else "슬기로운 병영생활"
        self.label(x+25,y+banner*.66,title,30,WHITE,True)
        speaker, text, context, action = game.scene()
        if not s:
            action = ("상태 조회를 눌러 보드 응답을 확인하세요." if self.ready else
                      "보드 초기화를 기다리세요." if self.io.worker else "상단에서 COM 포트를 선택하고 연결하세요.")
        a, full = x+24, left-48
        top = y+banner
        # 선택지와 안내 영역은 창 하단에 고정해 긴 대사와 겹치지 않게 한다.
        choices = CHOICES.get(s)
        card_y = bottom-140
        limit = card_y if choices else bottom-82
        mid = (top+limit)/2
        if context:
            self.label(a,mid-43,context,15,MUTED,True)
        self.label(a,mid-13 if context else mid-32,speaker,16,BLUE,True)
        self.label(a,mid+24 if context else mid+14,text,21 if left<720 else 23,NAVY,True,width=full)
        if choices:
            width = (full-12)/2
            for i, choice in enumerate(choices):
                bx = a+i*(width+12)
                self.box(bx,card_y,width,52,"#EFF4FB")
                self.box(bx+10,card_y+10,64,32,BLUE,6)
                self.label(bx+42,card_y+26,f"버튼 {i+1}",14,WHITE,True,"center")
                self.label(bx+86,card_y+26,choice,15,NAVY,True)
        self.box(a,bottom-71,full,52,"#FFF1DF" if game.message else "#E5F5F4")
        self.label(a+16,bottom-45,game.message or action,16,"#A34C08" if game.message else "#096569",True,width=full-32)
        self.panel(x+left+18, y, side, bottom, v)

    def panel(self,x,y,w,bottom,v):
        self.box(x,y,w,bottom-y,WHITE,14)
        self.label(x+21,y+30,"생활관 상태",19,NAVY,True)
        self.label(x+w-20,y+30,"마지막 수신값",13,MUTED,False,"e")
        t, hum = v.get("TEMP",(None,None))
        distance = v.get("DIST")
        rows = [
            ("실내 온도", "--" if t is None else f"{t:.1f} ℃"),
            ("실내 습도", "--" if hum is None else f"{hum:.1f} %"),
            ("조도센서 ADC", v.get("LDR","--")),
            ("생활관 전등", "켜짐" if v.get("LIGHT") else "--"),
            ("창문", "열림" if v.get("WINDOW") else "여는 중" if self.game.state=="WINDOW_OPENING" else "--"),
            ("송풍팬", {"ON":"가동 중","HOLD":"풍속 유지","OFF":"정지"}.get(v.get("FAN"),"--")),
            ("초음파 거리", "--" if distance is None else "응답 없음" if not distance else f"{distance:.1f} cm"),
        ]
        high = bottom-119
        dy = (high-y-56)/7
        for i,(key,val) in enumerate(rows):
            yy = y+54+i*dy
            self.canvas.create_line(x+20,yy,x+w-20,yy,fill=LINE)
            self.label(x+21,yy+dy*.5,key,15,MUTED)
            self.label(x+w-21,yy+dy*.5,str(val),16,TEAL if val in ("켜짐","열림","가동 중","풍속 유지") else NAVY,True,"e")
        self.label(x+20,high+20,"냉난방 단계",17,NAVY,True)
        level = v.get("AC_LEVEL")
        self.label(x+w-20,high+20,f"{level or '--'} / 16",16,BLUE,True,"e")
        step = (w-38)/16
        for i in range(16):
            color = (BLUE if i<8 else "#D64C4C") if level and i<level else "#E4EAF1"
            self.box(x+20+i*step,high+42,step-3,27,color,4)
        for i,(title,key) in enumerate((("초기","AC_BASELINE"),("목표","AC_TARGET"),("현재","AC_LEVEL"))):
            self.label(x+20+i*(w-32)/3,high+91,f"{title}  {v.get(key,'--')}",14,MUTED,True)


if __name__ == "__main__":
    root = tk.Tk()
    App(root)
    root.mainloop()
