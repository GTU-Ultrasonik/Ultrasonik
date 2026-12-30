/*
 * M3 on the rig with the brushless motor (env:esp32_rig). M2's camera height in, throttle for M1 (esp32_esc) out.
 * Stands alone: no Wi-Fi, M4, M5 or game board. The operator texts are Turkish.
 *   USB serial : heights from M2 (binary frames). The same port also takes the text commands and prints the log.
 *   Serial2    : M1. M3 GPIO17 -> M1 GPIO16, M3 GPIO16 <- M1 GPIO17, GND - GND.
 *   BOOT button: start / stop.
 * Commands: basla, dur, hedef 40, sinus, denge 1082.8 (us), kp 1, ki 0.3, kd 0.5, kf 0.6, sertlik 100, durum,
 *           mod el / mod dugme (who sets the target: "hedef" from the hand bridge, or the knob),
 *           titresim 0 / 1 (M1 moves the pulse between two ESC steps), kiyas (four settings in turn at 50 cm)
 *   Knob       : 10k potentiometer, ends to 3V3 and GND, wiper to GPIO34.
 * Throttle in the contract's rpm field: ESC pulse = 1000 us + value / 20.
 */
#include <Arduino.h>
#include <esp_random.h>
#include <string.h>

extern "C" {
#include "m3_contract.h"
#include "m3_ctrl.h"
}

static const int M1_RX = 16, M1_TX = 17, PIN_BOOT = 0, PIN_KNOB = 34;
static const float START_MAX_MM = 150.0f;  /* the ball must lie on the grille at the start */
static const float TOP_MM = 900.0f;        /* above this for TOP_MS: stop */
static const uint32_t TOP_MS = 2500;
static float to_us(float n) { return 1000.0f + n * 0.05f; }
static float from_us(float us) { return (us - 1000.0f) * 20.0f; }
static const float LAUNCH_UNDER = 70.0f, LAUNCH_RAMP = 20.0f, LIFT_OVER = 10.0f; /* 3.5 us, 1 us/s, 0.5 us */
static const float HOVER_BAND = 60.0f;     /* 3 us */
static float hover_set = 1656.0f;          /* what "denge" set: the launch starts below it */

static m3_ctrl_t c;
static ct_decoder_t dec_m1, dec_m2;
static ct_seq_track_t height_seq;
static uint32_t g_now;                     /* one clock reading per loop: printing takes time */
static uint32_t n_state, n_height, n_valid, rx_rpm;
static uint32_t n_m1_bad;                  /* starts of M1 frames with a wrong type or length: noise on the wire */
static uint32_t rate_ms, rate_h0, rate_v0, rate_h, rate_v;
static uint16_t rpm_hist[7];
static uint8_t rpm_n;

enum { GO_OFF, GO_RESET, GO_CONFIG, GO_START, GO_FLY };
static int go;
static uint32_t go_ms, top_since;
static uint32_t seen_ms;
static bool hidden;                        /* the camera sends pictures, but no ball: it lies in the black collar */
static bool sine;
static uint32_t sine_ms;

static int stiff = 100;                    /* percent */

/* Only one source sets the target at a time. Hand mode after a reset: a board without a knob works as before. */
static bool knob_mode;
static float knob_raw = -1.0f;             /* filtered ADC value, -1 before the first reading */
static const float KNOB_LO = 100.0f, KNOB_HI = 4000.0f;     /* the ADC is not linear near its ends */
static const float KNOB_MIN_MM = 150.0f, KNOB_MAX_MM = 800.0f; /* the range of "hedef" */
static const float KNOB_STEP_MM = 5.0f;    /* smaller changes are noise */

static float knob_mm(float raw)
{
    const float x = (raw - KNOB_LO) / (KNOB_HI - KNOB_LO);
    return KNOB_MIN_MM + (x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x) * (KNOB_MAX_MM - KNOB_MIN_MM);
}

static m3_ff_cfg_t gains;                  /* 100 percent */

static void stiffness(int percent)
{
    stiff = percent;
    const float g = (float)percent * 0.01f;
    c.ff.cfg.kp = gains.kp * g;
    c.ff.cfg.kd = gains.kd * g;
    c.ff.cfg.ki = gains.ki * g * g;
}

