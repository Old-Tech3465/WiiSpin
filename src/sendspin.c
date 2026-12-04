#include "sendspin.h"
#include "artwork_decode.h"
#include "audio.h"
#include "viz.h"
#include "crypto.h"
#include "b64.h"
#include "log.h"
#include "cJSON.h"
#include "version.h"
#include <stdarg.h>
#include <math.h>
#include <limits.h>

/* Ciphertext buffer: static, NOT stack (a 64 KB stack frame here caused the
   DSI crash). Only the net thread calls send_json(). */
static u8 tx_ct[65536];

/* SD-wear debounce: MA can send volume/mute/delay as rapid ramps. Coalesce
 * identity.json writes; pairing writes stay immediate. */
#define ID_SAVE_DEBOUNCE_US 2000000

/* Advertise slightly LESS than the ring's true size.
 *
 * The Dolphin log shows Music Assistant filling to the advertised
 * buffer_capacity, not to min_buffer_ms: send_ahead lands at roughly
 * capacity - 50 ms every time (2949/3000, 5949/6000, 9924/10000,
 * 1449/1500). Advertising the full ring therefore aims the server at
 * ~99% full, and the 13 B/chunk accounting overhead plus any jitter tips
 * audio_enqueue over the ceiling: C climbed to 177 at 6000 ms and to 46
 * within 20 s at 1500 ms, where gap jumped 55200 frames (1.15 s of pad).
 *
 * 90% leaves real headroom (~600 ms at 6000 ms, ~150 ms at 1500 ms) while
 * min_buffer_ms still asks the server to keep 75% queued. We hold slightly
 * less audio but stop *dropping* it, which is the audible failure.
 * Divide before multiplying so the u32 cannot overflow. */
#define AUDIO_ADVERTISE_PERCENT 90
static u32 advertised_capacity_bytes(void)
{
    return audio_capacity_bytes() / 100u * AUDIO_ADVERTISE_PERCENT;
}

static void id_save_defer(sendspin_t *ss)
{
    ss->id_dirty = 1;
    ss->id_save_due_us = now_us() + ID_SAVE_DEBOUNCE_US;
}

static void set_status(sendspin_t *ss, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(ss->status, sizeof ss->status, fmt, ap);
    va_end(ap);
    ss->status_seq++;
    log_printf("STATE: %s", ss->status);
}

static void fatal(sendspin_t *ss, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(ss->status, sizeof ss->status, fmt, ap);
    va_end(ap);
    ss->status_seq++;
    ss->fatal = 1;
    log_printf("FATAL: %s", ss->status);
    log_flush();
}

static s64 jnum(const cJSON *o, const char *k, s64 def)
{
    const cJSON *i = cJSON_GetObjectItem(o, k);
    if (!i)
        return def;
    if (!cJSON_IsNumber(i) || !isfinite(i->valuedouble) ||
        i->valuedouble < -9223372036854775808.0 ||
        i->valuedouble >= 9223372036854775808.0)
    {
        log_printf("protocol: invalid numeric field %s", k);
        return def;
    }
    return (s64)i->valuedouble;
}

static int jnum_read(const cJSON *o, const char *k, s64 *out)
{
    const cJSON *i = cJSON_GetObjectItem(o, k);
    if (!cJSON_IsNumber(i) || !isfinite(i->valuedouble) ||
        i->valuedouble < -9223372036854775808.0 ||
        i->valuedouble >= 9223372036854775808.0)
        return 0;
    *out = (s64)i->valuedouble;
    return 1;
}

static int jint(const cJSON *o, const char *k, int def)
{
    const cJSON *i = cJSON_GetObjectItem(o, k);
    if (!i)
        return def;
    if (!cJSON_IsNumber(i) || !isfinite(i->valuedouble) ||
        i->valuedouble < INT_MIN || i->valuedouble > INT_MAX)
    {
        log_printf("protocol: invalid integer field %s", k);
        return def;
    }
    return (int)i->valuedouble;
}

static int sub_s64(s64 a, s64 b, s64 *out)
{
    if ((b > 0 && a < INT64_MIN + b) ||
        (b < 0 && a > INT64_MAX + b))
        return 0;
    *out = a - b;
    return 1;
}

static int add_s64(s64 a, s64 b, s64 *out)
{
    if ((b > 0 && a > INT64_MAX - b) ||
        (b < 0 && a < INT64_MIN - b))
        return 0;
    *out = a + b;
    return 1;
}

static const char *jstr(const cJSON *o, const char *k, const char *def)
{
    const cJSON *i = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(i) ? i->valuestring : def;
}

static int rd_be64(const u8 *p, s64 *out)
{
    u64 v = 0;
    for (int i = 0; i < 8; i++)
        v = (v << 8) | p[i];
    if (v > 0x7FFFFFFFFFFFFFFFULL)
        return -1;
    *out = (s64)v;
    return 0;
}

static u32 rd_be32(const u8 *p)
{
    u32 v = 0;
    for (int i = 0; i < 4; i++)
        v = (v << 8) | p[i];
    return v;
}

static int client_time_checked(const timefilter_t *tf, s64 server_us, s64 *local_us)
{
    double drift = tf->use_drift ? tf->drift : 0.0;
    double value = ((double)server_us - tf->offset +
                    drift * (double)tf->last_update_us) /
                   (1.0 + drift);
    s64 now = now_us();
    const s64 horizon = 24LL * 60 * 60 * 1000000;
    if (!isfinite(value) || value < (double)(now - horizon) ||
        value > (double)(now + horizon))
        return 0;
    *local_us = (s64)llround(value);
    return 1;
}

static int send_json(sendspin_t *ss, const char *type, cJSON *payload)
{
    if (!payload)
    {
        log_printf("send_json: no payload for %s", type);
        return -1;
    }
    cJSON *env = cJSON_CreateObject();
    if (!env || !cJSON_AddStringToObject(env, "type", type))
    {
        cJSON_Delete(env);
        cJSON_Delete(payload);
        log_printf("send_json: out of memory building %s", type);
        return -1;
    }
    if (!cJSON_AddItemToObject(env, "payload", payload))
    {
        cJSON_Delete(env);
        cJSON_Delete(payload);
        log_printf("send_json: could not add payload for %s", type);
        return -1;
    }
    char *txt = cJSON_PrintUnformatted(env);
    cJSON_Delete(env);
    if (!txt)
    {
        log_printf("send_json: out of memory building %s", type);
        return -1;
    }
    size_t len = strlen(txt);
    if (len + 17 > sizeof tx_ct)
    {
        log_printf("send_json: %s too large (%u B), dropped", type, (unsigned)len);
        free(txt);
        return -1;
    }
    size_t n = noise_seal(&ss->sess.send, 0, (u8 *)txt, len, tx_ct);
    free(txt);
    int rc = ws_send_binary(&ss->ws, tx_ct, (u32)n);
    if (rc < 0)
        log_printf("send_json: ws send failed for %s", type);
    return rc;
}

/* ---- pairing host: the module owns the flow, we own the wire ---- */

static s64 ph_now(void *c)
{
    (void)c;
    return now_us();
}

static void ph_rand(void *c, u8 *out, size_t n)
{
    (void)c;
    rand_bytes(out, n);
}

static void ph_hash(void *c, u8 out[32])
{
    sendspin_t *ss = c;
    memcpy(out, ss->sess.h, 32);
}

static int ph_pending(void *c, int index, const char *message)
{
    sendspin_t *ss = c;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "pairing_index", index);
    if (message && message[0])
        cJSON_AddStringToObject(p, "message", message);
    return send_json(ss, "client/pair-pending", p);
}

static int ph_init(void *c, int index, const char *commit_b64)
{
    sendspin_t *ss = c;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "pairing_index", index);
    cJSON_AddStringToObject(p, "commit_B", commit_b64);
    return send_json(ss, "client/pair-init", p);
}

static int ph_auth(void *c, const char *share_b64)
{
    sendspin_t *ss = c;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "pake_msg_2", share_b64);
    return send_json(ss, "client/pair-auth", p);
}

static int ph_confirm(void *c, const char *kc_b64, const char *wn_b64)
{
    sendspin_t *ss = c;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "client_kc", kc_b64);
    cJSON_AddStringToObject(p, "wrapped_nonce_B", wn_b64);
    return send_json(ss, "client/pair-confirm", p);
}

static int ph_finalize(void *c, const char *wp_b64)
{
    sendspin_t *ss = c;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "wrapped_psk", wp_b64);
    return send_json(ss, "client/pair-finalize", p);
}

static int ph_retry(void *c)
{
    sendspin_t *ss = c;
    return send_json(ss, "client/pair-retry", cJSON_CreateObject());
}

static int ph_abort(void *c, const char *reason)
{
    sendspin_t *ss = c;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "reason", reason);
    return send_json(ss, "pair/abort", p);
}

/* Stage the new long-term PSK. It is persisted only on server/pair-finalize. */
static void ph_stage(void *c, const char *psk_b64)
{
    sendspin_t *ss = c;
    size_t n = 0;
    if (b64url_decode(psk_b64, ss->pending_psk, 32, &n) < 0 || n != 32)
    {
        log_printf("pairing: staged PSK is not 32 bytes, discarded");
        ss->psk_staged = 0;
        return;
    }
    ss->psk_staged = 1;
}

