/*
 * M3 on the rig with the brushless motor (env:esp32_rig). M2's camera height in, throttle for M1 (esp32_esc) out.
 * Stands alone: no Wi-Fi, M4, M5 or game board. The operator texts are Turkish.
 *   USB serial : heights from M2 (binary frames). The same port also takes the text commands and prints the log.
 *   Serial2    : M1. M3 GPIO17 -> M1 GPIO16, M3 GPIO16 <- M1 GPIO17, GND - GND.
 *   BOOT button: start / stop.
 * Commands: basla, dur, hedef 40, sinus (35..65 cm, 15 s), sinus 3 15 50 (3 s, 15 cm around 50 cm), sinir 30 50 (the fastest sine), denge 1082.8 (us), kp 1, ki 0.3, kd 0.5, kf 0.6, sertlik 100, durum,
 *           hizli 0 / 1 (the ball goes to a new height with up to 40 cm/s, only with the cap; 0: with 10 cm/s, as before),
 *           titresim 0 / 1 (M1 moves the pulse between two ESC steps), kapak 0 / 1 / oto,
 *           mod el / mod dugme (who sets the target: "hedef" from the hand bridge, or the knob),
 *           olc [cm] (holds the ball there, 80 if not given, and measures for 2 minutes), kiyas (three stiffnesses in turn)
 * Cap: with the perforated cap on the tube the ball lifts at a much higher throttle. "oto" (the default) takes the
 * settings for the cap when the ball lifts above CAP_FROM, and the ones for the open tube below it.
 *   Knob       : 10k potentiometer, ends to 3V3 and GND, wiper to GPIO34.
 * Throttle in the contract's rpm field: ESC pulse = 1000 us + value / 20.
 */
#include <Arduino.h>
#include <esp_random.h>
#include <string.h>

extern "C" {
#include "m3_contract.h"
#include "m3_ctrl.h"
#include "m3_move.h"
#include "m3_sine.h"
}

static const int M1_RX = 16, M1_TX = 17, PIN_BOOT = 0, PIN_KNOB = 34;
static const float START_MAX_MM = 150.0f;  /* the ball must lie on the grille at the start */
static const float TOP_MM = 900.0f;        /* above this for TOP_MS: stop */
static const uint32_t TOP_MS = 2500;
static float to_us(float n) { return 1000.0f + n * 0.05f; }
static float from_us(float us) { return (us - 1000.0f) * 20.0f; }
static const float LAUNCH_UNDER = 70.0f, LAUNCH_RAMP = 20.0f, LIFT_OVER = 10.0f; /* 3.5 us, 1 us/s, 0.5 us */
static const float HOVER_BAND = 60.0f;     /* 3 us */
static const float CAP_FROM = 1800.0f;     /* 1090 us: an open tube lifted the ball at 1084.0 to 1085.2 us in all flights */
static const float FAST_FROM = 1760.0f, FAST_RAMP = 60.0f; /* above 1088 us the launch rises by 3 us/s */
static const float CAP_SURE = 1900.0f;     /* 1095 us for CAP_SURE_MS soon after the lift: there is a cap, whatever the launch said */
static const uint32_t CAP_SURE_MS = 2000, CAP_LOOK_MS = 20000; /* later the hover throttle of an open tube may have drifted */
static const float CAP_LIFT_OVER = 50.0f;  /* 2.5 us */
static const float GAS_MAX_OPEN = 2200.0f, GAS_MAX_CAP = 3200.0f;  /* 1110 us, 1160 us */
static float hover_set = 1656.0f;          /* what "denge" set: the launch starts below it */

static m3_ctrl_t c;
static ct_decoder_t dec_m1, dec_m2;
static ct_seq_track_t height_seq;
static uint32_t g_now;                     /* one clock reading per loop: printing takes time */
static uint32_t n_state, n_height, n_valid, rx_rpm;
static uint32_t n_m1_bad;                  /* starts of M1 frames with a wrong type or length: noise on the wire */
static uint32_t rate_s, rate_s0;           /* fan_state messages from M1 per second: 100 */
static uint32_t rate_ms, rate_h0, rate_v0, rate_h, rate_v;
static uint16_t rpm_hist[7];
static uint8_t rpm_n;

