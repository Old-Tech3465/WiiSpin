/* identity.h */
#ifndef IDENTITY_H
#define IDENTITY_H
#include "common.h"
#include "noise.h"
#define ID_MAX_PAIRINGS 5
#ifndef ID_PATH
#define ID_PATH "sd:/apps/WiiSpin/identity.json"
#endif
#ifndef ID_TMP_PATH
#define ID_TMP_PATH ID_PATH ".tmp"
#endif
#ifndef ID_BAK_PATH
#define ID_BAK_PATH ID_PATH ".bak"
#endif

typedef struct {
  u8 priv[32], pub[32];
  char client_id[44];
  u8 pairing_psk[32];
  int volume, muted, output_delay_ms;
  struct { char server_id[44]; u8 psk[32]; s64 paired_at; } pairings[ID_MAX_PAIRINGS];
  int npairings;
} identity_t;

int  identity_load(identity_t *id);          /* loads or creates+persists */
int  identity_save(const identity_t *id);
void identity_token(const identity_t *id, char out[112]);
int  identity_pair(identity_t *id, const char *server_id, const u8 psk[32]);
int  identity_unpair(identity_t *id, const char *server_id);
int  identity_candidates(const identity_t *id, noise_psk *out, int max);
#endif