static void ph_emit(void *c, const char *msg)
{
    (void)c;
    log_printf("pairing: %s", msg);
}

static void ph_status(void *c, const char *msg)
{
    sendspin_t *ss = c;
    set_status(ss, "%s", msg);
}

static void pair_host_setup(sendspin_t *ss)
{
    pairing_host *h = &ss->pair_host;
    memset(h, 0, sizeof *h);
    h->ctx = ss;
    h->now_us = ph_now;
    h->rand = ph_rand;
    h->handshake_hash = ph_hash;
    h->send_pending = ph_pending;
    h->send_init = ph_init;
    h->send_auth = ph_auth;
    h->send_confirm = ph_confirm;
    h->send_finalize = ph_finalize;
    h->send_retry = ph_retry;
    h->send_abort = ph_abort;
    h->stage_psk = ph_stage;
    h->emit = ph_emit;
    h->status = ph_status;
    pairing_init(&ss->pair, h);
}

static cJSON *viz_state_obj(void)
{
    cJSON *v = cJSON_CreateObject();
    cJSON *types = cJSON_AddArrayToObject(v, "types");
    cJSON_AddItemToArray(types, cJSON_CreateString("spectrum"));
    cJSON_AddItemToArray(types, cJSON_CreateString("loudness"));
    cJSON_AddItemToArray(types, cJSON_CreateString("beat"));
    cJSON_AddItemToArray(types, cJSON_CreateString("peak"));
    cJSON_AddItemToArray(types, cJSON_CreateString("f_peak"));
    cJSON_AddNumberToObject(v, "rate_max", VIZ_RATE_MAX);
    cJSON *sp = cJSON_AddObjectToObject(v, "spectrum");
    cJSON_AddNumberToObject(sp, "n_disp_bins", VIZ_DEF_BINS);
    cJSON_AddStringToObject(sp, "scale", "mel");
    cJSON_AddNumberToObject(sp, "f_min", 40);
    cJSON_AddNumberToObject(sp, "f_max", 16000);
    return v;
}

static void send_state(sendspin_t *ss, int available)
{
    cJSON *stt = cJSON_CreateObject();
    cJSON_AddBoolToObject(stt, "available", available);
    if (ss->player_active)
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddNumberToObject(p, "volume", ss->volume);
        cJSON_AddBoolToObject(p, "muted", ss->muted);
        cJSON_AddNumberToObject(p, "output_delay_ms", ss->output_delay_ms);
        /* Ask the server to keep 75% of our ring queued so a Wi-Fi blip is
         * absorbed instead of audibly dropping out. */
        int minbuf = audio_get_buffer_ms() * 3 / 4;
        if (minbuf < 250)
            minbuf = 250;
        cJSON_AddNumberToObject(p, "required_lead_time_ms", 250);
        cJSON_AddNumberToObject(p, "min_buffer_ms", minbuf);
        cJSON *cmds = cJSON_AddArrayToObject(p, "supported_commands");
        cJSON_AddItemToArray(cmds, cJSON_CreateString("volume"));
        cJSON_AddItemToArray(cmds, cJSON_CreateString("mute"));
        cJSON_AddItemToArray(cmds, cJSON_CreateString("set_output_delay"));
        cJSON_AddItemToObject(stt, "player", p);
    }
    if (ss->viz_role)
        cJSON_AddItemToObject(stt, "visualizer", viz_state_obj());
    if (ss->artwork_role)
    {
        cJSON *artwork = cJSON_CreateObject();
        cJSON *channels = cJSON_AddArrayToObject(artwork, "channels");
        cJSON *album = cJSON_CreateObject();
        cJSON_AddStringToObject(album, "source", "album");
        cJSON_AddStringToObject(album, "format", "png");
        cJSON_AddNumberToObject(album, "width", ARTWORK_SOURCE_WIDTH);
        cJSON_AddNumberToObject(album, "height", ARTWORK_SOURCE_HEIGHT);
        cJSON_AddItemToArray(channels, album);
        cJSON_AddItemToObject(stt, "artwork", artwork);
    }
    send_json(ss, "client/state", stt);
}

static const char *controller_command_name(int command)
{
    switch (command)
    {
    case SS_CTL_PLAY:
        return "play";
    case SS_CTL_PAUSE:
        return "pause";
    case SS_CTL_STOP:
        return "stop";
    case SS_CTL_NEXT:
        return "next";
    case SS_CTL_PREVIOUS:
        return "previous";
    case SS_CTL_VOLUME:
        return "volume";
    case SS_CTL_MUTE:
        return "mute";
    case SS_CTL_REPEAT_OFF:
        return "repeat_off";
    case SS_CTL_REPEAT_ONE:
        return "repeat_one";
    case SS_CTL_REPEAT_ALL:
        return "repeat_all";
    case SS_CTL_SHUFFLE:
        return "shuffle";
    case SS_CTL_UNSHUFFLE:
        return "unshuffle";
    case SS_CTL_SWITCH:
        return "switch";
    case SS_CTL_SEEK:
        return "seek";
    case SS_CTL_SEEK_RELATIVE:
        return "seek_relative";
    default:
        return NULL;
    }
}

static void send_controller_command(sendspin_t *ss, int command, int arg)
{
    const char *name = controller_command_name(command);
    if (!name || !ss->controller_role ||
        !(ss->controller_supported & SS_CTL_MASK(command)))
    {
        log_printf("controller: command %s unavailable",
                   name ? name : "unknown");
        return;
    }
    cJSON *controller = cJSON_CreateObject();
    cJSON *payload = cJSON_CreateObject();
    if (!controller || !payload)
    {
        cJSON_Delete(controller);
        cJSON_Delete(payload);
        log_printf("controller: out of memory building command");
        return;
    }
    int ok = cJSON_AddStringToObject(controller, "command", name) != NULL;
    if (command == SS_CTL_VOLUME)
        ok = ok && cJSON_AddNumberToObject(controller, "volume", arg) != NULL;
    else if (command == SS_CTL_MUTE)
        ok = ok && cJSON_AddBoolToObject(controller, "mute", arg != 0) != NULL;
    else if (command == SS_CTL_SEEK)
        ok = ok && cJSON_AddNumberToObject(controller, "position_ms", arg) != NULL;
    else if (command == SS_CTL_SEEK_RELATIVE)
        ok = ok && cJSON_AddNumberToObject(controller, "offset_ms", arg) != NULL;
    if (!ok || !cJSON_AddItemToObject(payload, "controller", controller))
    {
        cJSON_Delete(controller);
        cJSON_Delete(payload);
        log_printf("controller: out of memory building command");
        return;
    }
    if (send_json(ss, "client/command", payload) < 0)
        set_status(ss, "Controller command send failed");
}

static void send_probe(sendspin_t *ss)
{
    if (ss->outstanding_tx >= 0 || !ss->clock_needed)
        return;
    ss->outstanding_tx = now_us();
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "client_transmitted", (double)ss->outstanding_tx);
    if (send_json(ss, "client/time", p) < 0)
        fatal(ss, "Clock probe send failed");
}

static void start_burst(sendspin_t *ss)
{
    ss->burst_n = 0;
    ss->have_best = 0;
    ss->outstanding_tx = -1;
    send_probe(ss);
}

static void apply_volume(sendspin_t *ss, int v, const char *src)
{
    if (v < 0)
        v = 0;
    if (v > 100)
        v = 100;
    ss->volume = v;
    ss->id->volume = v;
    audio_set_gain(v, ss->muted);
    id_save_defer(ss);
    set_status(ss, "%s set volume to %d%%", src, v);
    if (ss->player_active)
        send_state(ss, ss->clock_synced);
}

static void apply_mute(sendspin_t *ss, int m, const char *src)
{
    ss->muted = m ? 1 : 0;
    ss->id->muted = ss->muted;
    audio_set_gain(ss->volume, ss->muted);
    id_save_defer(ss);
    set_status(ss, "%s %s playback", src, ss->muted ? "muted" : "unmuted");
    if (ss->player_active)
        send_state(ss, ss->clock_synced);
}

static void apply_output_delay(sendspin_t *ss, int d, const char *src)
{
    if (d < 0)
        d = 0;
    if (d > 5000)
        d = 5000;
    if (d == ss->output_delay_ms)
        return;
    int old = ss->output_delay_ms;
    ss->output_delay_ms = d;
    ss->id->output_delay_ms = d;
    id_save_defer(ss);
    audio_shift_targets((s64)(old - d) * 1000);
    set_status(ss, "%s set output delay %d ms (was %d)", src, d, old);
    if (ss->player_active)
        send_state(ss, ss->clock_synced);
}

static void handle_command(sendspin_t *ss, const cJSON *p)
{
    const cJSON *pc = cJSON_GetObjectItem(p, "player");
    if (!pc)
        return;
    const char *cmd = jstr(pc, "command", "");
    log_printf("server/command: %s", cmd);
    if (!strcmp(cmd, "volume"))
        apply_volume(ss, jint(pc, "volume", ss->volume), "Server");
    else if (!strcmp(cmd, "mute"))
        apply_mute(ss, cJSON_IsTrue(cJSON_GetObjectItem(pc, "mute")), "Server");
    else if (!strcmp(cmd, "set_output_delay"))
        apply_output_delay(ss, jint(pc, "output_delay_ms", ss->output_delay_ms),
                           "Music Assistant");
}

