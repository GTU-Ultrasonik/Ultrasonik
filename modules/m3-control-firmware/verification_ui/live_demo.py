"""Hold, Wave and Game controls for the M3 Verification Center's manual HIL session."""
import json
import math
import queue
import struct
import sys
import textwrap

import parameters

sys.path.insert(0, str(parameters.HIL))
import hil_sim as hil
from m3sim import contract as ct

WAVE_CENTER_MM = 500
WAVE_AMPLITUDE_MM = 100
WAVE_FREQUENCY_HZ = 0.2
GAME_LEVELS = 8
GAME_PERIOD_S = 1 / 30
GAME_IN_SIZE = struct.calcsize(ct.FMT[ct.GAME_IN])


class DemoSession:
    def __init__(self, virtual, config):
        self.virtual = virtual
        self.game_port = config.get("game_port")
        self.actions = queue.Queue()
        self.events = queue.Queue()
        self.mode = "hold"
        self.level = 3  # 0..7 on the wire, 1..8 on the panel
        self.range_mm = (100, 850)
        self.wave_start = None
        self.hit = False
        self.seq = 0
        self.game_session = hil.new_session()
        self.next_game = None
        self.port = None
        self.decoder = ct.Decoder()
        self.pending = None

    def note(self, text):
        self.events.put(("note", text))

    def frame(self, now):
        if self.mode != "game" or (self.next_game is not None and now < self.next_game and not self.hit):
            return b""
        payload = ct.pack(ct.GAME_OUT, self.level, int(self.hit), 4 if self.hit else 2, 0)
        frame = ct.encode_frame(ct.GAME_OUT, self.game_session, self.seq, payload)
        self.seq += 1
        self.hit = False
        self.next_game = max(now - .001, self.next_game or now) + GAME_PERIOD_S
        return frame

    def feedback(self, data):
        for frame in self.decoder.feed(data):
            if frame.type == ct.GAME_IN and len(frame.payload) == GAME_IN_SIZE:
                _, low, high, _, _ = ct.unpack(ct.GAME_IN, frame.payload)
                if high > low:
                    self.range_mm = (low, high)

    def set_mode(self, mode):
        if mode != self.mode:
            self.mode = mode
            self.wave_start = None
            self.hit = False
            self.next_game = None
            self.events.put(("mode", mode))

    def actions_for(self, op, now):
        commands = []
        if self.pending and now - self.pending[1] > 1:
            self.pending = None
            self.note("Mod komutu doğrulanamadı. Kart durumunu kontrol edin.")
        while not self.actions.empty():
            action, value = self.actions.get_nowait()
            if action == "mode":
                if self.pending or value == self.mode:
                    continue
                if not op.status:
                    self.note("Kartın ilk durum mesajı bekleniyor.")
                    continue
                if op.status.get("state") in ("run", "launch"):
                    self.note("Mod değiştirmek için önce Stop’a basın.")
                    continue
                if value == "game" and not self.virtual and self.port is None:
                    try:
                        if not self.game_port:
                            raise ValueError("hil_config.json içinde game_port tanımlanmalı.")
                        self.port = hil.open_serial(self.game_port)
                    except (ValueError, OSError) as exc:
                        self.note(f"Oyun seri bağlantısı açılamadı: {exc}")
                        continue
                self.pending = (op.next_id, now)
                commands.append(op.command(now, "mode", mode=value))
            elif action == "level" and self.mode == "game":
                self.level = max(0, min(GAME_LEVELS - 1, self.level + value))
                self.next_game = None
                self.events.put(("level", self.level + 1))
            elif action == "hit" and self.mode == "game":
                if (op.status or {}).get("state") in ("run", "launch"):
                    self.hit = True
                    self.note("Çarpışma gönderiliyor.")
                else:
                    self.note("Çarpışmayı gözlemek için önce oyunu başlatın.")
            elif action == "wave" and self.mode == "wave":
                self.wave_start = None if self.wave_start is not None else now
                self.events.put(("wave", self.wave_start is not None))
        return commands

    def operator(self, factory):
        session = self

        class Operator(factory):
            def step(self, now):
                commands = super().step(now) + session.actions_for(self, now)
                if session.port is not None:
                    session.feedback(session.port.read(4096))
                    data = session.frame(now)
                    if data:
                        session.port.write(data)
                return commands

            def receive(self, now, datagrams):
                previous = len(self.acks)
                super().receive(now, datagrams)
                if self.status and self.status.get("mode") in ("hold", "wave", "game"):
                    session.set_mode(self.status["mode"])
                for ack in self.acks[previous:]:
                    if session.pending and ack["request_id"] == session.pending[0]:
                        if not ack.get("ok"):
                            session.note(f"Mod reddedildi: {ack.get('reason')}")
                        session.pending = None

        return Operator

    def targets(self):
        session = self

        class Targets(hil.HoldTargets):
            def target(self, now):
                if session.mode == "game":
                    low, high = session.range_mm
                    return low + (high - low) * session.level / (GAME_LEVELS - 1)
                if session.mode == "wave":
                    if session.wave_start is None:
                        return WAVE_CENTER_MM
                    phase = 2 * math.pi * WAVE_FREQUENCY_HZ * (now - session.wave_start)
                    return WAVE_CENTER_MM + WAVE_AMPLITUDE_MM * math.sin(phase)
                return super().target(now)

            def step(self, now):
                if session.mode == "game":
                    self.next_send = now
                    return []
                return super().step(now)

        return Targets

    def board(self):
        session = self

        class Board(hil.VirtualBoard):
            def exchange(self, now_ms, usb, m1, datagrams, *args, **kwargs):  # main adds game args
                data = session.frame(now_ms / 1000)
                if data:
                    self.p.stdin.write(self._rec(4, now_ms, data) + self._rec(5, now_ms, b""))
                    self.p.stdin.flush()
                    length, = struct.unpack("<H", self._read(2))
                    session.feedback(self._read(length))
                return super().exchange(now_ms, usb, m1, datagrams, *args, **kwargs)

        return Board

    def add_controls(self, widgets, fig):
        from matplotlib.widgets import Button

        widgets["operator_heading"].set_position((.735, .95))
        widgets["target_heading"].set_position((.735, .838))
        widgets["target_heading"].set_text("Hedef kaynağı")
        for key in ("Reset", "Start", "Stop"):
            ax = widgets[key].ax
            box = ax.get_position()
            ax.set_position([box.x0, .876, box.width, .05])

        def button(key, title, x, y, width, action):
            widget = Button(fig.add_axes([x, y, width, .042]), title, color="#f0f4f2", hovercolor="#d4e6de")
            widget.label.set_fontsize(9)
            widget.on_clicked(lambda _: action())
            widgets[key] = widget
            return widget

        modes = {}
        for idx, name in enumerate(("hold", "wave", "game")):
            modes[name] = button(name, name.title(), .735 + idx * .087, .78, .08,
                                 lambda n=name: self.actions.put(("mode", n)))
        wave = button("wave_play", "Dalgayı çalıştır", .735, .717, .16,
                      lambda: self.actions.put(("wave", None)))
        down = button("down", "−", .735, .717, .032, lambda: self.actions.put(("level", -1)))
        level = fig.text(.806, .737, f"Seviye {self.level + 1}/{GAME_LEVELS}", ha="center", va="center", fontsize=10)
        up = button("up", "+", .846, .717, .032, lambda: self.actions.put(("level", 1)))
        hit = button("hit", "Çarpışma gönder", .885, .717, .104, lambda: self.actions.put(("hit", None)))
        note = fig.text(.735, .688, "", va="center", fontsize=8, color="#325247")
        slider = widgets["slider"]

        def show(mode):
            for name, widget in modes.items():
                widget.color = "#bbdfcc" if name == mode else "#f0f4f2"
                widget.ax.set_facecolor(widget.color)
            slider.ax.set_visible(mode == "hold")
            slider.set_active(mode == "hold")
            wave.ax.set_visible(mode == "wave")
            wave.set_active(mode == "wave")
            wave.label.set_text("Dalgayı çalıştır")
            for widget in (down, up, hit):
                widget.ax.set_visible(mode == "game")
                widget.set_active(mode == "game")
            level.set_visible(mode == "game")
            note.set_text({"hold": "Sürgü ile hedef yüksekliği seçin.",
                           "wave": "Merkez 500 mm   ·   Genlik 100 mm   ·   0,2 Hz",
                           "game": "M5 oyun kartı benzetimi"}[mode])
            fig.canvas.draw_idle()

        show("hold")

        def refresh():
            while not self.events.empty():
                kind, value = self.events.get_nowait()
                if kind == "mode":
                    show(value)
                elif kind == "level":
                    level.set_text(f"Seviye {value}/{GAME_LEVELS}")
                elif kind == "wave":
                    wave.label.set_text("Dalgayı durdur" if value else "Dalgayı çalıştır")
                else:
                    note.set_text(textwrap.fill(value, 54))
                fig.canvas.draw_idle()

        timer = fig.canvas.new_timer(interval=75)
        timer.add_callback(refresh)
        timer.start()
        widgets["mode_timer"] = timer
        fig.canvas.mpl_connect("close_event", lambda _: timer.stop())


def main():
    args = hil.parse_args()
    config = json.loads(args.config.read_text(encoding="utf-8"))
    session = DemoSession(bool(args.virtual), config)
    try:
        parameters.main(args, demo=session)
    finally:
        if session.port is not None:
            session.port.close()


if __name__ == "__main__":
    main()