/* kiyas: four settings in turn at the same height and in the same air, 25 s each; the first 5 s are not counted */
static const uint32_t TURN_MS = 25000, TURN_SKIP_MS = 5000;
static const struct { bool dither; int stiff; } SETS[4] = {{false, 100}, {true, 100}, {false, 60}, {true, 60}};
static int turn = -1;                      /* -1: no comparison running */
static uint32_t turn_ms, turn_n[4];
static float turn_sum[4], turn_max[4];

static void turn_begin(int k)
{
    turn = k;
    turn_ms = g_now;
    c.no_dither = !SETS[k].dither;
    stiffness(SETS[k].stiff);
    Serial.printf("KIYAS: titresim %d, sertlik %d\n", SETS[k].dither, SETS[k].stiff);
}

/* called every 100 ms while the ball flies */
static void turn_run()
{
    const uint32_t in = g_now - turn_ms;
    if (in >= TURN_SKIP_MS) {
        const float e = fabsf(c.h_used_mm - c.target_mm);
        turn_sum[turn] += e;
        turn_n[turn]++;
        if (e > turn_max[turn]) turn_max[turn] = e;
    }
    if (in < TURN_MS) return;
    Serial.printf("KIYAS SONUC: titresim %d, sertlik %d: ort %.2f cm, en cok %.1f cm (%u s)\n", SETS[turn].dither, SETS[turn].stiff,
                  turn_sum[turn] * 0.1f / turn_n[turn], turn_max[turn] * 0.1f, (unsigned)(turn_n[turn] / 10));
    turn_begin((turn + 1) % 4);
}

static const char *m1_text()
{
    static const char *const S[] = {"kapali", "hazir", "calisiyor", "ARIZA", "E-STOP"};
    static const char *const F[] = {"", " (M3'ten mesaj kesildi)", " (kalkista hiz sinyali yok)", " (hiz sinyali kesildi)",
                                    " (E-stop: GPIO35 GND'ye bagli mi?)", " (yeni acildi)", " (ic kontrol)", " (M3 yeniden basladi)"};
    static char t[80];
    if (!c.have_fs || g_now - c.fs_rx_ms > 300) return "SES YOK";
    snprintf(t, sizeof t, "%s%s", c.fs.state <= 4 ? S[c.fs.state] : "?", c.fs.fault_code <= 7 ? F[c.fs.fault_code] : " ?");
    return t;
}

static const char *reason_text(m3_result_t r)
{
    switch (r) {
    case RES_REFUSED_NO_HEIGHT: return "kameradan yukseklik gelmiyor (M2 calisiyor mu, topu goruyor mu?)";
    case RES_REFUSED_NO_FAN_STATE: return "M1'den ses yok";
    case RES_REFUSED_ESTOP: return "acil durdurma basili ya da GPIO35 bosta";
    default: return m3_result_name(r);
    }
}

static const char *cause_text(m3_cause_t k)
{
    switch (k) {
    case CAUSE_NO_HEIGHT: return "kamera topu 0.2 saniye goremedi";
    case CAUSE_FAN_STATE_LOST: return "M1'den ses kesildi";
    case CAUSE_M1_FAULT: return "M1 ariza verdi";
    case CAUSE_ESTOP: return "acil durdurma";
    case CAUSE_LAUNCH_FAILED: return "top 35 saniyede kalkmadi";
    default: return m3_cause_name(k);
    }
}

/* a double pulse on the speed wire shows a wrong speed for a moment: the middle one of the last seven is used */
static uint16_t speed_filter(uint16_t v)
{
    rpm_hist[rpm_n++ % 7] = v;
    uint16_t a[7];
    memcpy(a, rpm_hist, sizeof a);
    for (int i = 1; i < 7; i++)
        for (int j = i; j > 0 && a[j] < a[j - 1]; j--) {
            uint16_t t = a[j];
            a[j] = a[j - 1];
            a[j - 1] = t;
        }
    return a[3];
}