static void handle_time(sendspin_t *ss, const cJSON *p)
{
    s64 recv_us = now_us();
    s64 tx, sr, stt, elapsed, server_work, rtt, off_a, off_b, off_sum;
    if (!jnum_read(p, "client_transmitted", &tx) ||
        !jnum_read(p, "server_received", &sr) ||
        !jnum_read(p, "server_transmitted", &stt))
    {
        log_printf("clock: ignored response with invalid timestamps");
        ss->outstanding_tx = -1;
        ss->next_burst_us = now_us() + 200000;
        return;
    }
    if (ss->outstanding_tx < 0)
        return;
    if (tx != ss->outstanding_tx)
    {
        log_printf("clock: ignored response for a different probe");
        ss->outstanding_tx = -1;
        ss->next_burst_us = now_us() + 200000;
        return;
    }
    if (!sub_s64(recv_us, tx, &elapsed) ||
        !sub_s64(stt, sr, &server_work) ||
        !sub_s64(elapsed, server_work, &rtt) ||
        !sub_s64(sr, tx, &off_a) ||
        !sub_s64(stt, recv_us, &off_b) ||
        !add_s64(off_a, off_b, &off_sum))
    {
        log_printf("clock: ignored response with overflowing timestamps");
        ss->outstanding_tx = -1;
        ss->next_burst_us = now_us() + 200000;
        return;
    }
    s64 measured_off = off_sum / 2;
    if (rtt > 10000000 || measured_off > 10000000000000000LL ||
        measured_off < -10000000000000000LL)
    {
        log_printf("clock: ignored implausible offset or round-trip time");
        ss->outstanding_tx = -1;
        ss->next_burst_us = now_us() + 200000;
        return;
    }
    if (rtt > 0)
    {
        s64 off = measured_off, err = rtt / 2;
        if (!ss->have_best || err < ss->best_err)
        {
            ss->best_off = off;
            ss->best_err = err;
            ss->best_t = recv_us;
            ss->have_best = 1;
        }
    }
    ss->outstanding_tx = -1;
    if (++ss->burst_n < 8)
    {
        send_probe(ss);
        return;
    }
    int measurement_ok = 1;
    if (ss->have_best && ss->tf.count > 0)
    {
        s64 dt_us = ss->best_t - ss->tf.last_update_us;
        if (dt_us <= 0)
            measurement_ok = 0;
        else
        {
            double dt = (double)dt_us;
            double predicted = ss->tf.offset + ss->tf.drift * dt;
            double drift = ((double)ss->best_off - predicted) / dt;
            if (!isfinite(drift) || fabs(drift) > 0.05)
                measurement_ok = 0;
        }
    }
    if (ss->have_best && measurement_ok &&
        tf_update(&ss->tf, ss->best_off, ss->best_err, ss->best_t))
    {
        ss->clock_offset_us = tf_offset_us(&ss->tf);
        ss->clock_drift_ppm = tf_drift_ppm(&ss->tf);
        ss->clock_error_us = tf_error_us(&ss->tf);
        log_printf("clock: offset %lld us drift %lld ppm err %lld us (best rtt %lld us)",
                   (long long)ss->clock_offset_us, (long long)ss->clock_drift_ppm,
                   (long long)ss->clock_error_us, (long long)(ss->best_err * 2));
        if (!ss->clock_synced)
        {
            ss->clock_synced = 1;
            ss->state = SS_READY;
            set_status(ss, ss->controller_role && !ss->player_active
                               ? "Controller ready; clock synchronized"
                               : "Player ready; clock synchronized");
        }
        send_state(ss, 1);
        ss->next_burst_us = now_us() + 10000000;
    }
    else
    {
        log_printf("clock: burst produced no usable sample, retrying");
        ss->next_burst_us = now_us() + 200000;
    }
    ss->burst_n = 0;
    ss->have_best = 0;
}

static int contains_str(const cJSON *arr, const char *v)
{
    const cJSON *i;
    cJSON_ArrayForEach(i, arr) if (cJSON_IsString(i) && !strcmp(i->valuestring, v)) return 1;
    return 0;
}

static int goodbye(sendspin_t *ss, const char *reason)
{
    cJSON *g = cJSON_CreateObject();
    cJSON_AddStringToObject(g, "reason", reason);
    return send_json(ss, "client/goodbye", g);
}

/* Exact role membership against the serialized active_roles array kept in
 * ss->roles. Whole quoted tokens only, so "player@v1" cannot match a future
 * "player@v10".
 *
 * ss->roles is the PERSISTENT role state: server/activate without an
 * active_roles field leaves it untouched, which is how Music Assistant says
 * "activities changed, roles unchanged". Deriving the flags from the
 * per-message pointer instead deactivates the player on that message. */
static int roles_has(const char *json_roles, const char *name)
{
    if (!json_roles)
        return 0;
    size_t n = strlen(name);
    const char *p = json_roles;
    for (;;)
    {
        const char *start = strchr(p, '"');
        if (!start)
            return 0;
        start++;
        const char *end = strchr(start, '"');
        if (!end)
            return 0;
        if ((size_t)(end - start) == n && !memcmp(start, name, n))
            return 1;
        p = end + 1;
    }
}

static void handle_activate(sendspin_t *ss, const cJSON *p)
{
    const cJSON *acts = cJSON_GetObjectItem(p, "activities");
    if (!cJSON_IsArray(acts))
    {
        fatal(ss, "server/activate missing activities");
        return;
    }
    int pairing = contains_str(acts, "pairing"), playback = contains_str(acts, "playback");
    const cJSON *a;
    cJSON_ArrayForEach(a, acts)
    {
        if (!cJSON_IsString(a) ||
            (strcmp(a->valuestring, "pairing") && strcmp(a->valuestring, "playback")))
        {
            goodbye(ss, "unauthorized");
            fatal(ss, "Unsupported activity");
            return;
        }
    }
    const cJSON *roles = cJSON_GetObjectItem(p, "active_roles");
    int have_roles = cJSON_IsArray(roles);
    if (ss->first_activation && !have_roles)
    {
        have_roles = 1;
        roles = NULL;
    }
    ss->first_activation = 0;
    if (have_roles && roles)
    {
        char *t = cJSON_PrintUnformatted(roles);
        snprintf(ss->roles, sizeof ss->roles, "%s", t ? t : "[]");
        free(t);
    }
    else if (have_roles)
    {
        snprintf(ss->roles, sizeof ss->roles, "[]");
    }
    ss->awaiting_activate = 0;
    log_printf("activate: pairing=%d playback=%d roles=%s (%s) cred=%s",
               pairing, playback, ss->roles, roles ? "array" : "kept",
               ss->category);

    int playback_capable = !strcmp(ss->sess.category, "lt") || ss->allow_unpaired;
    if (!strcmp(ss->sess.category, "lt") && pairing)
    {
        goodbye(ss, "unauthorized");
        fatal(ss, "Long-term credential cannot pair");
        return;
    }
    if (strcmp(ss->sess.category, "lt") && playback && !ss->allow_unpaired)
    {
        goodbye(ss, "pairing_required");
        fatal(ss, "Pair this player or enable unpaired access");
        return;
    }
    if (have_roles && roles && cJSON_GetArraySize(roles) > 0 && !playback_capable)
    {
        goodbye(ss, "unauthorized");
        fatal(ss, "Active roles not allowed for this credential");
        return;
    }
    if (!playback_capable)
        snprintf(ss->roles, sizeof ss->roles, "[]");

    /* Derive the flags from ss->roles, which survives an activate that omits
     * active_roles. Scanning the per-message `roles` pointer zeroed every
     * role on a playback-only activate: audio dropped as "no stream/clock",
     * the spectrum closed, the clock stopped and seek became unavailable. */
    int player = roles_has(ss->roles, "player@v1");
    int meta = roles_has(ss->roles, "metadata@v1");
    int viz = roles_has(ss->roles, "visualizer@v1");
    int controller = roles_has(ss->roles, "controller@v1");
    int artwork = roles_has(ss->roles, "artwork@v1");

    const cJSON *pi = cJSON_GetObjectItem(p, "pairing");
    if (pairing)
    {
        /* pairing_index counts pairing activations since the last Noise
         * handshake, so the FIRST one is 1. MA silently discards a lower
         * index as a superseded attempt (verified against SendspinLegacy). */
        int idx = ++ss->pairing_index;
        const char *method = pi ? jstr(pi, "method", "") : "";
        if (!strcmp(method, "pairing_psk") && !strcmp(ss->sess.category, "pr"))
        {
            cJSON *init = cJSON_CreateObject();
            cJSON_AddNumberToObject(init, "pairing_index", idx);
            send_json(ss, "client/pair-init", init);
            rand_bytes(ss->pending_psk, 32);
            ss->psk_staged = 1;
            char b64[44];
            b64url_encode(ss->pending_psk, 32, b64);
            cJSON *fin = cJSON_CreateObject();
            cJSON_AddStringToObject(fin, "long_term_psk", b64);
            send_json(ss, "client/pair-finalize", fin);
            ss->pairing_pending = 1;
            ss->pairing_deadline = now_us() + 120000000;
            set_status(ss, "Pairing: awaiting server confirmation");
        }
        else if (!strcmp(method, "dynamic_pairing_code") &&
                 strcmp(ss->sess.category, "pr"))
        {
            /* Six-digit code. The module gates the attempt on a local gesture. */
            const char *fmt = pi ? jstr(pi, "format", "") : "";
            if (!strcmp(fmt, "digits"))
            {
                pairing_on_activation(&ss->pair, idx);
            }
            else
            {
                cJSON *ab = cJSON_CreateObject();
                cJSON_AddStringToObject(ab, "reason", "method_not_supported");
                send_json(ss, "pair/abort", ab);
                log_printf("pairing: unsupported emission format '%s'", fmt);
            }
        }
        else
        {
            cJSON *ab = cJSON_CreateObject();
            cJSON_AddStringToObject(ab, "reason", "method_not_supported");
            send_json(ss, "pair/abort", ab);
            log_printf("pairing: rejected method '%s' on credential '%s'",
                       method, ss->sess.category);
        }
    }
    else
    {
        pairing_on_pairing_ended(&ss->pair);
        if (ss->pairing_pending || ss->psk_staged)
        {
            ss->pairing_pending = 0;
            ss->psk_staged = 0;
            log_printf("pairing: ended without confirmation, discarded new credential");
        }
    }

    ss->player_active = player;
    ss->meta_active = meta;
    ss->viz_role = viz;
    ss->controller_role = controller;
    ss->artwork_role = artwork;
    if (!controller)
        ss->controller_supported = 0;
    if (!artwork)
    {
        ss->artwork_epoch++;
        ss->artwork_inflight = 0;
        ss->artwork_slot = -1;
        for (int i = 0; i < SS_ART_BUFFER_COUNT; i++)
            if (ss->artwork_buffers[i].state != 3)
                ss->artwork_buffers[i].state = 0;
    }
    ss->clock_needed = player || meta || viz || artwork;
    if (!player)
    {
        audio_end();
        ss->stream_active = 0;
    }
    if (!viz)
        viz_stream_end();
    if (!meta)
    {
        memset(&ss->meta_cur, 0, sizeof ss->meta_cur);
        memset(&ss->meta_pend, 0, sizeof ss->meta_pend);
        ss->meta_seq++;
    }
    if (ss->clock_needed)
    {
        if (!ss->clock_synced)
        {
            start_burst(ss);
            set_status(ss, "Roles active; synchronizing clock");
        }
        else
        {
            send_state(ss, 1);
        }
    }
    else if (controller)
    {
        send_state(ss, 1);
        set_status(ss, "Controller role active");
    }
    else
    {
        ss->clock_synced = 0;
        set_status(ss, "Connected; no active roles");
    }
}

