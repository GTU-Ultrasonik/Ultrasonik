#!/bin/bash
# Starts the camera (M2 in hand mode), the recording and the hand bridge together. Closing the camera window ends all.
# "start_rig.sh telefon": M4's phone app sets the target instead of the hand (M5's gateway, M4's trajectory program and
# phone_bridge; build them first).
# "start_rig.sh panel": M5's dashboard sets the target, the phone app too. "m4 board" is the bridge, and M4's model shows
# the ghost ball in the twin. install_rig.sh builds what it needs.
# The texts for the operator are Turkish.
KLASOR="$(cd "$(dirname "$0")" && pwd)"
[ -n "$M2" ] || M2="$(cat "$KLASOR/m2_path.txt" 2>/dev/null)"   # written by install_rig.sh
M2="${M2:-$HOME/ultrasonik/repo/modules/m2-vision-estimation}"
KAYIT="$HOME/ucuslar"
MOD="${1:-el}"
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
if [ "$MOD" = telefon ] || [ "$MOD" = panel ]; then
    REPO="$(cd "$M2/../.." && pwd)"
    GATEWAY="$REPO/build/modules/m5-gateway-dashboard-game/gateway"
    M4="$REPO/modules/m4-motion-model-twin/build/m4"
    PROGRAM=phone_bridge
    EL=()
    [ -x "$GATEWAY" ] || hata "gateway derlenmemis: $GATEWAY"
    [ -x "$M4" ] || hata "m4 derlenmemis: $M4"
elif [ "$MOD" = el ]; then
    PROGRAM=hand_bridge
    EL=(--hand)
else
    hata "bilinmeyen mod: $MOD (el, telefon ya da panel)"
fi
[ "$MOD" = panel ] && PROGRAM="m4 board"
[ "$MOD" = panel ] || [ -x "$KLASOR/$PROGRAM" ] || hata "$PROGRAM yok, once install_rig.sh calistirin"

port_bul || echo "M3 bekleniyor, USB'sini takin..."
for _ in $(seq 60); do port_bul && break; sleep 1; done
port_bul || hata "M3 bulunamadi"
[ -r "$PORT" ] && [ -w "$PORT" ] || hata "$PORT icin izin yok. M3'u cikarip takin, olmazsa install_rig.sh calistirin"

# leftovers of an earlier start keep the camera and the port busy
pkill -x m2 2>/dev/null && sleep 1
pkill -x hand_bridge 2>/dev/null
pkill -x phone_bridge 2>/dev/null
[ "$MOD" = panel ] && { pkill -x gateway; pkill -f "build/m4 (trajectory|model|board)"; } 2>/dev/null

mkdir -p "$KAYIT"
LOG="$KAYIT/ucus_$(date +%Y-%m-%d_%H-%M-%S).log"
build/m2 run --view "${EL[@]}" --serial "$PORT" > "$KAYIT/m2_son.txt" 2>&1 &
KAMERA=$!
ISLER+=("$KAMERA")
sleep 3
kill -0 "$KAMERA" 2>/dev/null || { tail -n 5 "$KAYIT/m2_son.txt"; hata "kamera acilmadi (takili mi, baska program kullaniyor mu?)"; }

# everything into the file, only the important lines on the screen
: > "$LOG"
(exec cat "$PORT") >> "$LOG" &
ISLER+=($!)
if [ "$MOD" != el ]; then
    "$GATEWAY" --log-dir "$KAYIT" > "$KAYIT/gateway_son.txt" 2>&1 &
    GATEWAY_IS=$!
    (cd "$REPO/modules/m4-motion-model-twin" && exec "$M4" trajectory) > "$KAYIT/m4_son.txt" 2>&1 &
    M4_IS=$!
    ISLER+=("$GATEWAY_IS" "$M4_IS")
