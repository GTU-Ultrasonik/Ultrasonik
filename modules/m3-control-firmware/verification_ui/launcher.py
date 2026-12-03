"""Compact board selection for the M3 live test panel."""
import queue
import subprocess
import threading
import tkinter as tk
from tkinter import messagebox

PAPER = "#f5f6f2"
INK = "#193a39"
ACCENT = "#136451"
MUTED = "#45605a"


class Launcher(tk.Tk):
    def __init__(self, board_config, run_live):
        super().__init__()
        self.title("M3 · Hold, Wave ve Game test paneli")
        self.geometry("610x370")
        self.minsize(570, 348)
        self.configure(bg=PAPER)
        self.board_config = board_config
        self.run_live = run_live
        self.results = queue.SimpleQueue()
        self.running = False
        self.protocol("WM_DELETE_WINDOW", self.close)

        body = tk.Frame(self, bg=PAPER, padx=32, pady=24)
        body.pack(fill="both", expand=True)
        tk.Label(body, text="M3 Test Paneli", bg=PAPER, fg=INK,
                 font=("Segoe UI", 24, "bold")).pack(anchor="w")
        tk.Label(body, text="Kontrol kartı", bg=PAPER, fg=MUTED,
                 font=("Segoe UI", 11, "bold")).pack(anchor="w", pady=(16, 6))
        choices = tk.Frame(body, bg=PAPER)
        choices.pack(fill="x")
        self.mode = tk.StringVar(value="virtual")
        self.radios = []
        for column, (key, name) in enumerate((("virtual", "Sanal kart"), ("esp32", "ESP32"))):
            choices.columnconfigure(column, weight=1, uniform="cards")
            radio = tk.Radiobutton(choices, text=name, variable=self.mode, value=key,
                indicatoron=False, selectcolor="#d7eae2", bg="white", fg=INK,
                activebackground="#e6eee8", activeforeground=INK, relief="flat",
                offrelief="flat", overrelief="solid", bd=1, cursor="hand2",
                font=("Segoe UI", 14, "bold"), pady=10, command=self.selection)
            radio.grid(row=0, column=column, sticky="ew", padx=(0, 6) if column == 0 else (6, 0))
            self.radios.append(radio)
        self.hint = tk.StringVar()
        tk.Label(body, textvariable=self.hint, bg=PAPER, fg=MUTED, justify="left",
                 anchor="w", wraplength=490, height=2, font=("Segoe UI", 11)).pack(fill="x", pady=(6, 14))
        self.open_button = tk.Button(body, text="Canlı paneli aç", command=self.open_panel,
            bg=ACCENT, fg="white", activebackground="#0b5444", activeforeground="white",
            cursor="hand2", bd=0, font=("Segoe UI", 12, "bold"), padx=22, pady=10)
        self.open_button.pack(anchor="w")
        self.selection()

    def selection(self):
        virtual = self.mode.get() == "virtual"
        self.hint.set("M3 bilgisayarda çalışır. Kart bağlantısı gerekmez." if virtual else
                      "M3 bağlı ESP32’de çalışır. Top, kamera ve fan bilgisayarda simüle edilir.")
        for radio in self.radios:
            selected = radio.cget("value") == self.mode.get()
            radio.configure(text=("●   " if selected else "○   ") +
                            ("Sanal kart" if radio.cget("value") == "virtual" else "ESP32"))

    def open_panel(self):
        if self.running:
            return
        virtual = self.mode.get() == "virtual"
        if not virtual:
            if not self.board_config.is_file():
                messagebox.showinfo(
                    "ESP32 bağlantısı",
                    f"Bağlantı ayarları bulunamadı. Seri portları şu dosyada tanımlayın.\n\n{self.board_config}",
                    parent=self,
                )
                return
            if not messagebox.askyesno(
                "ESP32 bağlantısı",
                "Programlanmış ESP32 ve simülatör bağlantıları hazır mı? "
                "Bu deneyde fiziksel düzenek ve fanların bağlantısı kesilmiş olmalı.",
                parent=self,
            ):
                return

        self.running = True
        for widget in (*self.radios, self.open_button):
            widget.configure(state="disabled")
        self.hint.set("Canlı oturum açılıyor. Oturumu bitirmek için grafik penceresini kapatın.")

        def worker():
            try:
                error = self.run_live(virtual)
            except (OSError, subprocess.SubprocessError) as exc:
                error = str(exc)
            self.results.put(error)

        threading.Thread(target=worker, daemon=True).start()
        self.after(200, self.poll)

    def poll(self):
        try:
            error = self.results.get_nowait()
        except queue.Empty:
            self.after(200, self.poll)
            return

        self.running = False
        for widget in (*self.radios, self.open_button):
            widget.configure(state="normal")
        self.selection()
        if error:
            messagebox.showerror("Oturum tamamlanamadı", error, parent=self)

    def close(self):
        if self.running:
            messagebox.showinfo("Canlı oturum", "Oturumu kapatmak için grafik penceresini kapatın.", parent=self)
        else:
            self.destroy()
