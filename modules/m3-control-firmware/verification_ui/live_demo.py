"""Hold and Wave controls for the M3 Verification Center's manual HIL session."""
import math
import queue
import sys
import textwrap

import parameters

sys.path.insert(0, str(parameters.HIL))
import hil_sim as hil

WAVE_CENTER_MM = 500
WAVE_AMPLITUDE_MM = 100
WAVE_FREQUENCY_HZ = 0.2
LIVE_MODES = ("hold", "wave")


class DemoSession:
    def __init__(self):
        self.actions = queue.Queue()
        self.events = queue.Queue()
        self.mode = "hold"
        self.wave_start = None
        self.pending = None

    def note(self, text):
        self.events.put(("note", text))

    def set_mode(self, mode):
        if mode != self.mode:
            self.mode = mode
            self.wave_start = None
            self.events.put(("mode", mode))

    def actions_for(self, op, now):
        commands = []
        if self.pending and now - self.pending[1] > 1:
            self.pending = None
            self.note("Mod komutu doğrulanamadı. Kart durumunu kontrol edin.")
        while not self.actions.empty():
            action, value = self.actions.get_nowait()
            if action == "mode":
                if self.pending or value == self.mode or value not in LIVE_MODES:
                    continue
                if not op.status:
                    self.note("Kartın ilk durum mesajı bekleniyor.")
                    continue
                if op.status.get("state") in ("run", "launch"):
                    self.note("Mod değiştirmek için önce Stop’a basın.")
                    continue
                self.pending = (op.next_id, now)
                commands.append(op.command(now, "mode", mode=value))
            elif action == "wave" and self.mode == "wave":
                self.wave_start = None if self.wave_start is not None else now
                self.events.put(("wave", self.wave_start is not None))
        return commands

    def operator(self, factory):
        session = self

        class Operator(factory):
            def step(self, now):
                return super().step(now) + session.actions_for(self, now)

            def receive(self, now, datagrams):
                previous = len(self.acks)
                super().receive(now, datagrams)
                mode = (self.status or {}).get("mode")
                if isinstance(mode, str):
                    session.set_mode(mode)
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
                if session.mode == "wave":
                    if session.wave_start is None:
                        return WAVE_CENTER_MM
                    phase = 2 * math.pi * WAVE_FREQUENCY_HZ * (now - session.wave_start)
                    return WAVE_CENTER_MM + WAVE_AMPLITUDE_MM * math.sin(phase)
                return super().target(now)

            def step(self, now):
                if session.mode not in LIVE_MODES:
                    self.next_send = now
                    return []
                return super().step(now)

        return Targets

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
        for idx, name in enumerate(LIVE_MODES):
            modes[name] = button(name, name.title(), .735 + idx * .087, .78, .08,
                                 lambda n=name: self.actions.put(("mode", n)))
        wave = button("wave_play", "Dalgayı çalıştır", .735, .717, .16,
                      lambda: self.actions.put(("wave", None)))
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
            note.set_text({"hold": "Sürgü ile hedef yüksekliği seçin.",
                           "wave": "Merkez 500 mm   ·   Genlik 100 mm   ·   0,2 Hz"}.get(
                               mode, "Kart hedefi bu panelin dışından alıyor."))
            fig.canvas.draw_idle()

        show("hold")

        def refresh():
            while not self.events.empty():
                kind, value = self.events.get_nowait()
                if kind == "mode":
                    show(value)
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
    parameters.main(hil.parse_args(), demo=DemoSession())


if __name__ == "__main__":
    main()
