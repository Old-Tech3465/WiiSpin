/* identity.c */
#include "identity.h"
#include "crypto.h"
#include "b64.h"
#include "monocypher.h"
#include "cJSON.h"
#include <time.h>

static char *read_file(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  if (n < 0 || n > 65536) { fclose(f); return NULL; }
  char *buf = malloc(n + 1);
  if (buf && fread(buf, 1, n, f) != (size_t)n) { free(buf); buf = NULL; }
  fclose(f);
  if (buf) buf[n] = 0;
  return buf;
}

int identity_save(const identity_t *id) {
  cJSON *j = cJSON_CreateObject();
  char b64[64];
  b64url_encode(id->priv, 32, b64); cJSON_AddStringToObject(j, "client_private_key", b64);
  b64url_encode(id->pairing_psk, 32, b64); cJSON_AddStringToObject(j, "pairing_psk", b64);
  cJSON_AddNumberToObject(j, "player_volume", id->volume);
  cJSON_AddBoolToObject(j, "player_muted", id->muted);
  cJSON_AddNumberToObject(j, "output_delay_ms", id->output_delay_ms);
  cJSON *arr = cJSON_AddArrayToObject(j, "long_term_pairings");
  for (int i = 0; i < id->npairings; i++) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "server_id", id->pairings[i].server_id);
    b64url_encode(id->pairings[i].psk, 32, b64);
    cJSON_AddStringToObject(r, "psk", b64);
    cJSON_AddNumberToObject(r, "paired_at", (double)id->pairings[i].paired_at);
    cJSON_AddItemToArray(arr, r);
  }
  char *txt = cJSON_PrintUnformatted(j);
  cJSON_Delete(j);
  if (!txt) return -1;
  FILE *f = fopen(ID_PATH, "wb");
  int ok = f && fputs(txt, f) >= 0;
  if (f) fclose(f);
  free(txt);
  return ok ? 0 : -1;
}

int identity_load(identity_t *id) {
  memset(id, 0, sizeof *id);
  id->volume = 100; id->muted = 0; id->output_delay_ms = 0;
  char *txt = read_file(ID_PATH);
  int fresh = 0;
  if (txt) {
    cJSON *j = cJSON_Parse(txt); free(txt);
    if (!j) return -1;
    size_t n;
    const cJSON *k = cJSON_GetObjectItem(j, "client_private_key");
    const cJSON *p = cJSON_GetObjectItem(j, "pairing_psk");
    if (!cJSON_IsString(k) || !cJSON_IsString(p) ||
        b64url_decode(k->valuestring, id->priv, 32, &n) < 0 || n != 32 ||
        b64url_decode(p->valuestring, id->pairing_psk, 32, &n) < 0 || n != 32) {
      cJSON_Delete(j); return -1;
    }
    /* Guard against missing/non-numeric fields: cJSON_GetNumberValue returns
     * NaN for those, and casting NaN to an integer is undefined behaviour. */
    const cJSON *jv = cJSON_GetObjectItem(j, "player_volume");
    id->volume = cJSON_IsNumber(jv) ? (int)jv->valuedouble : 100;
    if (id->volume < 0 || id->volume > 100) id->volume = 100;
    id->muted = cJSON_IsTrue(cJSON_GetObjectItem(j, "player_muted"));
    const cJSON *jd = cJSON_GetObjectItem(j, "output_delay_ms");
    id->output_delay_ms = cJSON_IsNumber(jd) ? (int)jd->valuedouble : 0;
    if (id->output_delay_ms < 0 || id->output_delay_ms > 5000) id->output_delay_ms = 0;
    const cJSON *arr = cJSON_GetObjectItem(j, "long_term_pairings");
    if (cJSON_IsArray(arr)) {
      const cJSON *r;
      cJSON_ArrayForEach(r, arr) {
        if (id->npairings >= ID_MAX_PAIRINGS) break;
        const cJSON *sid = cJSON_GetObjectItem(r, "server_id");
        const cJSON *psk = cJSON_GetObjectItem(r, "psk");
        u8 tmp[32]; size_t tl;
        if (!cJSON_IsString(sid) || !cJSON_IsString(psk) ||
            strlen(sid->valuestring) > 43 ||
            b64url_decode(psk->valuestring, tmp, 32, &tl) < 0 || tl != 32) continue;
        strcpy(id->pairings[id->npairings].server_id, sid->valuestring);
        memcpy(id->pairings[id->npairings].psk, tmp, 32);
        const cJSON *jpa = cJSON_GetObjectItem(r, "paired_at");
        id->pairings[id->npairings].paired_at =
            cJSON_IsNumber(jpa) ? (s64)jpa->valuedouble : 0;
        id->npairings++;
      }
    }
    cJSON_Delete(j);
  } else {
    fresh = 1;
    rand_bytes(id->priv, 32);
    rand_bytes(id->pairing_psk, 32);
  }
  crypto_x25519_public_key(id->pub, id->priv);
  b64url_encode(id->pub, 32, id->client_id);
  if (fresh && identity_save(id) < 0) return -1;
  return 0;
}