fi
if [ "$MOD" = panel ]; then "$M4" model > "$KAYIT/m4_model_son.txt" 2>&1 & ISLER+=($!); fi
kopru_ac() {
    if [ "$MOD" = panel ]; then "$M4" board "$LOG" --port "$PORT" > "$KAYIT/kopru_son.txt" 2>&1 &
    elif [ "$MOD" = telefon ]; then "$KLASOR/phone_bridge" "$PORT" "$LOG" > "$KAYIT/kopru_son.txt" 2>&1 &
    else "$KLASOR/hand_bridge" "$PORT" > "$KAYIT/kopru_son.txt" 2>&1 &
    fi
    KOPRU=$!; ISLER+=("$KOPRU")
}
kopru_kapat() { [ -n "$KOPRU" ] && kill "$KOPRU" 2>/dev/null && wait "$KOPRU" 2>/dev/null; KOPRU=""; }
kopru_ac
tail --pid=$$ -n +1 -f "$LOG" 2>/dev/null | grep -a --line-buffered -E "KAMERA:|KALKIS|TOP KALKTI|DURDU|BASLAMADI|kapatti|OLCUM|SONUC|KAPAK ANLASILDI|HAT UYARISI" &
ISLER+=($!)
sleep 1
kill -0 "$KOPRU" 2>/dev/null || { cat "$KAYIT/kopru_son.txt"; echo "UYARI: $PROGRAM calismiyor, top 50 cm'de durur"; }
if [ "$MOD" != el ]; then
    kill -0 "$GATEWAY_IS" 2>/dev/null && kill -0 "$M4_IS" 2>/dev/null ||
        { tail -n 5 "$KAYIT/gateway_son.txt" "$KAYIT/m4_son.txt"; hata "gateway ya da m4 acilmadi (baska terminalde acik mi?)"; }
    echo "Telefona yazilacak adres: $(hostname -I | awk '{print $1}')"
    UCUNCU="Uygulamada 'Steer from this phone'u acin, surguyu yavasca kaydirin"
    if [ "$MOD" = panel ]; then
        UCUNCU="Tarayicidaki panelde (127.0.0.1:8080) 'Take control'a basin. Yukseklik: Centre. Dalga: Sine ya da Asym.
     Paneldeki Stop motoru durdurur; Start ve Reset calismaz, motor yalniz BOOT ile baslar.
     Dalgadan sonra yeni ucusta top sabit dursun istiyorsaniz kalkistan once Hold'a basin"
        xdg-open http://127.0.0.1:8080/ >/dev/null 2>&1 &
    fi
else
    UCUNCU="Elinizi borunun yanina getirin (en cok 70 cm)"
fi

cat <<S

HAZIR ($PORT). Asagida "60 yukseklik, 60 tanesinde top var" yazmali.
  1. Top en altta olsun, 12 V'u takin, bipleri bekleyin
  2. M3'teki BOOT dugmesine basin: top 50 cm'ye cikar
  3. $UCUNCU
  4. Durdurmak icin yine BOOT, sonra 12 V'u cekin

OLCUM: top 50 cm'de durunca buraya  olc  yazip Enter'a basin (80 cm, 2 dakika 12 saniye).
       Olcumde el / telefon / panel topu oynatmaz; geri acmak icin  $MOD  yazin.
Kapatmak icin once motoru durdurun, sonra kamera penceresinde q'ya basin.

S
# what is typed here goes to M3: olc, dur, hedef 40, durum ...
while kill -0 "$KAMERA" 2>/dev/null; do
    if read -r -t 1 SATIR; then
        case "$SATIR" in
            "") ;;
            panel) [ "$MOD" = panel ] && printf '\nmod el\n' > "$PORT" && echo "TAKIP ACIK: panel" ;;  # m4 board waits for it
            "$MOD") kopru_kapat; kopru_ac; echo "TAKIP ACIK: $MOD" ;;
            *) case "$SATIR" in olc*|kiyas) [ "$MOD" = panel ] || kopru_kapat ;; esac
               printf '\n%s\n' "$SATIR" > "$PORT" ;;
        esac
    elif [ $? -le 128 ]; then wait "$KAMERA"; fi       # no keyboard
done