static void send_cmd(const ct_fan_cmd_t &m, uint32_t seq)
{
    uint8_t p[CT_FAN_CMD_LEN], f[CT_MAX_FRAME];
    uint8_t n = ct_pack_fan_cmd(p, &m);
    Serial2.write(f, ct_encode_frame(f, CT_FAN_CMD, c.session, seq, p, n));
}

/* M1 sends only fan_state, always CT_FAN_STATE_LEN long. The decoder believes the length byte: when noise changes it, up to
 * 269 bytes (more than 100 ms) are waited for and the good frames in between come too late ("M1'den ses kesildi").
 * A start with another type or length is dropped at once and the search goes on one byte later. */
static bool m1_next(ct_frame_t *f)
{
    for (;;) {
        if (ct_decoder_poll(&dec_m1, f)) return true;
        if (dec_m1.n < 4 || (dec_m1.buf[2] == CT_FAN_STATE && dec_m1.buf[3] == CT_FAN_STATE_LEN)) return false;
        dec_m1.n--;
        memmove(dec_m1.buf, dec_m1.buf + 1, dec_m1.n);
        n_m1_bad++;
    }
}

static void m1_rx()
{
    ct_frame_t f;
    while (Serial2.available()) {
        for (bool got = ct_decoder_feed(&dec_m1, (uint8_t)Serial2.read(), &f) || m1_next(&f); got; got = m1_next(&f)) {
            ct_fan_state_t s;
            if (f.type != CT_FAN_STATE || !ct_unpack_fan_state(f.payload, f.len, &s)) continue;
            s.bottom_rpm = speed_filter(s.bottom_rpm);
            rx_rpm = s.bottom_rpm;
            n_state++;
            m3_ctrl_on_fan_state(&c, f.session, f.seq, &s, g_now);
        }
    }
}

static void flight_start()
{
    if (go != GO_OFF) return;
    m3_cond_t k = m3_ctrl_conditions(&c, g_now);
    if (k.height_fresh && c.h_used_mm > START_MAX_MM) {
        Serial.printf("BASLAMADI: top %.0f cm'de gorunuyor, altta olmali\n", c.h_used_mm * 0.1f);
        return;
    }
    if (seen_ms == 0 || g_now - seen_ms > 5000) {
        Serial.println("BASLAMADI: kamera topu gormuyor. Topu en alta birakin");
        return;
    }
    sine = false;
    turn = -1;
    c.h_rest_mm = c.h_used_mm;
    if (!knob_mode) m3_ctrl_set_hold_target(&c, 500.0f); /* the knob's height stays: knob_run sends only changes */
    /* M1 switched off while M3 was idle: Start and Reset are both refused then */
    if (c.fsm.state == ST_IDLE && c.fs.state != M1_ARMED) m3_fsm_init(&c.fsm, g_now);
    if (c.fsm.state != ST_IDLE) {
        m3_result_t r = m3_ctrl_event(&c, EV_RESET, g_now);
        if (r != RES_PENDING) {
            Serial.printf("BASLAMADI: %s. M1: %s\n", reason_text(r), m1_text());
            return;
        }
    }
    go = GO_RESET;
    go_ms = g_now;
}

static void flight_stop(const char *why)
{
    m3_ctrl_event(&c, EV_STOP, g_now);
    go = GO_OFF;
    sine = false;
    Serial.println(why);
}