enum { GO_OFF, GO_RESET, GO_CONFIG, GO_START, GO_FLY };
static int go;
static uint32_t go_ms, top_since, high_since;
static uint32_t seen_ms;
static float seen_mm;                      /* the last height at which the camera really saw the ball */
static bool hidden;                        /* the camera sends pictures, but no ball: it lies in the black collar */
static bool sine;
static uint32_t sine_ms;

/* fast sine: "sinus SURE GENLIK ORTA" flies one speed, "sinir GENLIK ORTA" gets faster step by step until the ball can no
 * longer follow, then flies the last good speed. Ball settings [0] open tube, [1] with the cap (measured on 30 December). */
static const float TARGET_RATE = 100.0f, FAST_RATE = 5000.0f;     /* mm/s */
static const float BALL_S[2] = {0.55f, 0.34f}, BALL_UNITS[2] = {20.0f / 70.0f, 20.0f / 27.8f};
static const float GAS_MIN = 1200.0f, GAS_MIN_FAST = 1120.0f;      /* 1060 us, 1056 us: the motor stops near 1050 */
static const float LOW_MM = 150.0f, HIGH_MM = 850.0f;
static const int LEARN_TURNS = 8, STEP_LEARN = 6, STEP_TURNS = 6;  /* turns to learn, and turns that are measured */
static const float STEP = 0.93f;                                   /* every step is 7 percent faster */
static m3_sine_t fast, fast_good;         /* fast_good: with what was learned at the last good speed */
static float fast_t;                       /* period in s, 0 = no fast sine */
static bool fast_go;                       /* false: the ball is still on its way to the middle */
static bool limit_on;                      /* "sinir": still looking for the limit */
static int limit_step, limit_slower;
static float limit_good;                   /* the last period that the ball followed, 0 = none yet */
static uint32_t fast_ms, fast_us, fast_n, fast_cut;
static bool fast_lost;                     /* the ball was far away from the target: too fast */
static float fast_sum, fast_max, gas_lo, gas_hi;

static void fast_clear()
{
    fast_n = fast_cut = 0;
    fast_lost = false;
    fast_sum = fast_max = 0.0f;
    gas_lo = 1e9f;
    gas_hi = 0.0f;
}

/* fast move: with the cap, "hedef" and the knob move the ball with m3_move instead of the slow ramp */
static const uint32_t MOVE_AFTER_MS = 6000;                       /* after the lift the slow ramp brings the ball to its height */
static bool move_wanted = true, move_on;                           /* "hizli 0 / 1"; running now */
static m3_move_t move;
static float move_goal;
static uint32_t move_us;

static void fast_off()
{
    fast_t = 0.0f;
    fast_go = limit_on = false;
    c.pid.cfg.n_min = GAS_MIN;
    if (move_on) return;                   /* it uses them too: "hedef" comes in the middle of a move */
    c.ff.ahead = 0;
    c.cfg.target_rate_mm_s = TARGET_RATE;
}

static void move_off()
{
    if (!move_on) return;
    move_on = false;
    c.ff.ahead = 0;
    c.cfg.target_rate_mm_s = TARGET_RATE;
}

/* the height that "hedef" or the knob asks for */
static void set_goal(float mm)
{
    move_goal = mm;
    if (!move_on) m3_ctrl_set_hold_target(&c, mm);
}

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

static m3_ff_cfg_t gains[2];               /* 100 percent: [0] open tube, [1] with the cap */
static bool cap;                           /* the settings in use */
static int cap_mode = -1;                  /* 0, 1, or -1: the lift-off throttle decides */

static void stiffness(int percent)
{
    stiff = percent;
    const float g = (float)percent * 0.01f;
    c.ff.cfg = gains[cap];
    c.ff.cfg.kp *= g;
    c.ff.cfg.kd *= g;
    c.ff.cfg.ki *= g * g;
}

static void use_cap(bool on)
{
    cap = on;
    c.pid.cfg.n_max = on ? GAS_MAX_CAP : GAS_MAX_OPEN;
    stiffness(stiff);
}

/* the throttle that lifted the ball is the best guess of the throttle that carries it */
static float hover_guess(float lift)
{
    const float n = lift - (cap ? CAP_LIFT_OVER : LIFT_OVER);
    const float lo = cap ? hover_set : hover_set - HOVER_BAND, hi = cap ? GAS_MAX_CAP : hover_set + HOVER_BAND;
    return n < lo ? lo : n > hi ? hi : n;
}