static void handle_stream_start(sendspin_t *ss, const cJSON *p)
{
    const cJSON *v = cJSON_GetObjectItem(p, "visualizer");
    if (v && ss->viz_role)
    {
        const cJSON *sp = cJSON_GetObjectItem(v, "spectrum");
        int nb = sp ? jint(sp, "n_disp_bins", VIZ_DEF_BINS) : VIZ_DEF_BINS;
        int rm = jint(v, "rate_max", VIZ_RATE_MAX);
        int td = cJSON_IsTrue(cJSON_GetObjectItem(v, "tracks_downbeats"));
        viz_stream_start(nb, rm, sp != NULL, td);
    }
    const cJSON *f = cJSON_GetObjectItem(p, "player");
    if (!f)
        return; /* visualizer-only start */
    if (strcmp(jstr(f, "codec", ""), "pcm") || jnum(f, "bit_depth", -1) != 16 ||
        jnum(f, "sample_rate", 0) != 48000)
    {
        fatal(ss, "Server picked an unsupported format (need PCM 48kHz/16)");
        return;
    }
    int ch = jint(f, "channels", 0);
    if (ch != 1 && ch != 2)
    {
        fatal(ss, "Unsupported channel count");
        return;
    }
    if (ss->stream_active)
    {
        log_printf("stream/start: in-place update, channels %d -> %d", ss->stream_ch, ch);
        ss->stream_ch = ch;
        return;
    }
    audio_begin(ch);
    ss->stream_active = 1;
    ss->stream_ch = ch;
    ss->last_ts = -1;
    set_status(ss, "Playing PCM 16-bit / 48000 Hz / %s", ch == 1 ? "mono" : "stereo");
}

static void handle_audio(sendspin_t *ss, const u8 *p, u32 len)
{
    if (len < 12)
    {
        fatal(ss, "Audio chunk shorter than header");
        return;
    }
    s64 ts;
    if (rd_be64(p, &ts) < 0)
    {
        fatal(ss, "Audio timestamp out of range");
        return;
    }
    u32 ahead = rd_be32(p + 8);
    u32 plen = len - 12;
    const u8 *pcm = p + 12;
    if (!ss->stream_active || !ss->clock_synced)
    {
        ss->drop_late++;
        if (ss->drop_late <= 3 || ss->drop_late % 200 == 0)
            log_printf("audio drop: no stream/clock (#%lu)", (unsigned long)ss->drop_late);
        return;
    }
    int ch = ss->stream_ch;
    /* 15-150 ms is the TYPICAL range, not a limit. Only reject chunks so
     * large they cannot be a real PCM frame; killing the session on a
     * legal 200 ms chunk is stricter than the spec. */
    if (plen == 0 || plen % (2 * ch) || ts < 0 ||
        (s64)plen * 1000000 / (48000LL * 2 * ch) > 1000000)
    {
        fatal(ss, "Invalid PCM chunk (len=%lu ch=%d)", (unsigned long)plen, ch);
        return;
    }
    s64 local;
    if (!client_time_checked(&ss->tf, ts, &local))
    {
        fatal(ss, "Audio timestamp outside supported time range");
        return;
    }
    local -= (s64)ss->output_delay_ms * 1000;
    s64 arrival = now_us();
    s64 lead = local - arrival;
    if (lead <= 0)
    {
        ss->drop_late++;
        if (ss->drop_late <= 5 || ss->drop_late % 200 == 0)
            log_printf("audio drop LATE #%lu by %lld ms", (unsigned long)ss->drop_late,
                       (long long)(-lead / 1000));
        return;
    }
    /* Scheduling horizon: the audio buffer holds ~1.36 s of stereo, but a
     * grouped player can be handed a send-ahead equal to the group maximum
     * (leader's buffer + delay), which is legitimately tens of seconds. The
     * old 3 s cap discarded that audio and left the player silent until the
     * wall clock caught up. The real overflow guard is audio_enqueue's
     * AUDIO_BUF_CAPACITY check, so allow a wide horizon here. */
    if (lead > 60000000)
    { /* 60 s: beyond any sane group send-ahead */
        ss->drop_ahead++;
        if (ss->drop_ahead <= 5 || ss->drop_ahead % 200 == 0)
            log_printf("audio drop AHEAD #%lu by %lld ms (send_ahead=%lu ms dly=%d drift=%lld ppm)",
                       (unsigned long)ss->drop_ahead, (long long)(lead / 1000),
                       (unsigned long)(ahead / 1000), ss->output_delay_ms,
                       (long long)ss->clock_drift_ppm);
        return;
    }
    if (ss->last_ts >= 0 && ts < ss->last_ts)
    {
        ss->drop_order++;
        if (ss->drop_order <= 5 || ss->drop_order % 200 == 0)
            log_printf("audio drop ORDER #%lu", (unsigned long)ss->drop_order);
        return;
    }
    if (audio_enqueue(local, ts, pcm, plen, ch) < 0)
    {
        ss->drop_cap++;
        if (ss->drop_cap <= 5 || ss->drop_cap % 200 == 0)
            log_printf("audio drop CAPACITY #%lu", (unsigned long)ss->drop_cap);
        return;
    }
    ss->last_ts = ts;
    ss->rx_chunks++;
    if (ss->rx_chunks == 1 || ss->rx_chunks % 200 == 0)
        log_printf("audio #%lu: %lu B lead=%lld ms send_ahead=%lu ms",
                   (unsigned long)ss->rx_chunks, (unsigned long)plen,
                   (long long)(lead / 1000), (unsigned long)(ahead / 1000));
}

/* Visualizer frames: [timestamp:8][data]. Shift by output_delay so the bars
   line up with what this Wii is actually emitting. */
static void handle_viz(sendspin_t *ss, int type, const u8 *p, u32 len)
{
    if (len < 8)
    {
        fatal(ss, "Visualizer frame shorter than timestamp");
        return;
    }
    if (!ss->clock_synced)
        return;
    s64 ts;
    if (rd_be64(p, &ts) < 0)
    {
        fatal(ss, "Visualizer timestamp out of range");
        return;
    }
    s64 local;
    if (!client_time_checked(&ss->tf, ts, &local))
    {
        fatal(ss, "Visualizer timestamp outside supported time range");
        return;
    }
    local -= (s64)ss->output_delay_ms * 1000;
    viz_push(type, local, p + 8, len - 8);
}

static int artwork_buffer_claim(sendspin_t *ss)
{
    for (int i = 0; i < SS_ART_BUFFER_COUNT; i++)
    {
        if (ss->artwork_buffers[i].state == 0)
        {
            ss->artwork_buffers[i].state = 1;
            return i;
        }
    }
    return -1;
}