/* reset -> fan_config -> start, as an operator would do it */
static void flight_run()
{
    if (go == GO_RESET) {
        if (c.fsm.state == ST_IDLE) {
            ct_fan_config_t k = {0, 0, 20000, 900}; /* M1 runs open loop: there is no speed signal */
            uint8_t p[CT_FAN_CONFIG_LEN], f[CT_MAX_FRAME];
            uint8_t n = ct_pack_fan_config(p, &k);
            Serial2.write(f, ct_encode_frame(f, CT_FAN_CONFIG, c.session, c.out_seq++, p, n));
            go = GO_CONFIG;
            go_ms = g_now;
        } else if (g_now - go_ms > 1200) {
            go = GO_OFF;
            Serial.printf("BASLAMADI: M1 hazir olmadi. M1: %s\n", m1_text());
        }
    } else if (go == GO_CONFIG && g_now - go_ms > 100) {
        c.cfg.hover_rpm = hover_set;
        c.cfg.launch_rpm = hover_set - LAUNCH_UNDER;
        m3_result_t r = m3_ctrl_event(&c, EV_START, g_now);
        go = r == RES_OK ? GO_START : GO_OFF;
        go_ms = g_now;
        if (r == RES_OK) Serial.printf("KALKIS: fan hizlaniyor, top %.1f cm'de duruyor. s,hedef_mm,top_mm,istenen_us,uygulanan_us,denge_us\n", c.h_rest_mm * 0.1f);
        else Serial.printf("BASLAMADI: %s. M1: %s\n", reason_text(r), m1_text());
    } else if (go == GO_START && c.fsm.state == ST_RUN) {
        /* the speed that lifted the ball is the best guess of the speed that carries it */
        float n = (float)rx_rpm - LIFT_OVER;
        c.cfg.hover_rpm = n < hover_set - HOVER_BAND ? hover_set - HOVER_BAND : n > hover_set + HOVER_BAND ? hover_set + HOVER_BAND : n;
        stiffness(stiff);
        Serial.printf("TOP KALKTI, gaz %.2f us, denge %.2f us alindi\n", to_us((float)rx_rpm), to_us(c.cfg.hover_rpm));
        go = GO_FLY;
        go_ms = g_now;
        top_since = g_now;
    }
    if (go < GO_START) return;
    if (c.fsm.state == ST_FAULT) {
        Serial.printf("UCUS DURDU: %s. M1: %s\n", cause_text(c.fsm.cause), m1_text());
        go = GO_OFF;
        sine = false;
        return;
    }
    if (g_now - go_ms > 1000 && c.fs.state == M1_OFF) { /* M3's own state machine does not notice this */
        Serial.printf("M1 kendini kapatti: %s\n", m1_text());
        flight_stop("UCUS DURDU");
        return;
    }
    if (c.h_used_mm < TOP_MM || go != GO_FLY) top_since = g_now;
    if (g_now - top_since > TOP_MS) {
        flight_stop("UCUS DURDU: top tepede kaldi");
        return;
    }
    if (go == GO_FLY && sine)
        m3_ctrl_set_hold_target(&c, 500.0f + 150.0f * sinf((float)(g_now - sine_ms) * 0.001f * 2.0f * (float)M_PI / 15.0f));
}

/* one reading every 5 ms, filtered over about 50 ms */
static void knob_run()
{
    static uint32_t read_ms;
    static float sent_mm;
    if (g_now - read_ms < 5) return;
    read_ms = g_now;
    const float raw = (float)analogRead(PIN_KNOB);
    knob_raw = knob_raw < 0.0f ? raw : knob_raw + 0.1f * (raw - knob_raw);
    if (!knob_mode) {
        sent_mm = 0.0f;                    /* the next "mod dugme" takes the knob's place at once */
        return;
    }
    const float mm = knob_mm(knob_raw);
    if (fabsf(mm - sent_mm) < KNOB_STEP_MM) return;
    sent_mm = mm;
    m3_ctrl_set_hold_target(&c, mm);
}

/* ---- text commands ---- */
static void status()
{
    Serial.printf("KAMERA: saniyede %u yukseklik, %u tanesinde top var, top %.1f cm, bozuk %u | M1: %s | M3: %s | denge %.2f us | M1 hatti bozuk %u | mod %s, dugme %.0f cm\n",
                  (unsigned)rate_h, (unsigned)rate_v, c.h_used_mm * 0.1f, (unsigned)dec_m2.crc_errors, m1_text(),
                  m3_state_name(c.fsm.state), to_us(c.cfg.hover_rpm), (unsigned)(dec_m1.crc_errors + n_m1_bad),
                  knob_mode ? "dugme" : "el", knob_mm(knob_raw) * 0.1f);
}