/* kiyas: three settings in turn at the same height and in the same air, 40 s each; the first 5 s are not counted */
static const uint32_t TURN_MS = 40000, TURN_SKIP_MS = 5000;
static const int SETS[3] = {100, 70, 140};
static int turn = -1;                      /* -1: no comparison running */
static uint32_t turn_ms, turn_n[3];
static float turn_sum[3], turn_max[3];

static void turn_begin(int k)
{
    turn = k;
    turn_ms = g_now;
    stiffness(SETS[k]);
    Serial.printf("KIYAS: sertlik %d\n", SETS[k]);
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
    Serial.printf("KIYAS SONUC: sertlik %d: ort %.2f cm, en cok %.1f cm (%u s)\n", SETS[turn],
                  turn_sum[turn] * 0.1f / turn_n[turn], turn_max[turn] * 0.1f, (unsigned)(turn_n[turn] / 10));
    turn_begin((turn + 1) % 3);
}

/* olc: one measurement at one height */
static const uint32_t MEAS_WAIT_MS = 12000, MEAS_MS = 120000;
static int meas_cm;                        /* 0: no measurement running */
static uint32_t meas_ms, meas_n;
static float meas_sum, meas_max, meas_gas;
static uint16_t meas_hist[400];            /* 0.5 mm each */

static void meas_run()
{
    const uint32_t in = g_now - meas_ms;
    if (in < MEAS_WAIT_MS) return;
    const float e = fabsf(c.h_used_mm - c.target_mm);
    const int k = (int)(e * 2.0f);
    meas_hist[k < 399 ? k : 399]++;
    meas_sum += e;
    meas_gas += (float)rx_rpm;
    meas_n++;
    if (e > meas_max) meas_max = e;
    if (in < MEAS_WAIT_MS + MEAS_MS) return;
    int p = 0;
    for (uint32_t n = meas_hist[0]; n * 100 < meas_n * 95 && p < 399; n += meas_hist[++p]) {}
    /* scripts/rig/start_rig.sh shows the lines with SONUC */
    Serial.printf("KIYAS SONUC: olcum %d cm, %s, sertlik %d: ort %.2f cm, zamanin %%95'inde %.1f cm icinde, en cok %.1f cm, gaz %.2f us (%u s)\n",
                  meas_cm, cap ? "KAPAKLI" : "KAPAKSIZ", stiff, meas_sum * 0.1f / meas_n, (p + 1) * 0.05f, meas_max * 0.1f,
                  to_us(meas_gas / meas_n), (unsigned)(meas_n / 10));
    meas_cm = 0;
}