void identity_token(const identity_t *id, char out[112]) {
  static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
  u8 raw[64]; memcpy(raw, id->pub, 32); memcpy(raw + 32, id->pairing_psk, 32);
  memcpy(out, "SP:0", 4);
  int buf = 0, bits = 0; size_t o = 4;
  for (int i = 0; i < 64; i++) {
    buf = (buf << 8) | raw[i]; bits += 8;
    while (bits >= 5) {
      char s = A[(buf >> (bits - 5)) & 31];
      out[o++] = (s == '2') ? '9' : s;      /* spec: transliterate 2 -> 9 (QR alphanumeric set) */
      bits -= 5;
    }
    buf &= bits ? (1 << bits) - 1 : 0;
  }
  if (bits) { char s = A[(buf << (5 - bits)) & 31]; out[o++] = (s == '2') ? '9' : s; }
  out[o] = 0;
}

int identity_pair(identity_t *id, const char *server_id, const u8 psk[32]) {
  int oldest = -1; s64 oldest_t = INT64_MAX;
  for (int i = 0; i < id->npairings; i++) {
    if (!strcmp(id->pairings[i].server_id, server_id)) {
      memcpy(id->pairings[i].psk, psk, 32);
      id->pairings[i].paired_at = time(NULL);
      return 0;
    }
    if (id->pairings[i].paired_at < oldest_t) { oldest_t = id->pairings[i].paired_at; oldest = i; }
  }
  int slot;
  if (id->npairings < ID_MAX_PAIRINGS) slot = id->npairings++;
  else { slot = oldest; memmove(&id->pairings[slot], &id->pairings[slot+1],
            (id->npairings - slot - 1) * sizeof id->pairings[0]); slot = id->npairings - 1; }
  strcpy(id->pairings[slot].server_id, server_id);
  memcpy(id->pairings[slot].psk, psk, 32);
  id->pairings[slot].paired_at = time(NULL);
  return 0;
}

int identity_unpair(identity_t *id, const char *server_id) {
  for (int i = 0; i < id->npairings; i++) {
    if (!strcmp(id->pairings[i].server_id, server_id)) {
      memmove(&id->pairings[i], &id->pairings[i+1],
              (id->npairings - i - 1) * sizeof id->pairings[0]);
      id->npairings--;
      return 0;
    }
  }
  return 0;
}

int identity_candidates(const identity_t *id, noise_psk *out, int max) {
  int n = 0;
  if (n < max) { memcpy(out[n].category, "sn", 3); memcpy(out[n].psk, SENTINEL_PSK, 32);
                 out[n].server_id[0] = 0; n++; }
  if (n < max) { memcpy(out[n].category, "pr", 3); memcpy(out[n].psk, id->pairing_psk, 32);
                 out[n].server_id[0] = 0; n++; }
  for (int i = 0; i < id->npairings && n < max; i++, n++) {
    memcpy(out[n].category, "lt", 3);
    memcpy(out[n].psk, id->pairings[i].psk, 32);
    strcpy(out[n].server_id, id->pairings[i].server_id);
  }
  return n;
}