static void command(String s)
{
    s.trim();
    s.toLowerCase();
    if (s == "basla") flight_start();
    else if (s == "dur") flight_stop("DURDU");
    else if (s == "durum") status();
    else if (s == "mod el" || s == "mod dugme") {
        if (turn >= 0) {                   /* end a comparison with the normal settings */
            turn = -1;
            c.no_dither = false;
            stiffness(100);
        }
        sine = false;
        knob_mode = s == "mod dugme";
        Serial.printf("MOD %s\n", knob_mode ? "DUGME" : "EL");
    } else if (knob_mode && (s == "kiyas" || s == "sinus")) Serial.println("once: mod el");
    else if (s == "titresim 0" || s == "titresim 1") {
        turn = -1;
        c.no_dither = s == "titresim 0";
        Serial.printf("TITRESIM %d\n", !c.no_dither);
    } else if (s == "kiyas") {
        if (go == GO_FLY) {
            sine = false;
            m3_ctrl_set_hold_target(&c, 500.0f);
            for (int i = 0; i < 4; i++) turn_n[i] = 0, turn_sum[i] = turn_max[i] = 0.0f;
            turn_begin(0);
        } else Serial.println("once: basla");
    }
    else if (s == "sinus") {
        if (go == GO_FLY) {
            turn = -1;
            sine = true;
            sine_ms = g_now;
        } else Serial.println("once: basla");
    } else if (s.startsWith("hedef ")) {
        int cm = s.substring(6).toInt();
        if (knob_mode) return;             /* the hand bridge sends many of these a second: no text */
        if (cm < 15 || cm > 80) Serial.println("hedef 15..80 cm");
        else {
            sine = false;
            m3_ctrl_set_hold_target(&c, (float)cm * 10.0f);
            Serial.printf("HEDEF %d cm\n", cm);
        }
    } else if (s.startsWith("denge ")) {
        const float us = s.substring(6).toFloat();
        if (us < 1060.0f || us > 1100.0f || go != GO_OFF) Serial.println("denge 1060..1100 us, ucus yokken");
        else {
            hover_set = from_us(us);
            c.cfg.hover_rpm = hover_set;
            Serial.printf("DENGE %.2f us\n", us);
        }
    } else if (s.startsWith("kp ") || s.startsWith("ki ") || s.startsWith("kd ") || s.startsWith("kf ")) {
        const float k = s.substring(3).toFloat();
        if (k < 0.0f || k > 2.0f || (k == 0.0f && s[3] != '0')) Serial.println("kp, ki, kd, kf: 0..2");
        else {
            (s[1] == 'p' ? gains.kp : s[1] == 'i' ? gains.ki : s[1] == 'd' ? gains.kd : c.ff.cfg.kff) = k;
            stiffness(stiff);
            Serial.printf("KP %.3f KI %.3f KD %.3f KF %.3f\n", c.ff.cfg.kp, c.ff.cfg.ki, c.ff.cfg.kd, c.ff.cfg.kff);
        }
    }
    else if (s.startsWith("sertlik ")) {
        int k = s.substring(8).toInt();
        if (k < 30 || k > 150) Serial.println("sertlik 30..150 (yuzde)");
        else {
            turn = -1;
            stiffness(k);
            Serial.printf("SERTLIK %d\n", k);
        }
    }
    /* anything else is most likely a piece of a height frame */
}

static void usb_rx(ct_fan_cmd_t *cmd, uint32_t *seq)
{
    static char line[24];
    static uint8_t n;
    ct_frame_t f;
    while (Serial.available()) {
        uint8_t b = (uint8_t)Serial.read();
        for (bool got = ct_decoder_feed(&dec_m2, b, &f); got; got = ct_decoder_poll(&dec_m2, &f)) {
            ct_height_t h;
            if (f.type != CT_HEIGHT || !ct_unpack_height(f.payload, f.len, &h)) continue;
            if (ct_seq_accept(&height_seq, f.session, f.seq) == CT_SEQ_OLD) continue;
            n_height++;
            const bool seen = (h.flags & (CT_HFLAG_RAW_VALID | CT_HFLAG_FILT_VALID)) != 0;
            if ((h.flags & CT_HFLAG_RAW_VALID) && !(h.flags & CT_HFLAG_BRIDGED)) n_valid++;
            hidden = !seen;
            if (seen) seen_ms = g_now;
            /* until the ball has lifted, a ball that is not seen lies at the bottom */
            if (!seen && go != GO_FLY && c.fsm.state != ST_RUN) {
                h.raw_mm = h.filt_mm = 0;
                h.vel_mm_s = 0;
                h.flags = CT_HFLAG_RAW_VALID | CT_HFLAG_FILT_VALID;
            }
            if (m3_ctrl_on_height(&c, f.session, &h, g_now, cmd, seq)) send_cmd(*cmd, *seq);
        }
        if (b == '\n' || b == '\r') {
            line[n] = 0;
            if (n) command(String(line));
            n = 0;
        } else if (b >= 32 && b < 127 && n < sizeof line - 1) line[n++] = (char)b;
        else n = 0;
    }
}