static void tests_off()
{
    fast_off();
    if (meas_cm) Serial.println("OLCUM IPTAL: ayar ya da hedef degisti");
    if (turn >= 0) stiffness(100);
    turn = -1;
    meas_cm = 0;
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
    static uint32_t n_bytes, bytes0, seq0;   /* since the last good frame */
    ct_frame_t f;
    while (Serial2.available()) {
        n_bytes++;
        for (bool got = ct_decoder_feed(&dec_m1, (uint8_t)Serial2.read(), &f) || m1_next(&f); got; got = m1_next(&f)) {
            ct_fan_state_t s;
            if (f.type != CT_FAN_STATE || !ct_unpack_fan_state(f.payload, f.len, &s)) continue;
            s.bottom_rpm = speed_filter(s.bottom_rpm);
            rx_rpm = s.bottom_rpm;
            n_state++;
            const uint32_t quiet = g_now - c.fs_rx_ms;
            if (c.have_fs && quiet > M3_FAN_STATE_TIMEOUT_MS && quiet < 5000)
                Serial.printf("HAT UYARISI: M1 %u ms sustu, bu arada M1 %d mesaj gondermis, M3'e %u bayt gelmis\n", (unsigned)quiet,
                              (int)(f.seq - seq0) - 1, (unsigned)(n_bytes - bytes0));
            bytes0 = n_bytes;
            seq0 = f.seq;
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
    tests_off();
    /* not h_used_mm: it is 0 when the camera misses the ball in this very picture, and the next picture looks like a lift */
    c.h_rest_mm = seen_mm;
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
    tests_off();
    Serial.println(why);
}

static void fast_begin(float period, float amp, float mid, bool limit)
{
    fast_off();
    m3_ctrl_set_hold_target(&c, mid);
    m3_sine_start(&fast, mid, amp, period, BALL_S[cap], BALL_UNITS[cap]);
    fast_t = period;
    limit_on = limit;
    limit_step = limit_slower = 0;
    limit_good = 0.0f;
    fast_ms = g_now;
    fast_clear();
}

static float top_speed() { return fast.amp * fast.w * 0.1f; }     /* cm/s */

/* "sinir", at the end of the measured turns of one speed */
static void limit_next(float mean)
{
    const float cut = fast_lost ? 100.0f : 100.0f * (float)fast_cut / (float)fast_n;
    const bool ok = !fast_lost && mean < 0.06f * fast.amp && fast_max < 0.25f * fast.amp;   /* the ball decides, not the throttle */
    Serial.printf("SINIR SONUC: tur %.2f s, tepe hiz %.0f cm/s: ort %.2f cm, en cok %.1f cm, gaz %.0f-%.0f us, sinirda %%%.0f -> %s\n",
                  fast_t, top_speed(), mean * 0.1f, fast_max * 0.1f, to_us(gas_lo), to_us(gas_hi), cut, ok ? "TAMAM, hizlaniyor" : limit_good <= 0.0f && limit_slower < 6 ? "YETISEMEDI, yavaslayip bastan" : "YETISEMEDI");
    if (!ok && limit_good <= 0.0f && ++limit_slower <= 6) {        /* the first speed was too fast already */
        fast_t *= 1.25f;
        m3_sine_start(&fast, fast.mid, fast.amp, fast_t, fast.ball_s, fast.ball_u);
        return;
    }
    if (!ok && limit_good <= 0.0f) {
        Serial.println("SINIR SONUC: yavas hizda bile yetisemedi, ortada duruyor");
        const float mid = fast.mid;
        fast_off();
        m3_ctrl_set_hold_target(&c, mid);
        return;
    }
    limit_step++;
    if (ok) {
        limit_good = fast_t;
        fast_good = fast;
    }
    if (ok && fast_t * STEP >= 0.8f) {
        fast_t *= STEP;
        m3_sine_period(&fast, fast_t);
        return;
    }
    limit_on = false;
    fast_t = limit_good;
    const float th = fast.th;
    fast = fast_good;
    fast.th = th;
    fast.turns = 0;
    Serial.printf("SINIR SONUC: EN HIZLI TUR %.2f s, %.0f-%.0f cm, tepe hiz %.0f cm/s. Bu hizda devam ediyor\n", fast_t,
                      (fast.mid - fast.amp) * 0.1f, (fast.mid + fast.amp) * 0.1f, top_speed());
}

static void fast_run()
{
    if (!fast_go) {
        if (fabsf(c.target_mm - fast.mid) > 1.0f || g_now - fast_ms < 1500) return;
        fast_go = true;
        c.cfg.target_rate_mm_s = FAST_RATE;
        c.pid.cfg.n_min = GAS_MIN_FAST;
        fast_us = micros();
    }
    const uint32_t us = micros();
    const float dt = (float)(us - fast_us) * 1e-6f, e = c.target_mm - c.h_used_mm;
    fast_us = us;
    const bool turn = m3_sine_step(&fast, dt, e, c.ff.cfg.kp, c.ff.cfg.ki, c.ff.cfg.kd) != 0;
    c.ff.ahead = 1;
    c.ff.ahead_ff = fast.ff;
    c.ff.ahead_vel = fast.ref_vel;
    m3_ctrl_set_hold_target(&c, fast.ref);

    const int learn = limit_on && limit_step ? STEP_LEARN : LEARN_TURNS, count = limit_on ? STEP_TURNS : 10;
    /* far too fast: do not wait for the end of the measurement */
    if (limit_on && fast.turns >= (limit_step ? 3 : 5) && fabsf(e) > 0.45f * fast.amp) fast_lost = true;
    if (fast.turns >= learn) {
        fast_sum += fabsf(e);
        fast_n++;
        if (fabsf(e) > fast_max) fast_max = fabsf(e);
        if (c.n_wanted < gas_lo) gas_lo = c.n_wanted;
        if (c.n_wanted > gas_hi) gas_hi = c.n_wanted;
        if (c.n_wanted <= GAS_MIN_FAST + 0.5f || c.n_wanted >= c.pid.cfg.n_max - 0.5f) fast_cut++;
    }
    if (!turn || (fast.turns < learn + count && !fast_lost)) return;
    if (!fast_n) fast_n = 1, fast_sum = fast_max = fast.amp;       /* stopped before the measurement began */
    const float mean = fast_sum / (float)fast_n;
    if (limit_on) limit_next(mean);
    else {
        Serial.printf("SINUS SONUC: tur %.2f s, %.0f-%.0f cm, tepe hiz %.0f cm/s: ort %.2f cm, en cok %.1f cm, gaz %.0f-%.0f us (%d tur)\n", fast_t,
                      (fast.mid - fast.amp) * 0.1f, (fast.mid + fast.amp) * 0.1f, top_speed(), mean * 0.1f, fast_max * 0.1f,
                      to_us(gas_lo), to_us(gas_hi), count);
        fast.turns = learn;
    }
    fast_clear();
}

/* a test or a sine sets the target itself */
static void move_run()
{
    if (!move_wanted || !cap || go != GO_FLY || g_now - go_ms < MOVE_AFTER_MS || sine || fast_t > 0.0f || turn >= 0 || meas_cm) {
        move_off();
        return;
    }
    const uint32_t us = micros();
    if (!move_on) {
        m3_move_cfg_t k;
        m3_move_default(&k);
        k.ball_s = BALL_S[1];
        k.ball_u = BALL_UNITS[1];
        move_goal = c.tbuf.out.target_mm;
        m3_move_start(&move, &k, c.target_mm, c.ff.ref_vel);
        c.cfg.target_rate_mm_s = FAST_RATE;
        move_on = true;
    } else m3_move_step(&move, move_goal, (float)(us - move_us) * 1e-6f);
    move_us = us;
    c.ff.ahead = 1;
    c.ff.ahead_ff = move.ff;
    c.ff.ahead_vel = move.ref_vel;
    m3_ctrl_set_hold_target(&c, move.ref);
}

/* reset -> fan_config -> start, as an operator would do it */
static void flight_run()
{
    if (go != GO_FLY) move_off();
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
        c.cfg.launch_rpm = hover_set - LAUNCH_UNDER;
        c.cfg.launch_fast_from = cap_mode == 0 ? 0.0f : FAST_FROM;
        rx_rpm = 0; /* what M1 reported before this flight does not count */
        m3_result_t r = m3_ctrl_event(&c, EV_START, g_now);
        go = r == RES_OK ? GO_START : GO_OFF;
        go_ms = g_now;
        if (r == RES_OK) Serial.printf("KALKIS: fan hizlaniyor, top %.1f cm'de duruyor. s,hedef_mm,top_mm,istenen_us,uygulanan_us,denge_us\n", c.h_rest_mm * 0.1f);
        else Serial.printf("BASLAMADI: %s. M1: %s\n", reason_text(r), m1_text());
    } else if (go == GO_START && c.fsm.state == ST_LAUNCH) {
        /* everything is ready before the ball lifts: the first control step already uses it */
        use_cap(cap_mode < 0 ? (float)rx_rpm > CAP_FROM : cap_mode == 1);
        c.cfg.hover_rpm = hover_guess((float)rx_rpm);
        if (cap_mode != 0) c.pid.cfg.n_max = GAS_MAX_CAP; /* the push may rise until the ball lifts */
    } else if (go == GO_START && c.fsm.state == ST_RUN) {
        use_cap(cap);
        Serial.printf("TOP KALKTI, gaz %.2f us, denge %.2f us alindi, %s ayari%s\n", to_us((float)rx_rpm), to_us(c.cfg.hover_rpm),
                      cap ? "KAPAKLI" : "KAPAKSIZ", cap_mode < 0 ? "" : " (elle secildi)");
        go = GO_FLY;
        go_ms = g_now;
        top_since = high_since = g_now;
    }
    if (go < GO_START) return;
    if (c.fsm.state == ST_FAULT) {
        Serial.printf("UCUS DURDU: %s. M1: %s\n", cause_text(c.fsm.cause), m1_text());
        go = GO_OFF;
        sine = false;
        tests_off();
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
    if (go == GO_FLY && cap_mode < 0 && !cap && g_now - go_ms < CAP_LOOK_MS) {
        if ((float)rx_rpm < CAP_SURE) high_since = g_now;
        else if (g_now - high_since > CAP_SURE_MS) {
            use_cap(true);
            Serial.println("KAPAK ANLASILDI: KAPAKLI ayara gecildi");
        }
    }
    move_run();
    if (go == GO_FLY && fast_t > 0.0f) fast_run();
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
    set_goal(mm);
}

/* ---- text commands ---- */
static void status()
{
    Serial.printf("KAMERA: saniyede %u yukseklik, %u tanesinde top var, top %.1f cm, bozuk %u | M1: %s | M3: %s | denge %.2f us | kapak %s | M1 saniyede %u mesaj, bozuk %u | mod %s, dugme %.0f cm\n",
                  (unsigned)rate_h, (unsigned)rate_v, c.h_used_mm * 0.1f, (unsigned)dec_m2.crc_errors, m1_text(),
                  m3_state_name(c.fsm.state), to_us(c.cfg.hover_rpm),
                  cap_mode < 0 ? "oto" : cap_mode ? "1" : "0", (unsigned)rate_s, (unsigned)(dec_m1.crc_errors + n_m1_bad),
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
        tests_off();
        sine = false;
        knob_mode = s == "mod dugme";
        Serial.printf("MOD %s\n", knob_mode ? "DUGME" : "EL");
    } else if (knob_mode && (s == "kiyas" || s.startsWith("sinus") || s.startsWith("sinir") || s == "olc" || s.startsWith("olc "))) Serial.println("once: mod el");
    else if (s == "titresim 0" || s == "titresim 1") {
        tests_off();
        c.no_dither = s == "titresim 0";
        Serial.printf("TITRESIM %d\n", !c.no_dither);
    } else if (s == "kiyas" || s == "olc" || s.startsWith("olc ")) {
        const int cm = s.startsWith("olc ") ? (int)s.substring(4).toInt() : 80;
        if (go != GO_FLY) Serial.println("once: basla");
        else if (cm < 15 || cm > 80) Serial.println("olc 15..80 cm");
        else {
            tests_off();
            move_off();
            sine = false;
            m3_ctrl_set_hold_target(&c, (float)cm * 10.0f);
            if (s == "kiyas") {
                for (int i = 0; i < 3; i++) turn_n[i] = 0, turn_sum[i] = turn_max[i] = 0.0f;
                turn_begin(0);
            } else {
                memset(meas_hist, 0, sizeof meas_hist);
                meas_n = 0;
                meas_sum = meas_max = meas_gas = 0.0f;
                meas_ms = g_now;
                meas_cm = cm;
                Serial.printf("OLCUM BASLADI: %d cm, 2 dakika 12 saniye surer\n", cm);
            }
        }
    } else if (s == "kapak 0" || s == "kapak 1" || s == "kapak oto") {
        if (go != GO_OFF) Serial.println("kapak: ucus yokken");
        else {
            cap_mode = s == "kapak oto" ? -1 : s == "kapak 1";
            if (cap_mode >= 0) use_cap(cap_mode == 1);
            Serial.printf("KAPAK %s\n", cap_mode < 0 ? "oto" : cap_mode ? "1" : "0");
        }
    }
    else if (s == "sinus") {
        if (go == GO_FLY) {
            tests_off();
            move_off();
            sine = true;
            sine_ms = g_now;
        } else Serial.println("once: basla");
    } else if (s.startsWith("sinus ") || s.startsWith("sinir ")) {
        const bool limit = s.startsWith("sinir ");
        float v[3] = {0.0f, limit ? 50.0f : 15.0f, 50.0f};
        const int n = sscanf(s.c_str() + 6, "%f %f %f", &v[0], &v[1], &v[2]);
        const float amp = 10.0f * v[limit ? 0 : 1], mid = 10.0f * v[limit ? 1 : 2];
        const float down = c.cfg.hover_rpm + c.ff.integ - GAS_MIN_FAST;                  /* what the fall can use */
        if (go != GO_FLY) Serial.println("once: basla");
        else if (n < 1 || !(amp >= 20.0f) || mid - amp < LOW_MM || mid + amp > HIGH_MM)
            Serial.println("sinus SURE GENLIK ORTA (sinus 3 15 50) ya da sinir GENLIK ORTA (sinir 30 50): top 15..85 cm icinde kalmali");
        else {
            float t = v[0];
            if (limit) for (t = 12.0f; t > 1.0f && m3_sine_need(amp, t * STEP, BALL_S[cap], BALL_UNITS[cap]) < 0.6f * down;) t *= STEP;
            if (!(t >= 0.8f && t <= 30.0f) || (!limit && m3_sine_need(amp, t, BALL_S[cap], BALL_UNITS[cap]) > 1.3f * down))
                Serial.println("bu hiz fizigin disinda: top o kadar hizli dusemez. Sureyi uzatin");
            else {
                tests_off();
                move_off();
                sine = false;
                fast_begin(t, amp, mid, limit);
                Serial.printf("%s: %.0f-%.0f cm, tur %.2f s ile basliyor\n", limit ? "SINIR ARANIYOR" : "SINUS", (mid - amp) * 0.1f, (mid + amp) * 0.1f, t);
            }
        }
    } else if (s.startsWith("hedef ")) {
        int cm = s.substring(6).toInt();
        if (knob_mode) return;             /* the hand bridge sends many of these a second: no text */
        if (cm < 15 || cm > 80) Serial.println("hedef 15..80 cm");
        else {
            sine = false;
            if (meas_cm != cm || fast_t > 0.0f) tests_off();
            set_goal((float)cm * 10.0f);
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
        if (k < 0.0f || k > 5.0f || (k == 0.0f && s[3] != '0')) Serial.println("kp, ki, kd, kf: 0..5");
        else {
            tests_off();
            m3_ff_cfg_t &g = gains[cap];
            (s[1] == 'p' ? g.kp : s[1] == 'i' ? g.ki : s[1] == 'd' ? g.kd : g.kff) = k;
            stiffness(stiff);
            Serial.printf("%s KP %.3f KI %.3f KD %.3f KF %.3f\n", cap ? "KAPAKLI" : "KAPAKSIZ", c.ff.cfg.kp, c.ff.cfg.ki, c.ff.cfg.kd, c.ff.cfg.kff);
        }
    }
    else if (s == "hizli 0" || s == "hizli 1") {
        if (go != GO_OFF) Serial.println("hizli: ucus yokken");
        else {
            move_wanted = s == "hizli 1";
            Serial.printf("HIZLI %d\n", move_wanted);
        }
    }
    else if (s.startsWith("sertlik ")) {
        int k = s.substring(8).toInt();
        if (k < 30 || k > 150) Serial.println("sertlik 30..150 (yuzde)");
        else {
            tests_off();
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
            if (seen) {
                seen_ms = g_now;
                seen_mm = (h.flags & CT_HFLAG_RAW_VALID) ? h.raw_mm : h.filt_mm;
            }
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
            rate_s = n_state - rate_s0;
            rate_s0 = n_state;
            rate_h0 = n_height;
            rate_v0 = n_valid;
        }
        if ((int32_t)(g_now - next_print) >= 0) {
            next_print = g_now + (go >= GO_START ? 100 : 3000);
            if (turn >= 0 && go == GO_FLY) turn_run();
            if (meas_cm && go == GO_FLY) meas_run();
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
    cfg.target_rate_mm_s = TARGET_RATE;
    cfg.pid.n_min = GAS_MIN;           /* 1060 us: the motor keeps turning in flight (it starts at 1050) */
    cfg.pid.n_max = GAS_MAX_OPEN;
    cfg.launch_fast_rpm_s = FAST_RAMP;
    m3_ctrl_init(&c, &cfg, esp_random() | 1u, millis());
    m3_ff_default(&gains[0]);
    gains[0].kp = 0.85f;               /* flown on 30 December: overshoot 3..7 cm instead of 7..11 cm */
    gains[0].kff = 0.30f;
    m3_ff_capped(&gains[1]);
    use_cap(false);
    m3_ctrl_set_hold_target(&c, 500.0f);
    Serial.println("\nM3 FIRCASIZ MOTOR, SURUM 23 HIZLI. Komutlar: basla, dur, mod el, mod dugme, hedef 40, olc 80, sinus, sinus 3 15 50, sinir 30 50, hizli 0 / 1, kapak 0 / 1 / oto, denge 1082.8, kp 0.85, ki 0.3, kd 0.5, kf 0.3, sertlik 100, titresim 0 / 1, kiyas, durum. BOOT dugmesi: basla / dur");
    xTaskCreatePinnedToCore(control_task, "control", 12288, nullptr, configMAX_PRIORITIES - 2, nullptr, 1);
}

void loop() { delay(1000); }