static void handle_artwork(sendspin_t *ss, int type, const u8 *p, u32 len)
{
    int channel = type - 8;
    if (!ss->artwork_role)
    {
        fatal(ss, "Artwork message without active role");
        return;
    }
    if (len >= SS_ART_MAX_MESSAGE || len < 1)
    {
        fatal(ss, "Artwork message has invalid size");
        return;
    }
    u8 flags = p[0];
    if ((flags & 0xFC) || (flags & 0x03) == 0x03)
    {
        fatal(ss, "Artwork message has reserved flags");
        return;
    }

    if (flags & 1)
    {
        if (len != 1)
        {
            fatal(ss, "Artwork cancel has unexpected length %lu", (unsigned long)len);
            return;
        }
        if (ss->artwork_inflight && ss->artwork_channel == channel)
        {
            if (ss->artwork_slot >= 0)
                ss->artwork_buffers[ss->artwork_slot].state = 0;
            ss->artwork_inflight = 0;
            ss->artwork_slot = -1;
            ss->artwork_received = ss->artwork_total = 0;
        }
        if (channel == 0)
        {
            ss->artwork_epoch++;
            ss->artwork_cancel_seq++;
        }
        return;
    }

    if (flags & 2)
    {
        s64 server_ts, local_ts;
        u32 total;
        if (len != 13 || rd_be64(p + 1, &server_ts) < 0 ||
            !client_time_checked(&ss->tf, server_ts, &local_ts))
        {
            fatal(ss, "Artwork announce has invalid header or timestamp");
            return;
        }
        if (ss->artwork_inflight)
        {
            fatal(ss, "Artwork announced while a transfer is active");
            return;
        }
        total = rd_be32(p + 9);
        if (total == 0)
        {
            if (channel == 0)
            {
                ss->artwork_clear_at_us = local_ts;
                ss->artwork_clear_seq++;
            }
            return;
        }

        ss->artwork_inflight = 1;
        ss->artwork_channel = channel;
        ss->artwork_local_ts_us = local_ts;
        ss->artwork_total = total;
        ss->artwork_received = 0;
        ss->artwork_slot = -1;
        ss->artwork_drop = channel != 0 || total > SS_ART_MAX_IMAGE;
        if (!ss->artwork_drop)
        {
            ss->artwork_slot = artwork_buffer_claim(ss);
            if (ss->artwork_slot < 0)
                ss->artwork_drop = 1;
            else
                ss->artwork_buffers[ss->artwork_slot].epoch = ss->artwork_epoch;
        }
        if (ss->artwork_drop)
            log_printf("artwork: dropping channel %d image (%lu bytes)",
                       channel, (unsigned long)total);
        return;
    }

    if (len <= 1 || !ss->artwork_inflight ||
        ss->artwork_channel != channel)
    {
        fatal(ss, "Artwork part without matching announce");
        return;
    }
    u32 part_len = len - 1;
    if (ss->artwork_received > ss->artwork_total ||
        part_len > ss->artwork_total - ss->artwork_received)
    {
        fatal(ss, "Artwork part exceeds announced size");
        return;
    }
    if (!ss->artwork_drop && ss->artwork_slot >= 0)
        memcpy(ss->artwork_buffers[ss->artwork_slot].data +
                   ss->artwork_received,
               p + 1, part_len);
    ss->artwork_received += part_len;
    if (ss->artwork_received == ss->artwork_total)
    {
        if (!ss->artwork_drop && ss->artwork_slot >= 0)
        {
            sendspin_art_buffer_t *buffer = &ss->artwork_buffers[ss->artwork_slot];
            buffer->channel = channel;
            buffer->local_ts_us = ss->artwork_local_ts_us;
            buffer->len = ss->artwork_total;
            buffer->state = 2;
        }
        ss->artwork_inflight = 0;
        ss->artwork_slot = -1;
        ss->artwork_received = ss->artwork_total = 0;
        log_printf("artwork: channel %d transfer complete", channel);
    }
}

static void meta_from_json(sendspin_t *ss, const cJSON *m, meta_t *out)
{
    memset(out, 0, sizeof *out);
    snprintf(out->title, sizeof out->title, "%s", jstr(m, "title", ""));
    snprintf(out->artist, sizeof out->artist, "%s", jstr(m, "artist", ""));
    snprintf(out->album, sizeof out->album, "%s", jstr(m, "album", ""));
    out->year = jint(m, "year", 0);
    out->track = jint(m, "track", 0);
    if (!client_time_checked(&ss->tf, jnum(m, "timestamp", 0), &out->local_ts_us))
    {
        log_printf("metadata: ignored timestamp outside supported time range");
        return;
    }
    const cJSON *pr = cJSON_GetObjectItem(m, "progress");
    if (pr)
    {
        out->has_progress = 1;
        out->progress_ms = jnum(pr, "track_progress", 0);
        out->duration_ms = jnum(pr, "track_duration", 0);
        out->speed = jint(pr, "playback_speed", 1000);
        if (out->progress_ms < 0 || out->progress_ms > 604800000)
        {
            log_printf("metadata: progress outside supported range");
            out->progress_ms = 0;
        }
        if (out->duration_ms < 0 || out->duration_ms > 604800000)
        {
            log_printf("metadata: duration outside supported range");
            out->duration_ms = 0;
        }
        if (out->speed < 0 || out->speed > 10000)
        {
            log_printf("metadata: playback speed outside supported range");
            out->speed = 1000;
        }
    }
    out->valid = 1;
}

static void handle_server_state(sendspin_t *ss, const cJSON *p)
{
    const cJSON *controller = cJSON_GetObjectItem(p, "controller");
    if (ss->controller_role && cJSON_IsObject(controller))
    {
        static const char *names[] = {
            "play", "pause", "stop", "next", "previous", "volume", "mute",
            "repeat_off", "repeat_one", "repeat_all", "shuffle", "unshuffle",
            "switch", "seek", "seek_relative"};
        const cJSON *commands = cJSON_GetObjectItem(controller, "supported_commands");
        const cJSON *item;
        int supported = 0;
        if (cJSON_IsArray(commands))
        {
            cJSON_ArrayForEach(item, commands)
            {
                if (!cJSON_IsString(item))
                    continue;
                for (int i = 0; i < (int)ARRAY_SIZE(names); i++)
                    if (!strcmp(item->valuestring, names[i]))
                        supported |= 1u << i;
            }
        }
        s64 seek_max;
        if ((supported & SS_CTL_MASK(SS_CTL_SEEK)) &&
            (!jnum_read(controller, "seek_max_ms", &seek_max) || seek_max < 0))
        {
            supported &= ~SS_CTL_MASK(SS_CTL_SEEK);
            log_printf("controller: server advertised seek without a valid maximum");
        }
        else if (supported & SS_CTL_MASK(SS_CTL_SEEK))
        {
            ss->controller_seek_max_ms = seek_max;
        }
        int volume = jint(controller, "volume", ss->controller_volume);
        if (volume >= 0 && volume <= 100)
            ss->controller_volume = volume;
        else
            log_printf("controller: ignored out-of-range group volume");
        const cJSON *muted = cJSON_GetObjectItem(controller, "muted");
        if (cJSON_IsTrue(muted) || cJSON_IsFalse(muted))
            ss->controller_muted = cJSON_IsTrue(muted);
        const char *repeat = jstr(controller, "repeat", "");
        if (!strcmp(repeat, "off"))
            ss->controller_repeat = 0;
        else if (!strcmp(repeat, "one"))
            ss->controller_repeat = 1;
        else if (!strcmp(repeat, "all"))
            ss->controller_repeat = 2;
        const cJSON *shuffle = cJSON_GetObjectItem(controller, "shuffle");
        if (cJSON_IsTrue(shuffle) || cJSON_IsFalse(shuffle))
            ss->controller_shuffle = cJSON_IsTrue(shuffle);
        ss->controller_supported = supported;
        log_printf("controller: mask=%04x seek_max=%lld ms vol=%d mute=%d",
                   (unsigned)supported, (long long)ss->controller_seek_max_ms,
                   ss->controller_volume, ss->controller_muted);
    }
    const cJSON *m = cJSON_GetObjectItem(p, "metadata");
    if (!m)
        return;
    meta_t nm;
    meta_from_json(ss, m, &nm);
    if (!nm.valid)
        return; /* bad timestamp: keep the current metadata */
    s64 now = now_us();
    if (nm.local_ts_us > now + 20000)
    {
        ss->meta_pend = nm;
        log_printf("metadata: scheduled '%s' in %lld ms", nm.title,
                   (long long)((nm.local_ts_us - now) / 1000));
    }
    else
    {
        ss->meta_cur = nm;
        ss->meta_pend.valid = 0;
        ss->meta_seq++;
        log_printf("metadata: '%s' - '%s' [%s] dur=%lld ms speed=%d",
                   nm.title, nm.artist, nm.album, (long long)nm.duration_ms, nm.speed);
    }
}

