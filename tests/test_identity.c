#include "identity.h"
#include "b64.h"
#include "crypto.h"

static int checks, failures;

static void check(int ok, const char *name) {
  checks++;
  if (ok) printf("ok %d - %s\n", checks, name);
  else { printf("not ok %d - %s\n", checks, name); failures++; }
}

static int copy_file(const char *src, const char *dst) {
  FILE *in = fopen(src, "rb");
  if (!in) return -1;
  FILE *out = fopen(dst, "wb");
  if (!out) { fclose(in); return -1; }
  char buf[512];
  size_t n;
  int ok = 1;
  while ((n = fread(buf, 1, sizeof buf, in)) != 0)
    if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
  if (ferror(in)) ok = 0;
  if (fclose(in) != 0) ok = 0;
  if (fclose(out) != 0) ok = 0;
  return ok ? 0 : -1;
}

int main(void) {
  identity_t id, loaded;
  u8 psk[32];
  memset(psk, 0xA5, sizeof psk);
  rand_init();

  check(identity_load(&id) == 0, "fresh identity is created and persisted");
  id.volume = 73;
  id.muted = 1;
  id.output_delay_ms = 210;
  check(identity_pair(&id, id.client_id, psk) == 0,
        "pairing can be added to identity");
  check(identity_save(&id) == 0, "identity is saved");
  check(copy_file(ID_PATH, ID_BAK_PATH) == 0,
        "saved identity copied to recovery backup");

  FILE *f = fopen(ID_PATH, "wb");
  check(f != NULL, "primary identity can be replaced for recovery test");
  if (f) {
    fputs("{broken", f);
    check(fclose(f) == 0, "corrupt primary fixture written");
  }
  check(identity_load(&loaded) == 0, "corrupt primary recovers from backup");
  check(loaded.volume == 73 && loaded.muted == 1 &&
        loaded.output_delay_ms == 210 && loaded.npairings == 1 &&
        !memcmp(loaded.pairings[0].psk, psk, sizeof psk),
        "backup restores player settings and long-term pairing");

  u8 raw_key[32] = {0};
  char key_b64[48], psk_b64[48];
  b64url_encode(raw_key, sizeof raw_key, key_b64);
  b64url_encode(psk, sizeof psk, psk_b64);
  f = fopen(ID_PATH, "wb");
  check(f != NULL, "numeric-boundary fixture can be opened");
  if (f) {
    fprintf(f,
      "{\"client_private_key\":\"%s\",\"pairing_psk\":\"%s\","
      "\"player_volume\":1e20,\"player_muted\":false,"
      "\"output_delay_ms\":-1e20,\"long_term_pairings\":[{"
      "\"server_id\":\"%s\",\"psk\":\"%s\",\"paired_at\":1e20}]}",
      key_b64, psk_b64, loaded.client_id, psk_b64);
    check(fclose(f) == 0, "numeric-boundary fixture written");
  }
  check(identity_load(&loaded) == 0, "out-of-range persisted numbers do not break load");
  check(loaded.volume == 100 && loaded.output_delay_ms == 0 &&
        loaded.npairings == 1 && loaded.pairings[0].paired_at == 0,
        "out-of-range settings and timestamps use safe defaults");

  printf("\n%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