static void button()
{
    static uint8_t count;
    static bool down;
    bool now_down = digitalRead(PIN_BOOT) == LOW;
    count = now_down == down ? 0 : (uint8_t)(count + 1);
    if (count < 30) return;
    count = 0;
    down = now_down;
    if (!down) return;
    if (go == GO_OFF) flight_start();
    else flight_stop("DURDU (dugme)");
}

static void control_task(void *)
{
    TickType_t wake = xTaskGetTickCount();
    uint32_t next_print = 0;
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(1));
        g_now = millis();
        ct_fan_cmd_t cmd;
        uint32_t seq;
        m1_rx();
        usb_rx(&cmd, &seq);
        button();
        knob_run();
        flight_run();
        if (m3_ctrl_on_tick(&c, g_now, &cmd, &seq)) send_cmd(cmd, seq);
        if (g_now - rate_ms >= 1000) {
            rate_ms = g_now;
            rate_h = n_height - rate_h0;
            rate_v = n_valid - rate_v0;
            rate_h0 = n_height;
            rate_v0 = n_valid;
        }
        if ((int32_t)(g_now - next_print) >= 0) {
            next_print = g_now + (go >= GO_START ? 100 : 3000);
            if (turn >= 0 && go == GO_FLY) turn_run();
            if (go >= GO_START)
                Serial.printf("%.1f,%d,%d,%.2f,%.2f,%.2f\n", (float)g_now * 0.001f, (int)c.target_mm, (int)c.h_used_mm,
                              to_us(c.n_wanted), to_us((float)rx_rpm), to_us(c.cfg.hover_rpm + c.ff.integ));
            else if (go == GO_OFF) status();
        }
    }
}

void setup()
{
    Serial.setRxBufferSize(1024);
    Serial.setTxBufferSize(2048);
    Serial.begin(115200);
    Serial2.begin(115200, SERIAL_8N1, M1_RX, M1_TX);
    pinMode(PIN_BOOT, INPUT_PULLUP);
    ct_decoder_init(&dec_m1);
    ct_decoder_init(&dec_m2);

    m3_ctrl_cfg_t cfg;
    m3_ctrl_default_cfg(&cfg);
    cfg.fast_fan = true;
    cfg.hover_rpm = hover_set;         /* 1082.8 us: from the flights of 29 December, with M1 averaging the steps of the ESC */
    cfg.launch_rpm = hover_set - LAUNCH_UNDER;
    cfg.launch_ramp_rpm_s = LAUNCH_RAMP;
    cfg.target_rate_mm_s = 100.0f;
    cfg.pid.n_min = 1200.0f;           /* 1060 us: the motor keeps turning in flight (it starts at 1050) */
    cfg.pid.n_max = 2200.0f;           /* 1110 us */
    m3_ctrl_init(&c, &cfg, esp_random() | 1u, millis());
    m3_ff_default(&gains);
    gains.kp = 0.85f;                  /* flown on 30 December: overshoot 3..7 cm instead of 7..11 cm */
    c.ff.cfg.kff = 0.30f;
    stiffness(100);
    m3_ctrl_set_hold_target(&c, 500.0f);
    Serial.println("\nM3 FIRCASIZ MOTOR, SURUM 14. Komutlar: basla, dur, mod el, mod dugme, hedef 40, sinus, denge 1082.8, kp 0.85, ki 0.3, kd 0.5, kf 0.3, sertlik 100, titresim 0 / 1, kiyas, durum. BOOT dugmesi: basla / dur");
    xTaskCreatePinnedToCore(control_task, "control", 12288, nullptr, configMAX_PRIORITIES - 2, nullptr, 1);
}

void loop() { delay(1000); }