static void handle_group_update(sendspin_t *ss, const cJSON *p)
{
    const char *st = jstr(p, "playback_state", "");
    if (st[0])
        snprintf(ss->playback_state, sizeof ss->playback_state, "%s", st);
    const char *gn = jstr(p, "group_name", "");
    if (gn[0])
        snprintf(ss->group_name, sizeof ss->group_name, "%s", gn);
    /* The spec wants a 43-char base64url group_id and says to close on anything
     * else. Music Assistant does not send that, and we never route on this
     * field, so log it and keep playing instead of dropping the session. */
    const char *gid = jstr(p, "group_id", "");
    log_printf("group: state=%s name=%s id=%.48s (%u chars)",
               ss->playback_state, ss->group_name, gid[0] ? gid : "-",
               (unsigned)strlen(gid));
}

s64 sendspin_position_ms(const sendspin_t *ss)
{
    if (!ss->meta_cur.valid || !ss->meta_cur.has_progress)
        return -1;
    s64 elapsed = now_us() - ss->meta_cur.local_ts_us;
    s64 pos = ss->meta_cur.progress_ms + elapsed * ss->meta_cur.speed / 1000000;
    if (pos < 0)
        pos = 0;
    if (ss->meta_cur.duration_ms > 0 && pos > ss->meta_cur.duration_ms)
        pos = ss->meta_cur.duration_ms;
    return pos;
}

static void handle_app(sendspin_t *ss, const u8 *buf, u32 len)
{
    cJSON *j = cJSON_ParseWithLength((const char *)buf, len);
    if (!j)
    {
        fatal(ss, "Bad application JSON (%lu bytes)", (unsigned long)len);
        return;
    }
    const char *type = jstr(j, "type", "");
    const cJSON *p = cJSON_GetObjectItem(j, "payload");
    cJSON *empty = NULL;
    if (!p)
    {
        empty = cJSON_CreateObject();
        p = empty;
    }
    if (ss->awaiting_activate && strcmp(type, "server/activate"))
    {
        fatal(ss, "Expected server/activate after key rotation, got %s", type);
        goto out;
    }

    if (!strcmp(type, "noise/handshake"))
    {
        noise_psk cands[ID_MAX_PAIRINGS + 2];
        int n = identity_candidates(ss->id, cands, ARRAY_SIZE(cands));
        char resp[160];
        noise_session ns;
        if (noise_responder(ss->id->priv, ss->server_pub, ss->sess.h, 32,
                            jstr(p, "data", ""), cands, n, 0, resp, sizeof resp, &ns) < 0)
        {
            fatal(ss, "Re-handshake failed");
            goto out;
        }
        cJSON *r = cJSON_CreateObject();
        cJSON_AddStringToObject(r, "data", resp);
        send_json(ss, "noise/handshake", r);
        ss->sess = ns;
        ss->pairing_index = 0; /* counts pairing activations since the last handshake */
        memcpy(ss->category, ns.category, 3);
        ss->category[2] = 0;
        ss->awaiting_activate = 1;
        set_status(ss, "Transport keys rotated (%s)", ss->category);
    }
    else if (!strcmp(type, "server/hello"))
    {
        snprintf(ss->server_name, sizeof ss->server_name, "%s",
                 jstr(p, "name", "Sendspin server"));
        if (!ss->sent_hello)
        {
            cJSON *h = cJSON_CreateObject();
            /* Identity is already bound by Noise, but client/hello lists
             * client_id as a field; send it so the envelope is complete. */
            cJSON_AddStringToObject(h, "client_id", ss->id->client_id);
            cJSON_AddStringToObject(h, "name", ss->name);
            cJSON *di = cJSON_AddObjectToObject(h, "device_info");
            cJSON_AddStringToObject(di, "product_name", "Nintendo Wii");
            cJSON_AddStringToObject(di, "manufacturer", "Nintendo");
            cJSON_AddStringToObject(di, "software_version", WIISPIN_VERSION);
            cJSON *roles = cJSON_AddArrayToObject(h, "supported_roles");
            cJSON_AddItemToArray(roles, cJSON_CreateString("player@v1"));
            cJSON_AddItemToArray(roles, cJSON_CreateString("metadata@v1"));
            cJSON_AddItemToArray(roles, cJSON_CreateString("visualizer@v1"));
            cJSON_AddItemToArray(roles, cJSON_CreateString("controller@v1"));
            cJSON_AddItemToArray(roles, cJSON_CreateString("artwork@v1"));
            cJSON *sup = cJSON_AddObjectToObject(h, "player@v1_support");
            cJSON *fmts = cJSON_AddArrayToObject(sup, "supported_formats");
            for (int ch = 2; ch >= 1; ch--)
            {
                cJSON *f = cJSON_CreateObject();
                cJSON_AddStringToObject(f, "codec", "pcm");
                cJSON_AddNumberToObject(f, "channels", ch);
                cJSON_AddNumberToObject(f, "sample_rate", 48000);
                cJSON_AddNumberToObject(f, "bit_depth", 16);
                cJSON_AddItemToArray(fmts, f);
            }
            cJSON_AddNumberToObject(sup, "buffer_capacity", advertised_capacity_bytes());
            cJSON *vsup = cJSON_AddObjectToObject(h, "visualizer@v1_support");
            cJSON_AddNumberToObject(vsup, "buffer_capacity", VIZ_BUF_CAP);
            cJSON *pm = cJSON_AddObjectToObject(h, "supported_pair_methods");
            cJSON_AddObjectToObject(pm, "pairing_psk");
            /* The TV is an out-channel, so offer the six-digit dynamic code too. */
            cJSON *dyn = cJSON_AddObjectToObject(pm, "dynamic_pairing_code");
            cJSON *oc = cJSON_AddArrayToObject(dyn, "out_channels");
            cJSON_AddItemToArray(oc, cJSON_CreateString("display"));
            cJSON *fm = cJSON_AddArrayToObject(dyn, "formats");
            cJSON_AddItemToArray(fm, cJSON_CreateString("digits"));
            cJSON *ua = cJSON_AddObjectToObject(h, "unpaired_access");
            cJSON_AddBoolToObject(ua, "enabled", ss->allow_unpaired);
            send_json(ss, "client/hello", h);
            log_printf("hello: buffer_capacity advertised %lu B of %lu B ring (%d%%)",
                       (unsigned long)advertised_capacity_bytes(),
                       (unsigned long)audio_capacity_bytes(),
                       AUDIO_ADVERTISE_PERCENT);
            ss->sent_hello = 1;
            set_status(ss, "Securely connected to %s", ss->server_name);
        }
    }
    else if (!strcmp(type, "server/activate"))
        handle_activate(ss, p);
    else if (!strcmp(type, "server/time"))
        handle_time(ss, p);
    else if (!strcmp(type, "stream/start"))
        handle_stream_start(ss, p);
    else if (!strcmp(type, "stream/clear"))
    {
        const cJSON *rl = cJSON_GetObjectItem(p, "roles");
        int do_player = !cJSON_IsArray(rl) || contains_str(rl, "player");
        int do_viz = !cJSON_IsArray(rl) || contains_str(rl, "visualizer");
        s64 from_ts = 0;
        int has_from = jnum_read(p, "from_timestamp", &from_ts);
        log_printf("stream/clear player=%d viz=%d%s", do_player, do_viz,
                   has_from ? " (from_timestamp)" : "");
        if (do_player)
        {
            audio_clear(from_ts, has_from);
            ss->last_ts = -1;
        }
        if (do_viz)
            viz_clear();
    }
    else if (!strcmp(type, "stream/end"))
    {
        const cJSON *rl = cJSON_GetObjectItem(p, "roles");
        int do_player = !cJSON_IsArray(rl) || contains_str(rl, "player");
        int do_viz = !cJSON_IsArray(rl) || contains_str(rl, "visualizer");
        log_printf("stream/end player=%d viz=%d", do_player, do_viz);
        if (do_player)
        {
            audio_end();
            ss->stream_active = 0;
        }
        if (do_viz)
            viz_stream_end();
        set_status(ss, "Stream ended");
    }
    else if (!strcmp(type, "server/state"))
        handle_server_state(ss, p);
    else if (!strcmp(type, "group/update"))
        handle_group_update(ss, p);
    else if (!strcmp(type, "server/pair-init"))
    {
        /* nonce_A is present in the first round only; absent on a retry. */
        const cJSON *na = cJSON_GetObjectItem(p, "nonce_A");
        pairing_on_server_init(&ss->pair, cJSON_IsString(na) ? na->valuestring : NULL);
    }
    else if (!strcmp(type, "server/pair-auth"))
        pairing_on_server_auth(&ss->pair, jstr(p, "pake_msg_1", ""));
    else if (!strcmp(type, "server/pair-confirm"))
        pairing_on_server_confirm(&ss->pair, jstr(p, "server_kc", ""));
    else if (!strcmp(type, "pair/abort"))
    {
        pairing_on_abort(&ss->pair, jstr(p, "reason", "no reason"));
        ss->pairing_pending = 0;
        ss->psk_staged = 0;
    }
    else if (!strcmp(type, "server/pair-finalize"))
    {
        if (ss->psk_staged)
        {
            identity_pair(ss->id, ss->server_id, ss->pending_psk);
            int saved = identity_save(ss->id);
            ss->psk_staged = 0;
            ss->pairing_pending = 0;
            pairing_on_finalize_ack(&ss->pair);
            if (saved < 0)
            {
                log_printf("pairing: identity.json write FAILED - will not survive reboot");
                set_status(ss, "Paired, but saving to SD failed");
            }
            else
            {
                log_printf("pairing: saved to identity.json (%d pairings)", ss->id->npairings);
                set_status(ss, "Paired with %s", ss->server_name);
            }
        }
    }
    else if (!strcmp(type, "server/unpair"))
    {
        identity_unpair(ss->id, ss->server_id);
        if (identity_save(ss->id) < 0)
        {
            log_printf("identity: failed to save server unpairing");
            set_status(ss, "Server unpaired, but local save failed");
        }
        else
        {
            set_status(ss, "Server removed the pairing");
        }
        /* Spec: remove the record, tell the server why, then close. */
        goodbye(ss, "unpaired");
        ss->stop_req = 1;
    }
    else if (!strcmp(type, "server/command"))
        handle_command(ss, p);
    else if (!strcmp(type, "server/goodbye"))
        fatal(ss, "Server ended session: %s", jstr(p, "reason", "?"));
    else
        log_printf("ignored app message: %s", type);
out:
    if (empty)
        cJSON_Delete(empty);
    cJSON_Delete(j);
}

