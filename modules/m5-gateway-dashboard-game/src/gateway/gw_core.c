/* Gateway logic; see gw_core.h. */
#include "gw_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "uc_msg.h"
#include "uc_tables.h"

static const char *const MOD_NAMES[GW_MODULES] = {"m2", "m3", "m4"};

int gw_module_index(const char *name)
{
    for (int k = 0; k < GW_MODULES; k++)
        if (strcmp(MOD_NAMES[k], name) == 0) return k;
    return -1;
}

static double r3(double v) { return floor(v * 1000.0 + 0.5) / 1000.0; }

static void copy(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* canonical JSON text of a value into a small buffer ("null" if it does not fit) */
static void value_text(const uj_doc *d, int tok, char *out, size_t cap)
{
    if (tok < 0) {
        copy(out, cap, "null");
        return;
    }
    uj_w w;
    uj_w_init(&w, out, cap);
    uj_w_value(&w, d, tok);
    if (uj_w_finish(&w) < 0) copy(out, cap, "null");
}

/* a value from our small buffers: "" means JSON null */
static void w_small(uj_w *w, const char *v)
{
    if (!v[0]) uj_w_null(w);
    else uj_w_raw(w, v, strlen(v));
}

static void w_str_or_null(uj_w *w, const char *s)
{
    if (s[0]) uj_w_str(w, s);
    else uj_w_null(w);
}

void gw_config_defaults(gw_config *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    static const uint16_t ports[GW_MODULES] = {UC_PORT_M2_COMMAND, UC_PORT_M3_CONTROL, UC_PORT_M4_TRAJECTORY};
    for (int k = 0; k < GW_MODULES; k++) {
        cfg->dest[k].name = MOD_NAMES[k];
        /* "auto": the address the module's own messages come from (the control board gets its
         * address from the hotspot's DHCP, so nobody has to type it in); a fixed host overrides it */
        copy(cfg->dest[k].host, sizeof cfg->dest[k].host, "auto");
        cfg->dest[k].port = ports[k];
    }
    cfg->ack_timeout_ms = UC_TMO_COMMAND_UNCONFIRMED_MS;
    cfg->offline_ms = UC_TMO_MODULE_OFFLINE_MS;
    cfg->health_period_ms = 1000.0;
}

/* "parameters", "read_only" and "modes" never change: encoded once at start */
static void build_hello_static(gw_core *g)
{
    uj_w w;
    uj_w_init(&w, g->hello_static, sizeof g->hello_static);
    uj_w_obj(&w);
    uj_w_key(&w, "parameters");
    uj_w_arr(&w);
    for (int k = 0; k < uc_n_params; k++) {
        const uc_param *p = &uc_params[k];
        uj_w_obj(&w);
        uj_w_key(&w, "name"); uj_w_str(&w, p->name);
        uj_w_key(&w, "owner"); uj_w_str(&w, p->owner);
        uj_w_key(&w, "min"); uj_w_num(&w, p->min);
        uj_w_key(&w, "max"); uj_w_num(&w, p->max);
        uj_w_key(&w, "step"); uj_w_num(&w, p->step);
        uj_w_key(&w, "default"); uj_w_num(&w, p->def);
        uj_w_key(&w, "unit"); uj_w_str(&w, p->unit);
        uj_w_key(&w, "label"); uj_w_str(&w, p->label);
        uj_w_key(&w, "help");
        uj_w_obj(&w);
        uj_w_key(&w, "what"); uj_w_str(&w, p->help_what);
        uj_w_key(&w, "up"); uj_w_str(&w, p->help_up);
        uj_w_key(&w, "down"); uj_w_str(&w, p->help_down);
        uj_w_obj_end(&w);
        if (p->display_unit[0]) {
            uj_w_key(&w, "display");
            uj_w_obj(&w);
            uj_w_key(&w, "unit"); uj_w_str(&w, p->display_unit);
            uj_w_key(&w, "scale"); uj_w_num(&w, p->display_scale);
            uj_w_obj_end(&w);
        }
        uj_w_obj_end(&w);
    }
    uj_w_arr_end(&w);
    uj_w_key(&w, "read_only");
    uj_w_arr(&w);
    for (int k = 0; k < uc_n_rolimits; k++) {
        uj_w_obj(&w);
        uj_w_key(&w, "name"); uj_w_str(&w, uc_rolimits[k].name);
        uj_w_key(&w, "owner"); uj_w_str(&w, uc_rolimits[k].owner);
        uj_w_key(&w, "value"); uj_w_num(&w, uc_rolimits[k].value);
        uj_w_obj_end(&w);
    }
    uj_w_arr_end(&w);
    uj_w_key(&w, "modes");
    uj_w_arr(&w);
    const uc_enum *m = &uc_enums[UC_ENUM_DASHBOARD_MODE];
    for (int k = 0; k < m->n; k++) uj_w_str(&w, m->values[k]);
    uj_w_arr_end(&w);
    uj_w_obj_end(&w);
    int n = uj_w_finish(&w);
    /* keep the members only (without the outer braces) to splice into each hello */
    if (n >= 2) {
        memmove(g->hello_static, g->hello_static + 1, (size_t)n - 2);
        g->hello_static_len = (size_t)n - 2;
    }
}

void gw_core_init(gw_core *g, const gw_config *cfg, const gw_io *io, gw_log *log)
{
    memset(g, 0, sizeof *g);
    g->cfg = *cfg;
    g->io = *io;
    g->log = log;
    g->session = ev_random32();
    g->next_cid = 1;
    g->next_req = 1;
    g->last_health = -INFINITY;
    for (int k = 0; k < GW_MODULES; k++) g->modules[k].last_rx = -1;
    build_hello_static(g);
}

static double now_ms(gw_core *g) { return g->io.clock(g->io.ctx); }

static void finish_and_broadcast(gw_core *g, uj_w *w, int droppable)
{
    int n = uj_w_finish(w);
    if (n > 0) g->io.broadcast(g->io.ctx, g->out, (size_t)n, droppable);
}

static void finish_and_send(gw_core *g, uj_w *w, int cid)
{
    int n = uj_w_finish(w);
    if (n > 0) g->io.send_client(g->io.ctx, cid, g->out, (size_t)n);
}

static void log_note_obj(gw_core *g, const char *json, size_t n, double rx, const char *dir, const char *peer)
{
    if (g->log) gw_log_write(g->log, rx, dir, peer, json, n);
}

/* ---------------------------------------------------------------- rig side */

static void count_drop(gw_core *g, const char *problem)
{
    char reason[32];
    size_t k = 0;
    while (problem[k] && problem[k] != ':' && k + 1 < sizeof reason) {
        reason[k] = problem[k];
        k++;
    }
    reason[k] = '\0';
    if (!reason[0]) copy(reason, sizeof reason, "malformed");
    g->dropped++;
    for (int q = 0; q < g->ndrop; q++)
        if (strcmp(g->drop_reason[q], reason) == 0) {
            g->drop_count[q]++;
            return;
        }
    if (g->ndrop < 16) {
        copy(g->drop_reason[g->ndrop], sizeof g->drop_reason[0], reason);
        g->drop_count[g->ndrop++] = 1;
    }
}

void gw_on_datagram(gw_core *g, const char *data, size_t n, const char *from_host, uint16_t from_port)
{
    double rx = now_ms(g);
    g->received++;
    uj_tok toks[UC_MAX_TOKENS];
    uj_doc d;
    char reason[UC_PROBLEM_LEN];
    int ok = uc_decode(&d, data, n, toks, UC_MAX_TOKENS, reason, sizeof reason);
    if (ok) {
        uc_problem p[1];
        if (uc_validate(&d, 0, p, 1)) {
            ok = 0;
            copy(reason, sizeof reason, p[0].text);
        }
    }
    if (!ok) {
        count_drop(g, reason);
        if (g->log) {
            char note[400], from[96];
            uj_w w;
            snprintf(from, sizeof from, "%s:%u", from_host ? from_host : "", (unsigned)from_port);
            if (!from_host) from[0] = '\0';
            reason[120 < sizeof reason ? 120 : sizeof reason - 1] = '\0';
            uj_w_init(&w, note, sizeof note);
            uj_w_obj(&w);
            uj_w_key(&w, "type"); uj_w_str(&w, "dropped");
            uj_w_key(&w, "reason"); uj_w_str(&w, reason);
            uj_w_key(&w, "len"); uj_w_int(&w, (int64_t)n);
            uj_w_key(&w, "from"); uj_w_str(&w, from);
            uj_w_obj_end(&w);
            int nl = uj_w_finish(&w);
            if (nl > 0) log_note_obj(g, note, (size_t)nl, rx, "note", "gateway");
        }
        return;
    }
    if (from_host) {
        char src[8];
        if (uj_str(&d, uj_get(&d, 0, "src"), src, sizeof src) > 0) {
            int m = gw_module_index(src);
            if (m >= 0) copy(g->learned[m], sizeof g->learned[m], from_host);
        }
    }
    gw_on_message(g, &d, 0, rx);
}

static void on_ack(gw_core *g, const uj_doc *d, int root, const char *canon, size_t clen, double rx);

void gw_on_message(gw_core *g, const uj_doc *d, int root, double rx)
{
    char canon[GW_RAW];
    uj_w w;
    uj_w_init(&w, canon, sizeof canon);
    uj_w_value(&w, d, root);
    int clen = uj_w_finish(&w);
    if (clen < 0) { /* only if escapes made it longer than a datagram: keep the received text */
        size_t rl;
        const char *raw = uj_raw(d, root, &rl);
        if (rl >= sizeof canon) return;
        memcpy(canon, raw, rl);
        canon[rl] = '\0';
        clen = (int)rl;
    }
    char src[8] = "", type[24] = "";
    uj_str(d, uj_get(d, root, "src"), src, sizeof src);
    uj_str(d, uj_get(d, root, "type"), type, sizeof type);
    log_note_obj(g, canon, (size_t)clen, rx, "in", src);
    int m = gw_module_index(src);
    if (m >= 0) {
        gw_module *st = &g->modules[m];
        uint32_t session = (uint32_t)uj_i64(d, uj_get(d, root, "session"));
        if (st->have_session && st->session != session) st->restarts++;
        st->session = session;
        st->have_session = 1;
        st->last_rx = rx;
        st->msgs++;
    }
    if (strcmp(type, "ack") == 0) {
        on_ack(g, d, root, canon, (size_t)clen, rx);
        return;
    }
    if (strcmp(type, "marker") == 0 || strcmp(type, "health") == 0) {
        gw_broadcast_event(g, canon, (size_t)clen, rx);
        return;
    }
    /* newest value per (type, sender) */
    gw_slot *slot = NULL;
    for (int k = 0; k < GW_SLOTS; k++) {
        gw_slot *s = &g->slots[k];
        if (s->type[0] && strcmp(s->type, type) == 0 && strcmp(s->src, src) == 0) {
            slot = s;
            break;
        }
    }
    if (!slot)
        for (int k = 0; k < GW_SLOTS; k++)
            if (!g->slots[k].type[0]) {
                slot = &g->slots[k];
                copy(slot->type, sizeof slot->type, type);
                copy(slot->src, sizeof slot->src, src);
                break;
            }
    if (!slot) return;
    if (!slot->used) g->nslots_used++;
    slot->used = 1;
    slot->rx = rx;
    memcpy(slot->json, canon, (size_t)clen);
    slot->len = (size_t)clen;
}

void gw_broadcast_event(gw_core *g, const char *msg_json, size_t n, double rx)
{
    uj_w w;
    uj_w_init(&w, g->out, sizeof g->out);
    uj_w_obj(&w);
    uj_w_key(&w, "ws"); uj_w_str(&w, "event");
    uj_w_key(&w, "rx"); uj_w_num(&w, r3(rx));
    uj_w_key(&w, "msg"); uj_w_raw(&w, msg_json, n);
    uj_w_obj_end(&w);
    finish_and_broadcast(g, &w, 0);
}

/* ---------------------------------------------------------------- browser side */

static void health_msg(gw_core *g, uj_w *w, double now);

static void w_params(gw_core *g, uj_w *w)
{
    uj_w_obj(w);
    for (int k = 0; k < uc_n_params && k < 32; k++) {
        uj_w_key(w, uc_params[k].name);
        w_small(w, g->params[k]);
    }
    uj_w_obj_end(w);
}

int gw_connect(gw_core *g)
{
    if (g->nclients >= GW_MAX_CLIENTS) return 0;
    int cid = g->next_cid++;
    g->clients[g->nclients++] = cid;
    double now = now_ms(g);
    uj_w w;
    uj_w_init(&w, g->out, sizeof g->out);
    uj_w_obj(&w);
    uj_w_key(&w, "ws"); uj_w_str(&w, "hello");
    uj_w_key(&w, "simulation"); uj_w_bool(&w, g->cfg.simulation);
    uj_w_key(&w, "zone_demo"); uj_w_bool(&w, g->cfg.zone_demo);
    uj_w_key(&w, "client"); uj_w_int(&w, cid);
    uj_w_key(&w, "contract"); uj_w_str(&w, UC_VERSION_STR);
    uj_w_key(&w, "replay"); uj_w_bool(&w, g->cfg.replay);
    uj_w_key(&w, "controller");
    if (g->controller) uj_w_int(&w, g->controller);
    else uj_w_null(&w);
    uj_w_key(&w, "params");
    w_params(g, &w);
    /* splice the constant members ("parameters", "read_only", "modes"), encoded once at start */
    {
        if (!w.overflow && w.len + 1 + g->hello_static_len < w.cap) {
            w.buf[w.len++] = ',';
            memcpy(w.buf + w.len, g->hello_static, g->hello_static_len);
            w.len += g->hello_static_len;
        } else {
            w.overflow = 1;
        }
    }
    uj_w_key(&w, "rx"); uj_w_num(&w, r3(now));
    uj_w_obj_end(&w);
    finish_and_send(g, &w, cid);
    /* and the current health */
    uj_w_init(&w, g->out, sizeof g->out);
    health_msg(g, &w, now);
    finish_and_send(g, &w, cid);
    return cid;
}

static void set_controller(gw_core *g, int cid)
{
    g->controller = cid;
    double now = now_ms(g);
    char note[96];
    int n;
    if (cid) n = snprintf(note, sizeof note, "{\"type\":\"control\",\"controller\":%d}", cid);
    else n = snprintf(note, sizeof note, "{\"type\":\"control\",\"controller\":null}");
    log_note_obj(g, note, (size_t)n, now, "note", "gateway");
    uj_w w;
    uj_w_init(&w, g->out, sizeof g->out);
    uj_w_obj(&w);
    uj_w_key(&w, "ws"); uj_w_str(&w, "control");
    uj_w_key(&w, "controller");
    if (cid) uj_w_int(&w, cid);
    else uj_w_null(&w);
    uj_w_obj_end(&w);
    finish_and_broadcast(g, &w, 0);
}

void gw_disconnect(gw_core *g, int cid)
{
    for (int k = 0; k < g->nclients; k++)
        if (g->clients[k] == cid) {
            g->clients[k] = g->clients[--g->nclients];
            break;
        }
    if (g->controller == cid) set_controller(g, 0);
}

static void send_error(gw_core *g, int cid, const char *reason, int controller)
{
    uj_w w;
    uj_w_init(&w, g->out, sizeof g->out);
    uj_w_obj(&w);
    uj_w_key(&w, "ws"); uj_w_str(&w, "error");
    uj_w_key(&w, "reason"); uj_w_str(&w, reason);
    if (controller >= 0) {
        uj_w_key(&w, "controller");
        uj_w_int(&w, controller);
    }
    uj_w_obj_end(&w);
    finish_and_send(g, &w, cid);
}

/* {"ws":"cmd_state","client_req":req,"state":"refused","reason":reason, extra} to one client */
static void refuse(gw_core *g, int cid, const char *req, const char *reason, const char *param_json,
                   const char *modules_json)
{
    uj_w w;
    uj_w_init(&w, g->out, sizeof g->out);
    uj_w_obj(&w);
    uj_w_key(&w, "ws"); uj_w_str(&w, "cmd_state");
    uj_w_key(&w, "client_req"); uj_w_raw(&w, req, strlen(req));
    uj_w_key(&w, "state"); uj_w_str(&w, "refused");
    uj_w_key(&w, "reason"); uj_w_str(&w, reason);
    if (param_json) {
        uj_w_key(&w, "param");
        uj_w_raw(&w, param_json, strlen(param_json));
    }
    if (modules_json) {
        uj_w_key(&w, "modules");
        uj_w_raw(&w, modules_json, strlen(modules_json));
    }
    uj_w_obj_end(&w);
    finish_and_send(g, &w, cid);
}

static const char *destination(gw_core *g, int m, uint16_t *port)
{
    gw_dest *d = &g->cfg.dest[m];
    *port = d->port;
    if (strcmp(d->host, "auto") == 0) return g->learned[m][0] ? g->learned[m] : NULL;
    return d->host;
}

static void send_command(gw_core *g, int m, const char *msg, size_t n, double now)
{
    if (g->cfg.replay) { /* belt and braces: replay never reaches the rig */
        g->udp_blocked++;
        return;
    }
    uint16_t port;
    const char *host = destination(g, m, &port);
    if (!host) return;
    log_note_obj(g, msg, n, now, "out", MOD_NAMES[m]);
    g->io.send_udp(g->io.ctx, msg, n, host, port);
    g->udp_sent++;
}

static void on_client_cmd(gw_core *g, int cid, const uj_doc *d)
{
    char req[GW_SMALL];
    value_text(d, uj_get(d, 0, "client_req"), req, sizeof req);
    if (g->cfg.replay) {
        send_error(g, cid, "replay_mode", -1);
        refuse(g, cid, req, "replay_mode", NULL, NULL);
        return;
    }
    if (g->controller != cid) {
        send_error(g, cid, "not_controller", -1);
        refuse(g, cid, req, "not_controller", NULL, NULL);
        return;
    }
    int cmd_t = uj_get(d, 0, "cmd");
    char cmd[16] = "";
    if (uj_is_str(d, cmd_t) && uj_str(d, cmd_t, cmd, sizeof cmd) < 0) cmd[0] = '\0';

    int targets[GW_MAX_SUBS], ntargets = 0;
    const char *tmode[GW_MAX_SUBS] = {0, 0};
    char param[48] = "", value[GW_SMALL] = "", mode[16] = "";
    if (strcmp(cmd, "set") == 0) {
        int pt = uj_get(d, 0, "param"), vt = uj_get(d, 0, "value");
        char ptext[GW_SMALL];
        value_text(d, pt, ptext, sizeof ptext);
        const char *owner = NULL;
        if (uj_is_str(d, pt) && uj_str(d, pt, param, sizeof param) > 0) {
            const uc_param *p = uc_param_by_name(param);
            if (p) owner = p->owner;
            else
                for (int k = 0; k < uc_n_rolimits; k++)
                    if (strcmp(uc_rolimits[k].name, param) == 0) owner = uc_rolimits[k].owner; /* the owner refuses it */
        }
        if (!owner) {
            refuse(g, cid, req, "unknown_param", ptext, NULL);
            return;
        }
        if (!uj_is_num(d, vt)) {
            refuse(g, cid, req, "not_a_number", ptext, NULL);
            return;
        }
        value_text(d, vt, value, sizeof value);
        targets[ntargets++] = gw_module_index(owner);
    } else if (strcmp(cmd, "mode") == 0) {
        int mt = uj_get(d, 0, "mode");
        const uc_modemap *mm = NULL;
        if (uj_is_str(d, mt) && uj_str(d, mt, mode, sizeof mode) > 0) mm = uc_mode(mode);
        if (!mm) {
            refuse(g, cid, req, "unknown_mode", NULL, NULL);
            return;
        }
        if (mm->m3) {
            tmode[ntargets] = mm->m3;
            targets[ntargets++] = gw_module_index("m3");
        }
        if (mm->m4) {
            tmode[ntargets] = mm->m4;
            targets[ntargets++] = gw_module_index("m4");
        }
    } else {
        const uc_command *c = cmd[0] ? uc_command_by_name(cmd) : NULL;
        int owner = -1;
        if (c)
            for (int b = 2; b <= 4; b++)
                if (c->owners & (1 << b)) {
                    owner = b - 2;
                    break;
                }
        if (owner < 0) {
            refuse(g, cid, req, "unknown_command", NULL, NULL);
            return;
        }
        targets[ntargets++] = owner;
    }
    /* every target must have an address */
    char missing[64] = "[";
    int nmiss = 0;
    for (int k = 0; k < ntargets; k++) {
        uint16_t port;
        if (!destination(g, targets[k], &port)) {
            size_t l = strlen(missing);
            snprintf(missing + l, sizeof missing - l, "%s\"%s\"", nmiss++ ? "," : "", MOD_NAMES[targets[k]]);
        }
    }
    if (nmiss) {
        size_t l = strlen(missing);
        snprintf(missing + l, sizeof missing - l, "]");
        refuse(g, cid, req, "module_address_unknown", NULL, missing);
        return;
    }
    gw_pending *pc = NULL;
    for (int k = 0; k < GW_MAX_PENDING; k++)
        if (!g->pending[k].used) {
            pc = &g->pending[k];
            break;
        }
    if (!pc) {
        refuse(g, cid, req, "busy", NULL, NULL);
        return;
    }
    double now = now_ms(g);
    memset(pc, 0, sizeof *pc);
    pc->used = 1;
    g->npending++;
    pc->client = cid;
    copy(pc->client_req, sizeof pc->client_req, req);
    copy(pc->cmd, sizeof pc->cmd, cmd);
    copy(pc->param, sizeof pc->param, param);
    copy(pc->value, sizeof pc->value, value);
    copy(pc->mode, sizeof pc->mode, mode);
    pc->deadline = now + g->cfg.ack_timeout_ms;
    int pi = param[0] ? uc_param_index(param) : -1;
    copy(pc->previous, sizeof pc->previous, pi >= 0 && pi < 32 && g->params[pi][0] ? g->params[pi] : "null");

    char msgs[GW_MAX_SUBS][512];
    size_t lens[GW_MAX_SUBS];
    for (int k = 0; k < ntargets; k++) {
        gw_sub *s = &pc->subs[pc->nsubs++];
        s->used = 1;
        s->module = targets[k];
        s->request_id = g->next_req++;
        uj_w w;
        uj_w_init(&w, msgs[k], sizeof msgs[k]);
        uj_w_obj(&w);
        uj_w_key(&w, "type"); uj_w_str(&w, "command");
        uj_w_key(&w, "src"); uj_w_str(&w, "m5");
        uj_w_key(&w, "session"); uj_w_uint(&w, g->session);
        uj_w_key(&w, "t"); uj_w_int(&w, (int64_t)floor(now));
        uj_w_key(&w, "request_id"); uj_w_uint(&w, s->request_id);
        uj_w_key(&w, "cmd"); uj_w_str(&w, cmd);
        if (param[0]) {
            uj_w_key(&w, "param"); uj_w_str(&w, param);
            uj_w_key(&w, "value"); uj_w_raw(&w, value, strlen(value));
        }
        if (tmode[k]) {
            uj_w_key(&w, "mode");
            uj_w_str(&w, tmode[k]);
        }
        uj_w_obj_end(&w);
        int n = uj_w_finish(&w);
        lens[k] = n > 0 ? (size_t)n : 0;
    }
    uj_w w;
    uj_w_init(&w, g->out, sizeof g->out);
    uj_w_obj(&w);
    uj_w_key(&w, "ws"); uj_w_str(&w, "cmd_state");
    uj_w_key(&w, "client_req"); uj_w_raw(&w, req, strlen(req));
    uj_w_key(&w, "client"); uj_w_int(&w, cid);
    uj_w_key(&w, "state"); uj_w_str(&w, "pending");
    uj_w_key(&w, "cmd"); uj_w_str(&w, cmd);
    uj_w_key(&w, "param"); w_str_or_null(&w, param);
    uj_w_key(&w, "value"); w_small(&w, value);
    uj_w_key(&w, "mode"); w_str_or_null(&w, mode);
    uj_w_obj_end(&w);
    finish_and_broadcast(g, &w, 0);
    for (int k = 0; k < pc->nsubs; k++)
        if (lens[k]) send_command(g, pc->subs[k].module, msgs[k], lens[k], now);
}

void gw_on_client(gw_core *g, int cid, const char *json, size_t n)
{
    int known = 0;
    for (int k = 0; k < g->nclients; k++) known |= g->clients[k] == cid;
    if (!known) return;
    uj_tok toks[UC_MAX_TOKENS];
    uj_doc d;
    if (uj_parse(&d, json, n, toks, UC_MAX_TOKENS) != UJ_OK || d.tok[0].type != UJ_OBJ) {
        send_error(g, cid, "bad_request", -1);
        return;
    }
    int kind = uj_get(&d, 0, "ws");
    if (uj_str_eq(&d, kind, "control")) {
        int a = uj_get(&d, 0, "action");
        if (uj_str_eq(&d, a, "take")) {
            if (g->controller == 0 || g->controller == cid) set_controller(g, cid);
            else send_error(g, cid, "control_held", g->controller);
        } else if (uj_str_eq(&d, a, "release")) {
            if (g->controller == cid) set_controller(g, 0);
        } else {
            send_error(g, cid, "bad_request", -1);
        }
    } else if (uj_str_eq(&d, kind, "cmd")) {
        on_client_cmd(g, cid, &d);
    } else if (uj_str_eq(&d, kind, "ping")) {
        char echo[GW_SMALL];
        value_text(&d, uj_get(&d, 0, "echo"), echo, sizeof echo);
        uj_w w;
        uj_w_init(&w, g->out, sizeof g->out);
        uj_w_obj(&w);
        uj_w_key(&w, "ws"); uj_w_str(&w, "pong");
        uj_w_key(&w, "rx"); uj_w_num(&w, r3(now_ms(g)));
        uj_w_key(&w, "echo"); uj_w_raw(&w, echo, strlen(echo));
        uj_w_obj_end(&w);
        finish_and_send(g, &w, cid);
    } else {
        send_error(g, cid, "bad_request", -1);
    }
}

/* ---------------------------------------------------------------- acks */

static void finish(gw_core *g, gw_pending *pc, double now);

static void on_ack(gw_core *g, const uj_doc *d, int root, const char *canon, size_t clen, double rx)
{
    gw_broadcast_event(g, canon, clen, rx);
    char src[8] = "";
    uj_str(d, uj_get(d, root, "src"), src, sizeof src);
    int m = gw_module_index(src);
    uint32_t rid = (uint32_t)uj_i64(d, uj_get(d, root, "request_id"));
    if (m < 0) return;
    for (int k = 0; k < GW_MAX_PENDING; k++) {
        gw_pending *pc = &g->pending[k];
        if (!pc->used) continue;
        for (int q = 0; q < pc->nsubs; q++) {
            gw_sub *s = &pc->subs[q];
            if (s->module != m || s->request_id != rid || s->acked) continue;
            s->acked = 1;
            s->ok = uj_bool(d, uj_get(d, root, "ok"));
            s->pending = uj_bool(d, uj_get(d, root, "pending"));
            int at = uj_get(d, root, "applied");
            s->has_applied = at >= 0;
            value_text(d, at, s->applied, sizeof s->applied);
            int rt = uj_get(d, root, "reason");
            if (uj_str(d, rt, s->reason, sizeof s->reason) < 0) copy(s->reason, sizeof s->reason, "?");
            for (int z = 0; z < pc->nsubs; z++)
                if (!pc->subs[z].acked) return;
            finish(g, pc, rx);
            return;
        }
    }
    /* late (already unconfirmed) or not ours */
}

/* %g like Python's f"{v:g}"; non-numbers as Python's str() */
static void fmt_label_value(char *out, size_t cap, const char *json)
{
    if (!json[0] || strcmp(json, "null") == 0) {
        copy(out, cap, "None");
        return;
    }
    if (strcmp(json, "true") == 0 || strcmp(json, "false") == 0) {
        copy(out, cap, json[0] == 't' ? "True" : "False");
        return;
    }
    char *end;
    double v = strtod(json, &end);
    if (*end == '\0') snprintf(out, cap, "%g", v);
    else copy(out, cap, json);
}

static void w_base(uj_w *w, const gw_pending *pc)
{
    uj_w_obj(w);
    uj_w_key(w, "ws"); uj_w_str(w, "cmd_state");
    uj_w_key(w, "client_req"); uj_w_raw(w, pc->client_req, strlen(pc->client_req));
    uj_w_key(w, "client"); uj_w_int(w, pc->client);
    uj_w_key(w, "cmd"); uj_w_str(w, pc->cmd);
    uj_w_key(w, "param"); w_str_or_null(w, pc->param);
    uj_w_key(w, "value"); w_small(w, pc->value);
    uj_w_key(w, "mode"); w_str_or_null(w, pc->mode);
}

static void finish(gw_core *g, gw_pending *pc, double now)
{
    int pi = pc->param[0] ? uc_param_index(pc->param) : -1;
    if (pi >= 32) pi = -1;
    uj_w w;
    /* missing acks */
    int nmiss = 0;
    for (int k = 0; k < pc->nsubs; k++) nmiss += !pc->subs[k].acked;
    if (nmiss) {
        uj_w_init(&w, g->out, sizeof g->out);
        w_base(&w, pc);
        uj_w_key(&w, "state"); uj_w_str(&w, "unconfirmed");
        uj_w_key(&w, "reason"); uj_w_str(&w, "no_ack");
        uj_w_key(&w, "modules");
        uj_w_arr(&w);
        for (int k = 0; k < pc->nsubs; k++)
            if (!pc->subs[k].acked) uj_w_str(&w, MOD_NAMES[pc->subs[k].module]);
        uj_w_arr_end(&w);
        uj_w_key(&w, "previous"); uj_w_raw(&w, pc->previous, strlen(pc->previous));
        uj_w_obj_end(&w);
        pc->used = 0;
        g->npending--;
        finish_and_broadcast(g, &w, 0);
        return;
    }
    /* refused by any module */
    for (int k = 0; k < pc->nsubs; k++) {
        gw_sub *a = &pc->subs[k];
        if (a->ok) continue;
        const char *applied = a->has_applied ? a->applied : pc->previous;
        if (pi >= 0 && strcmp(applied, "null") != 0) copy(g->params[pi], sizeof g->params[pi], applied);
        uj_w_init(&w, g->out, sizeof g->out);
        w_base(&w, pc);
        uj_w_key(&w, "state"); uj_w_str(&w, "refused");
        uj_w_key(&w, "reason"); uj_w_str(&w, a->reason);
        uj_w_key(&w, "applied"); uj_w_raw(&w, applied, strlen(applied));
        uj_w_key(&w, "module"); uj_w_str(&w, MOD_NAMES[a->module]);
        uj_w_obj_end(&w);
        pc->used = 0;
        g->npending--;
        finish_and_broadcast(g, &w, 0);
        return;
    }
    /* confirmed */
    gw_sub *first = &pc->subs[0];
    char applied[GW_SMALL];
    copy(applied, sizeof applied, first->has_applied ? first->applied : (pc->value[0] ? pc->value : "null"));
    char old[GW_SMALL];
    copy(old, sizeof old, pi >= 0 && g->params[pi][0] ? g->params[pi] : "");
    if (pi >= 0) copy(g->params[pi], sizeof g->params[pi], applied);
    int any_pending = 0;
    for (int k = 0; k < pc->nsubs; k++) any_pending |= pc->subs[k].pending;
    uj_w_init(&w, g->out, sizeof g->out);
    w_base(&w, pc);
    uj_w_key(&w, "state"); uj_w_str(&w, "confirmed");
    uj_w_key(&w, "reason"); uj_w_str(&w, first->reason[0] ? first->reason : "ok");
    uj_w_key(&w, "applied"); uj_w_raw(&w, applied, strlen(applied));
    uj_w_key(&w, "pending"); uj_w_bool(&w, any_pending);
    uj_w_obj_end(&w);
    finish_and_broadcast(g, &w, 0);

    /* marker */
    char label[160], a_txt[48], o_txt[48];
    if (strcmp(pc->cmd, "set") == 0) {
        fmt_label_value(a_txt, sizeof a_txt, applied);
        if (!old[0] || strcmp(old, "null") == 0) /* value before the first confirmed change is not known */
            snprintf(label, sizeof label, "%s \xe2\x86\x92 %s", pc->param, a_txt);
        else {
            fmt_label_value(o_txt, sizeof o_txt, old);
            snprintf(label, sizeof label, "%s %s \xe2\x86\x92 %s", pc->param, o_txt, a_txt);
        }
    } else if (strcmp(pc->cmd, "mode") == 0) {
        snprintf(label, sizeof label, "mode %s", pc->mode);
    } else {
        copy(label, sizeof label, pc->cmd);
    }
    char marker[512], mods[32] = "";
    for (int k = 0; k < pc->nsubs; k++) {
        size_t l = strlen(mods);
        snprintf(mods + l, sizeof mods - l, "%s%s", k ? "," : "", MOD_NAMES[pc->subs[k].module]);
    }
    uj_w mw;
    uj_w_init(&mw, marker, sizeof marker);
    uj_w_obj(&mw);
    uj_w_key(&mw, "type"); uj_w_str(&mw, "marker");
    uj_w_key(&mw, "src"); uj_w_str(&mw, "m5");
    uj_w_key(&mw, "session"); uj_w_uint(&mw, g->session);
    uj_w_key(&mw, "t"); uj_w_int(&mw, (int64_t)floor(now));
    uj_w_key(&mw, "request_id"); uj_w_uint(&mw, first->request_id);
    uj_w_key(&mw, "label"); uj_w_str(&mw, label);
    uj_w_key(&mw, "param"); uj_w_str(&mw, pc->param[0] ? pc->param : pc->cmd);
    uj_w_key(&mw, "value");
    if (pc->param[0]) uj_w_raw(&mw, applied, strlen(applied));
    else uj_w_null(&mw);
    uj_w_key(&mw, "module"); uj_w_str(&mw, mods);
    uj_w_obj_end(&mw);
    int ml = uj_w_finish(&mw);
    pc->used = 0;
    g->npending--;
    if (ml > 0) {
        log_note_obj(g, marker, (size_t)ml, now, "out", "browser");
        gw_broadcast_event(g, marker, (size_t)ml, now);
    }
}

double gw_next_deadline(const gw_core *g)
{
    double best = -1;
    if (!g->npending) return -1;
    for (int k = 0; k < GW_MAX_PENDING; k++)
        if (g->pending[k].used && (best < 0 || g->pending[k].deadline < best)) best = g->pending[k].deadline;
    return best;
}

void gw_check_timeouts(gw_core *g)
{
    if (!g->npending) return;
    double now = now_ms(g);
    for (int k = 0; k < GW_MAX_PENDING; k++)
        if (g->pending[k].used && g->pending[k].deadline <= now) finish(g, &g->pending[k], now);
}

/* ---------------------------------------------------------------- forwarding and health */

int gw_module_online(const gw_core *g, int m)
{
    const gw_module *st = &g->modules[m];
    return st->last_rx >= 0 && g->io.clock(g->io.ctx) - st->last_rx < g->cfg.offline_ms;
}

static void health_msg(gw_core *g, uj_w *w, double now)
{
    char msg[1024];
    uj_w m;
    uj_w_init(&m, msg, sizeof msg);
    uj_w_obj(&m);
    uj_w_key(&m, "type"); uj_w_str(&m, "health");
    uj_w_key(&m, "src"); uj_w_str(&m, "m5");
    uj_w_key(&m, "session"); uj_w_uint(&m, g->session);
    uj_w_key(&m, "t"); uj_w_int(&m, (int64_t)floor(now));
    uj_w_key(&m, "modules");
    uj_w_obj(&m);
    for (int k = 0; k < GW_MODULES; k++) {
        const gw_module *st = &g->modules[k];
        uj_w_key(&m, MOD_NAMES[k]);
        uj_w_obj(&m);
        uj_w_key(&m, "online"); uj_w_bool(&m, gw_module_online(g, k));
        uj_w_key(&m, "age_ms");
        if (st->last_rx < 0) uj_w_null(&m);
        else uj_w_int(&m, (int64_t)floor(now - st->last_rx + 0.5));
        uj_w_key(&m, "msgs"); uj_w_int(&m, st->msgs);
        uj_w_key(&m, "restarts"); uj_w_int(&m, st->restarts);
        uj_w_obj_end(&m);
    }
    uj_w_key(&m, "gateway");
    uj_w_obj(&m);
    uj_w_key(&m, "online"); uj_w_bool(&m, 1);
    uj_w_key(&m, "dropped"); uj_w_int(&m, g->dropped);
    uj_w_key(&m, "clients"); uj_w_int(&m, g->nclients);
    uj_w_key(&m, "replay"); uj_w_bool(&m, g->cfg.replay);
    uj_w_key(&m, "udp_sent"); uj_w_int(&m, g->udp_sent);
    uj_w_obj_end(&m);
    uj_w_obj_end(&m);
    uj_w_obj_end(&m);
    int ml = uj_w_finish(&m);
    if (ml < 0) return;
    log_note_obj(g, msg, (size_t)ml, now, "out", "browser");
    uj_w_obj(w);
    uj_w_key(w, "ws"); uj_w_str(w, "event");
    uj_w_key(w, "rx"); uj_w_num(w, r3(now));
    uj_w_key(w, "msg"); uj_w_raw(w, msg, (size_t)ml);
    uj_w_obj_end(w);
}

static int by_rx(const void *a, const void *b)
{
    const gw_slot *x = *(const gw_slot *const *)a, *y = *(const gw_slot *const *)b;
    return x->rx < y->rx ? -1 : x->rx > y->rx;
}

void gw_tick(gw_core *g)
{
    gw_check_timeouts(g);
    double now = now_ms(g);
    if (g->nslots_used) {
        gw_slot *items[GW_SLOTS];
        int n = 0;
        for (int k = 0; k < GW_SLOTS; k++)
            if (g->slots[k].used) items[n++] = &g->slots[k];
        qsort(items, (size_t)n, sizeof items[0], by_rx);
        uj_w w;
        uj_w_init(&w, g->out, sizeof g->out);
        uj_w_obj(&w);
        uj_w_key(&w, "ws"); uj_w_str(&w, "data");
        uj_w_key(&w, "items");
        uj_w_arr(&w);
        for (int k = 0; k < n; k++) {
            uj_w_obj(&w);
            uj_w_key(&w, "rx"); uj_w_num(&w, r3(items[k]->rx));
            uj_w_key(&w, "msg"); uj_w_raw(&w, items[k]->json, items[k]->len);
            uj_w_obj_end(&w);
            items[k]->used = 0;
        }
        uj_w_arr_end(&w);
        uj_w_obj_end(&w);
        g->nslots_used = 0;
        g->forwarded += n;
        finish_and_broadcast(g, &w, 1);
    }
    if (now - g->last_health >= g->cfg.health_period_ms) {
        g->last_health = now;
        uj_w w;
        uj_w_init(&w, g->out, sizeof g->out);
        health_msg(g, &w, now);
        finish_and_broadcast(g, &w, 0);
    }
}

size_t gw_status_json(gw_core *g, char *out, size_t cap, const char *log_path)
{
    uj_w w;
    uj_w_init(&w, out, cap);
    uj_w_obj(&w);
    uj_w_key(&w, "clients"); uj_w_int(&w, g->nclients);
    uj_w_key(&w, "controller");
    if (g->controller) uj_w_int(&w, g->controller);
    else uj_w_null(&w);
    uj_w_key(&w, "dropped"); uj_w_int(&w, g->dropped);
    uj_w_key(&w, "drop_reasons");
    uj_w_obj(&w);
    for (int k = 0; k < g->ndrop; k++) {
        uj_w_key(&w, g->drop_reason[k]);
        uj_w_int(&w, g->drop_count[k]);
    }
    uj_w_obj_end(&w);
    uj_w_key(&w, "forwarded"); uj_w_int(&w, g->forwarded);
    uj_w_key(&w, "received"); uj_w_int(&w, g->received);
    uj_w_key(&w, "udp_sent"); uj_w_int(&w, g->udp_sent);
    uj_w_key(&w, "udp_blocked"); uj_w_int(&w, g->udp_blocked);
    uj_w_key(&w, "replay"); uj_w_bool(&w, g->cfg.replay);
    uj_w_key(&w, "log");
    if (log_path) uj_w_str(&w, log_path);
    else uj_w_null(&w);
    uj_w_key(&w, "modules");
    uj_w_obj(&w);
    for (int k = 0; k < GW_MODULES; k++) {
        uj_w_key(&w, MOD_NAMES[k]);
        uj_w_obj(&w);
        uj_w_key(&w, "online"); uj_w_bool(&w, gw_module_online(g, k));
        uj_w_key(&w, "msgs"); uj_w_int(&w, g->modules[k].msgs);
        uj_w_obj_end(&w);
    }
    uj_w_obj_end(&w);
    uj_w_obj_end(&w);
    int n = uj_w_finish(&w);
    return n > 0 ? (size_t)n : 0;
}
