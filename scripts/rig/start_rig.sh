#!/bin/bash
# Starts the camera (M2 in hand mode), the recording and the hand bridge together. Closing the camera window ends all.
# The texts for the operator are Turkish.
KLASOR="$(cd "$(dirname "$0")" && pwd)"
[ -n "$M2" ] || M2="$(cat "$KLASOR/m2_path.txt" 2>/dev/null)"   # written by install_rig.sh
M2="${M2:-$HOME/ultrasonik/repo/modules/m2-vision-estimation}"
KAYIT="$HOME/ucuslar"
ISLER=()

bitir() {
    trap - EXIT INT TERM HUP
    [ ${#ISLER[@]} -gt 0 ] && kill "${ISLER[@]}" 2>/dev/null
    echo; echo "Kapandi. Kayit: ${LOG:-yok}"
    echo "12 V'U CEKMEYI UNUTMAYIN."
    [ -t 0 ] && read -r -p "Pencereyi kapatmak icin Enter'a basin. "
    exit "${1:-0}"
}
hata() { echo; echo "BASLAMADI: $*"; bitir 1; }
trap 'bitir 0' EXIT INT TERM HUP

port_bul() {
    [ -n "$PORT" ] && return 0
    local p
    for p in /dev/serial/by-id/*1a86* /dev/ttyUSB*; do      # 1a86: USB chip of the M3 board (CH340)
        [ -e "$p" ] && { PORT="$(readlink -f "$p")"; return 0; }
    done
    return 1
}

echo "=== ULTRASONIK ==="
cd "$M2" 2>/dev/null || hata "M2 klasoru yok: $M2"
[ -x build/m2 ] || hata "build/m2 yok, M2 derlenmemis"
[ -f config/calibration.json ] || hata "kalibrasyon yok. Topu cikarip sunu yazin: cd $M2 && build/m2 calibrate"
[ -x "$KLASOR/hand_bridge" ] || hata "hand_bridge yok, once install_rig.sh calistirin"

port_bul || echo "M3 bekleniyor, USB'sini takin..."
for _ in $(seq 60); do port_bul && break; sleep 1; done
port_bul || hata "M3 bulunamadi"
[ -r "$PORT" ] && [ -w "$PORT" ] || hata "$PORT icin izin yok. M3'u cikarip takin, olmazsa install_rig.sh calistirin"

# leftovers of an earlier start keep the camera and the port busy
pkill -x m2 2>/dev/null && sleep 1
pkill -x hand_bridge 2>/dev/null

mkdir -p "$KAYIT"
LOG="$KAYIT/ucus_$(date +%Y-%m-%d_%H-%M-%S).log"
build/m2 run --view --hand --serial "$PORT" > "$KAYIT/m2_son.txt" 2>&1 &
KAMERA=$!
ISLER+=("$KAMERA")
sleep 3
kill -0 "$KAMERA" 2>/dev/null || { tail -n 5 "$KAYIT/m2_son.txt"; hata "kamera acilmadi (takili mi, baska program kullaniyor mu?)"; }

el_ac() { "$KLASOR/hand_bridge" "$PORT" > "$KAYIT/kopru_son.txt" 2>&1 & KOPRU=$!; ISLER+=("$KOPRU"); }
el_kapat() { [ -n "$KOPRU" ] && kill "$KOPRU" 2>/dev/null && wait "$KOPRU" 2>/dev/null; KOPRU=""; }
el_ac
# everything into the file, only the important lines on the screen
(exec cat "$PORT") > "$LOG" &
ISLER+=($!)
tail --pid=$$ -n +1 -f "$LOG" 2>/dev/null | grep -a --line-buffered -E "KAMERA:|KALKIS|TOP KALKTI|DURDU|BASLAMADI|kapatti|OLCUM|SONUC|KAPAK ANLASILDI|HAT UYARISI" &
ISLER+=($!)
sleep 1
kill -0 "$KOPRU" 2>/dev/null || { cat "$KAYIT/kopru_son.txt"; echo "UYARI: el koprusu calismiyor, top 50 cm'de durur"; }

cat <<S

HAZIR ($PORT). Asagida "60 yukseklik, 60 tanesinde top var" yazmali.
  1. Top en altta olsun, 12 V'u takin, bipleri bekleyin
  2. M3'teki BOOT dugmesine basin: top 50 cm'ye cikar
  3. Elinizi borunun yanina getirin (en cok 70 cm)
  4. Durdurmak icin yine BOOT, sonra 12 V'u cekin

OLCUM: top 50 cm'de durunca buraya  olc  yazip Enter'a basin (80 cm, 2 dakika 12 saniye).
       Olcumde el takibi kapanir; geri acmak icin  el  yazin.
Kapatmak icin once motoru durdurun, sonra kamera penceresinde q'ya basin.

S
# what is typed here goes to M3: olc, dur, hedef 40, durum ...
while kill -0 "$KAMERA" 2>/dev/null; do
    if read -r -t 1 SATIR; then
        case "$SATIR" in
            "") ;;
            el) el_kapat; el_ac; echo "EL TAKIBI ACIK" ;;
            *) case "$SATIR" in olc*|kiyas) el_kapat ;; esac
               printf '\n%s\n' "$SATIR" > "$PORT" ;;
        esac
    elif [ $? -le 128 ]; then wait "$KAMERA"; fi       # no keyboard
done