static void dispatch(sendspin_t *ss, int type, const u8 *buf, u32 len)
{
    if (type == 0)
        handle_app(ss, buf, len);
    else if (type == 4)
        handle_audio(ss, buf, len);
    else if (type >= VIZ_T_LOUDNESS && type <= VIZ_T_PEAK)
        handle_viz(ss, type, buf, len);
    else if (type >= 8 && type <= 11)
        handle_artwork(ss, type, buf, len);
}

static void on_binary(void *ctx, const u8 *data, u32 len)
{
    sendspin_t *ss = ctx;
    if (!ss->transport_up)
    {
        fatal(ss, "Binary before handshake");
        return;
    }
    u8 type;
    int n = noise_open(&ss->sess.recv, data, len, ss->scratch, &type);
    if (n < 0)
    {
        fatal(ss, "Noise authentication failed (len=%lu)", (unsigned long)len);
        return;
    }
    if (ss->awaiting_activate && type != 0)
    {
        fatal(ss, "Expected activate after rotation");
        return;
    }
    if (type == 1)
    {
        if (n < 1)
        {
            fatal(ss, "Bad fragment");
            return;
        }
        u8 flags = ss->scratch[0];
        if (flags & 0xFC)
        {
            fatal(ss, "Reserved fragment bits");
            return;
        }
        /* "more" and "end" are mutually exclusive: a fragment cannot be
         * both the first and the last of a sequence. */
        if ((flags & 0x03) == 0x03)
        {
            fatal(ss, "Fragment has both more and end set");
            return;
        }
        if (flags & 2)
        {
            if (ss->frag_inflight || n < 2 || ss->scratch[1] == 1)
            {
                fatal(ss, "Bad first fragment");
                return;
            }
            ss->frag_type = ss->scratch[1];
            ss->frag_len = n - 2;
            memcpy(ss->frag, ss->scratch + 2, ss->frag_len);
            ss->frag_inflight = 1;
        }
        else
        {
            if (!ss->frag_inflight || ss->frag_len + (u32)n - 1 > sizeof ss->frag)
            {
                fatal(ss, "Bad continuation fragment");
                return;
            }
            memcpy(ss->frag + ss->frag_len, ss->scratch + 1, n - 1);
            ss->frag_len += n - 1;
        }
        if (flags & 1)
        {
            ss->frag_inflight = 0;
            dispatch(ss, ss->frag_type, ss->frag, ss->frag_len);
        }
    }
    else
    {
        if (ss->frag_inflight)
        {
            fatal(ss, "Non-fragment during reassembly");
            return;
        }
        dispatch(ss, type, ss->scratch, (u32)n);
    }
}

static void on_text(void *ctx, const char *msg, u32 len)
{
    sendspin_t *ss = ctx;
    (void)len;
    if (ss->transport_up)
    {
        fatal(ss, "Cleartext after transport began");
        return;
    }
    cJSON *j = cJSON_Parse(msg);
    if (!j)
    {
        fatal(ss, "Bad cleartext JSON");
        return;
    }
    const char *type = jstr(j, "type", "");
    const cJSON *p = cJSON_GetObjectItem(j, "payload");
    if (!strcmp(type, "server/init"))
    {
        if (!ss->client_init_raw || ss->server_init_raw || jnum(p, "version", -1) != 1)
        {
            fatal(ss, "Unexpected/unsupported server/init");
            cJSON_Delete(j);
            return;
        }
        snprintf(ss->server_id, sizeof ss->server_id, "%s", jstr(p, "server_id", ""));
        size_t n;
        if (b64url_decode(ss->server_id, ss->server_pub, 32, &n) < 0 || n != 32)
        {
            fatal(ss, "Bad server identity key");
            cJSON_Delete(j);
            return;
        }
        ss->server_init_raw = strdup(msg);
        log_printf("recv server/init, server_id=%s", ss->server_id);
    }
    else if (!strcmp(type, "noise/handshake") && ss->server_init_raw)
    {
        size_t cl = strlen(ss->client_init_raw), sl = strlen(ss->server_init_raw);
        u8 *prologue = malloc(cl + sl);
        if (!prologue)
        {
            fatal(ss, "Out of memory for prologue");
            cJSON_Delete(j);
            return;
        }
        memcpy(prologue, ss->client_init_raw, cl);
        memcpy(prologue + cl, ss->server_init_raw, sl);
        noise_psk cands[ID_MAX_PAIRINGS + 2];
        int nc = identity_candidates(ss->id, cands, ARRAY_SIZE(cands));
        char resp[160];
        noise_session ns;
        int rc = noise_responder(ss->id->priv, ss->server_pub, prologue, cl + sl,
                                 jstr(p, "data", ""), cands, nc, 1, resp, sizeof resp, &ns);
        free(prologue);
        if (rc < 0)
        {
            fatal(ss, "Noise handshake failed");
            cJSON_Delete(j);
            return;
        }
        cJSON *r = cJSON_CreateObject();
        cJSON_AddStringToObject(r, "data", resp);
        cJSON *env = cJSON_CreateObject();
        cJSON_AddStringToObject(env, "type", "noise/handshake");
        cJSON_AddItemToObject(env, "payload", r);
        char *txt = cJSON_PrintUnformatted(env);
        cJSON_Delete(env);
        ws_send_text(&ss->ws, txt);
        free(txt);
        ss->sess = ns;
        ss->transport_up = 1;
        memcpy(ss->category, ns.category, 3);
        ss->category[2] = 0;
        ss->state = SS_CONNECTED;
        tf_reset(&ss->tf);
        ss->clock_synced = 0;
        ss->clock_error_us = -1;
        ss->outstanding_tx = -1;
        ss->burst_n = 0;
        ss->have_best = 0;
        set_status(ss, "Encrypted transport established (%s%s)", ss->category,
                   ns.mismatch ? ", sentinel fallback" : "");
    }
    else if (!strcmp(type, "server/error"))
    {
        fatal(ss, "Server rejected init: %s", jstr(p, "reason", "unknown"));
    }
    else
        fatal(ss, "Unexpected cleartext message: %s", type);
    cJSON_Delete(j);
}

