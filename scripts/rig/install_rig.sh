#!/bin/bash
# Run once on the Ubuntu laptop: builds the bridges and the dashboard, gives lasting access to the USB port of M3, puts
# icons on the desktop (hand, dashboard) and backs up the camera settings. The repository may be in any folder.
set -e
KAYNAK="$(cd "$(dirname "$0")" && pwd)"
HEDEF="$HOME/ultrasonik_baslat"
mkdir -p "$HEDEF"
command -v gcc >/dev/null || { echo "gcc yok: sudo apt install build-essential"; exit 1; }
gcc -O2 -Wall -o "$HEDEF/hand_bridge" "$KAYNAK/hand_bridge.c"
g++ -std=c++17 -O2 -Wall -o "$HEDEF/phone_bridge" "$KAYNAK/phone_bridge.cpp"
[ "$KAYNAK" = "$HEDEF" ] || cp "$KAYNAK/start_rig.sh" "$HEDEF/start_rig.sh"
chmod +x "$HEDEF/start_rig.sh"
M2="$(cd "$KAYNAK/../../modules/m2-vision-estimation" 2>/dev/null && pwd)" || { echo "M2 bulunamadi: bu dosyayi repodaki scripts/rig icinden calistirin"; exit 1; }
printf '%s\n' "$M2" > "$HEDEF/m2_path.txt"
echo "M2: $M2"

echo "M3'un USB izni icin sifreniz sorulabilir (bir kez)."
echo 'SUBSYSTEM=="tty", ATTRS{idVendor}=="1a86", MODE="0666"' | sudo tee /etc/udev/rules.d/99-ultrasonik.rules >/dev/null
sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=tty

MASA="$(xdg-user-dir DESKTOP 2>/dev/null || echo "$HOME/Desktop")"
mkdir -p "$MASA"
simge() {    # file, name, comment, mode of start_rig.sh
    cat > "$MASA/$1" <<S
[Desktop Entry]
Type=Application
Name=$2
Comment=$3
Exec="$HEDEF/start_rig.sh" $4
Icon=media-playback-start
Terminal=true
S
    chmod +x "$MASA/$1"
    gio set "$MASA/$1" metadata::trusted true 2>/dev/null || true
}
simge ultrasonik.desktop "Ultrasonik" "Kamera, kayit ve el takibi" el

# The dashboard and the phone app need M4 and M5. Without them the hand mode works as before.
panel_derle() {
    cd "$KAYNAK/../.." && cmake --preset default && cmake --build build --parallel --target gateway studio &&
        cd modules/m4-motion-model-twin && cmake --preset default && cmake --build --preset default --parallel --target m4
}
PANEL=""
if ! command -v cmake >/dev/null || ! command -v clang >/dev/null || ! command -v wasm-ld >/dev/null; then
    echo "UYARI: panel kurulmadi. Isterseniz: sudo apt install cmake clang lld   ve bu dosyayi yeniden calistirin"
else
    echo "Panel derleniyor, birkac dakika surebilir..."
    if (panel_derle) > "$HEDEF/panel_derleme.txt" 2>&1; then
        PANEL=1
        simge ultrasonik_panel.desktop "Ultrasonik Panel" "Kamera, kayit ve panel" panel
    else
        echo "UYARI: panel derlenemedi, ayrinti: $HEDEF/panel_derleme.txt"
    fi
fi

YEDEK="$HOME/yedek"
mkdir -p "$YEDEK"
cp "$M2/config/m2_config.json" "$M2/config/calibration.json" "$YEDEK/" 2>/dev/null && echo "Kamera ayarlari yedeklendi: $YEDEK" || echo "UYARI: kamera ayarlari yedeklenemedi"
echo "TAMAM. Masaustundeki 'Ultrasonik' simgesine cift tiklayin (el takibi)."
[ -z "$PANEL" ] || echo "Topu panelden ya da telefondan oynatmak icin 'Ultrasonik Panel' simgesine cift tiklayin."