void *sendspin_thread(void *arg)
{
    sendspin_t *ss = arg;
    memset(&ss->ws, 0, sizeof ss->ws);
    ss->ws.fd = -1;
    ss->ws.on_text = on_text;
    ss->ws.on_binary = on_binary;
    ss->ws.ctx = ss;
    ss->ws.cancel = &ss->stop_req;
    LWP_MutexInit(&ss->ws.send_mu, false);
    ss->transport_up = ss->fatal = 0;
    ss->sent_hello = 0;
    ss->first_activation = 1;
    ss->awaiting_activate = 0;
    ss->stream_active = 0;
    ss->last_ts = -1;
    ss->pairing_pending = 0;
    ss->pairing_index = 0;
    ss->psk_staged = 0;
    ss->id_dirty = 0;
    ss->id_save_due_us = 0;
    ss->cmd_pair_open = 0;
    ss->cmd_pair_cancel = 0;
    ss->cmd_state_refresh = 0;
    pair_host_setup(ss);
    ss->frag_inflight = 0;
    ss->frag_len = 0;
    ss->outstanding_tx = -1;
    ss->next_burst_us = 0;
    ss->client_init_raw = ss->server_init_raw = NULL;
    ss->clock_synced = 0;
    ss->player_active = 0;
    ss->meta_active = 0;
    ss->viz_role = 0;
    ss->clock_needed = 0;
    ss->controller_role = 0;
    ss->controller_supported = 0;
    ss->artwork_role = 0;
    ss->artwork_epoch++;
    ss->artwork_cancel_seq++;
    ss->artwork_inflight = 0;
    ss->artwork_drop = 0;
    ss->artwork_slot = -1;
    ss->artwork_channel = 0;
    ss->artwork_total = ss->artwork_received = 0;
    ss->artwork_local_ts_us = 0;
    for (int i = 0; i < SS_ART_BUFFER_COUNT; i++)
        ss->artwork_buffers[i].state = 0;
    ss->controller_volume = -1;
    ss->controller_muted = 0;
    ss->controller_repeat = 0;
    ss->controller_shuffle = 0;
    ss->controller_seek_max_ms = -1;
    ss->rx_chunks = ss->drop_late = ss->drop_ahead = ss->drop_order = ss->drop_cap = 0;
    ss->cmd_volume = ss->cmd_mute = ss->cmd_delay = -1;
    ss->cmd_controller = 0;
    ss->cmd_controller_arg = 0;
    memset(&ss->meta_cur, 0, sizeof ss->meta_cur);
    memset(&ss->meta_pend, 0, sizeof ss->meta_pend);
    ss->meta_seq++;
    snprintf(ss->server_name, sizeof ss->server_name, "unknown");
    snprintf(ss->category, sizeof ss->category, "none");
    snprintf(ss->roles, sizeof ss->roles, "[]");
    snprintf(ss->playback_state, sizeof ss->playback_state, "idle");
    snprintf(ss->group_name, sizeof ss->group_name, "-");
    tf_reset(&ss->tf);
    viz_reset();
    log_printf("--- session start: %s (allow_unpaired=%d) ---", ss->url, ss->allow_unpaired);
    ss->state = SS_CONNECTING;
    set_status(ss, "Connecting to %s", ss->url);
    if (ws_connect(&ss->ws, ss->url) < 0)
    {
        set_status(ss, "Connection failed (check URL / Wi-Fi / server)");
        ss->state = SS_FAILED;
        ss->thread_done = 1;
        LWP_MutexDestroy(ss->ws.send_mu);
        log_flush();
        return NULL;
    }
    /* The stop flag only cancels connection setup; shutdown still needs to send
     * its protocol goodbye before the socket is closed. */
    ss->ws.cancel = NULL;
    log_printf("websocket upgrade OK");

    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "client_id", ss->id->client_id);
    cJSON_AddNumberToObject(p, "version", 1);
    cJSON_AddStringToObject(p, "suite", "25519_ChaChaPoly_SHA256");
    cJSON *env = cJSON_CreateObject();
    cJSON_AddStringToObject(env, "type", "client/init");
    cJSON_AddItemToObject(env, "payload", p);
    ss->client_init_raw = cJSON_PrintUnformatted(env);
    cJSON_Delete(env);
    ws_send_text(&ss->ws, ss->client_init_raw);
    ss->state = SS_HANDSHAKE;
    set_status(ss, "WebSocket connected; starting Noise handshake");
    /* Bring-up budget: first message to server/activate. A server that
     * accepts the socket but never activates must not hold the session
     * open forever; fatal() hands it to the normal reconnect policy. */
    s64 bringup_deadline_us = now_us() + 30000000;

    while (!ss->stop_req && !ss->fatal)
    {
        if (ws_poll(&ss->ws, 100) < 0)
        {
            log_printf("ws_poll: connection closed/error");
            break;
        }
        /* Consume operator commands only once the transport is up. Before
         * that they stay pending, so a press during the handshake is not
         * silently lost. start_session() clears them, so nothing stale
         * survives a reconnect. */
        if (ss->transport_up && ss->cmd_volume >= 0)
        {
            int v = ss->cmd_volume;
            ss->cmd_volume = -1;
            apply_volume(ss, v, "Wiimote");
        }
        if (ss->transport_up && ss->cmd_mute >= 0)
        {
            int m = ss->cmd_mute;
            ss->cmd_mute = -1;
            apply_mute(ss, m, "Wiimote");
        }
        if (ss->transport_up && ss->cmd_delay >= 0)
        {
            int d = ss->cmd_delay;
            ss->cmd_delay = -1;
            apply_output_delay(ss, d, "Wiimote");
        }
        if (ss->transport_up && ss->cmd_controller)
        {
            int command = ss->cmd_controller;
            int arg = ss->cmd_controller_arg;
            ss->cmd_controller = 0;
            send_controller_command(ss, command, arg);
        }
        if (ss->cmd_state_refresh)
        {
            ss->cmd_state_refresh = 0;
            if (ss->transport_up && ss->player_active)
                send_state(ss, ss->clock_synced);
        }
        if (ss->transport_up && ss->cmd_pair_open)
        {
            ss->cmd_pair_open = 0;
            pairing_open_window(&ss->pair);
        }
        if (ss->transport_up && ss->cmd_pair_cancel)
        {
            ss->cmd_pair_cancel = 0;
            pairing_cancel(&ss->pair);
        }
        if (ss->transport_up)
            pairing_tick(&ss->pair);
        if (ss->meta_pend.valid && now_us() >= ss->meta_pend.local_ts_us)
        {
            ss->meta_cur = ss->meta_pend;
            ss->meta_pend.valid = 0;
            ss->meta_seq++;
            log_printf("metadata: applied scheduled '%s'", ss->meta_cur.title);
        }
        s64 loop_now = now_us();
        if (ss->first_activation && loop_now > bringup_deadline_us)
        {
            fatal(ss, "Server did not activate within 30 s");
            break;
        }
        if (ss->clock_needed && ss->outstanding_tx >= 0 &&
            loop_now - ss->outstanding_tx > 2000000)
        {
            log_printf("clock: probe timed out, restarting burst");
            ss->outstanding_tx = -1;
            ss->next_burst_us = loop_now + 200000;
        }
        if (ss->clock_needed && ss->outstanding_tx < 0 &&
            loop_now >= ss->next_burst_us)
            start_burst(ss);
        if (ss->id_dirty && now_us() >= ss->id_save_due_us)
        {
            ss->id_dirty = 0;
            if (identity_save(ss->id) < 0)
                log_printf("identity: deferred save failed");
        }
        if (ss->pairing_pending && now_us() > ss->pairing_deadline)
        {
            cJSON *ab = cJSON_CreateObject();
            cJSON_AddStringToObject(ab, "reason", "attempt_timeout");
            send_json(ss, "pair/abort", ab);
            ss->pairing_pending = 0;
            ss->psk_staged = 0;
            set_status(ss, "Pairing attempt timed out");
        }
    }
    log_printf("session loop exit: stop=%d fatal=%d rx=%lu L=%lu A=%lu O=%lu C=%lu",
               ss->stop_req, ss->fatal, (unsigned long)ss->rx_chunks,
               (unsigned long)ss->drop_late, (unsigned long)ss->drop_ahead,
               (unsigned long)ss->drop_order, (unsigned long)ss->drop_cap);
    /* Tell the server why we're leaving before closing (spec: SHOULD on shutdown). */
    if (ss->transport_up && ss->stop_req && !ss->fatal)
    {
        int goodbye_rc = goodbye(ss, "shutdown");
        log_printf("protocol: shutdown goodbye %s",
                   goodbye_rc == 0 ? "sent" : "failed");
    }
    ws_close(&ss->ws);
    if (ss->id_dirty)
    {
        ss->id_dirty = 0;
        if (identity_save(ss->id) < 0)
            log_printf("identity: final save failed");
    }
    pairing_reset(&ss->pair);
    ss->psk_staged = 0;
    ss->pairing_pending = 0;
    audio_end();
    viz_stream_end();
    ss->stream_active = 0;
    ss->player_active = 0;
    ss->clock_synced = 0;
    ss->clock_needed = 0;
    ss->viz_role = 0;
    ss->controller_role = 0;
    ss->controller_supported = 0;
    ss->artwork_role = 0;
    ss->artwork_epoch++;
    ss->artwork_cancel_seq++;
    ss->artwork_inflight = 0;
    ss->artwork_slot = -1;
    for (int i = 0; i < SS_ART_BUFFER_COUNT; i++)
        if (ss->artwork_buffers[i].state != 3)
            ss->artwork_buffers[i].state = 0;
    free(ss->client_init_raw);
    free(ss->server_init_raw);
    ss->client_init_raw = ss->server_init_raw = NULL;
    if (!ss->fatal && !ss->stop_req)
        set_status(ss, "Disconnected");
    if (ss->stop_req)
        set_status(ss, "Disconnected by user");
    ss->state = ss->fatal ? SS_FAILED : SS_DONE;
    LWP_MutexDestroy(ss->ws.send_mu);
    ss->thread_done = 1;
    log_flush();
    return NULL;
}

int sendspin_art_take(sendspin_t *ss, int *slot, const u8 **data, u32 *len,
                      int *channel, s64 *local_ts_us)
{
    if (!ss || !slot || !data || !len || !channel || !local_ts_us ||
        !ss->artwork_role)
        return 0;
    for (int i = 0; i < SS_ART_BUFFER_COUNT; i++)
    {
        sendspin_art_buffer_t *buffer = &ss->artwork_buffers[i];
        if (buffer->state != 2)
            continue;
        if (buffer->epoch != ss->artwork_epoch || buffer->channel != 0)
        {
            buffer->state = 0;
            continue;
        }
        buffer->state = 3;
        *slot = i;
        *data = buffer->data;
        *len = buffer->len;
        *channel = buffer->channel;
        *local_ts_us = buffer->local_ts_us;
        return 1;
    }
    return 0;
}

void sendspin_art_release(sendspin_t *ss, int slot)
{
    if (!ss || slot < 0 || slot >= SS_ART_BUFFER_COUNT)
        return;
    if (ss->artwork_buffers[slot].state == 3)
        ss->artwork_buffers[slot].state = 0;
}