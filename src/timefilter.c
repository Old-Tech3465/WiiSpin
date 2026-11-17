/* timefilter.c */
#include "timefilter.h"
#include <math.h>

#define DRIFT_PROCESS_VAR   1e-22
#define FORGET_FACTOR       4.0
#define FORGET_CUTOFF       3.0
#define MIN_SAMPLES_FORGET  100
#define DRIFT_SIGNIF_SQ     4.0
#define MAX_ERROR_SCALE     0.5

void tf_reset(timefilter_t *f) { memset(f, 0, sizeof *f); }

int tf_update(timefilter_t *f, s64 meas, s64 maxerr, s64 t) {
  if (t <= f->last_update_us || maxerr <= 0) return 0;
  double dt = (double)(t - f->last_update_us), dt2 = dt * dt;
  f->last_update_us = t;
  double sd = maxerr * MAX_ERROR_SCALE, mv = sd * sd;

  if (f->count == 0) {
    f->count = 1; f->offset = (double)meas; f->off_cov = mv; f->drift = 0; return 1;
  }
  if (f->count == 1) {
    f->count = 2;
    f->drift = ((double)meas - f->offset) / dt;
    f->offset = (double)meas;
    f->drift_cov = (f->off_cov + mv) / dt2;
    f->off_cov = mv;
    return 1;
  }
  double pred = f->offset + f->drift * dt;
  double ndc = f->drift_cov + dt * DRIFT_PROCESS_VAR;
  double nodc = f->off_drift_cov + f->drift_cov * dt;
  double noc = f->off_cov + 2 * f->off_drift_cov * dt + f->drift_cov * dt2;
  double resid = (double)meas - pred;
  if (f->count < MIN_SAMPLES_FORGET) f->count++;
  else if (fabs(resid) > maxerr * FORGET_CUTOFF) {
    ndc *= FORGET_FACTOR; nodc *= FORGET_FACTOR; noc *= FORGET_FACTOR;
  }
  double unc = 1.0 / (noc + mv);
  double og = noc * unc, dg = nodc * unc;
  f->offset = pred + og * resid;
  f->drift += dg * resid;
  f->drift_cov = ndc - dg * nodc;
  f->off_drift_cov = nodc - dg * noc;
  f->off_cov = noc - og * noc;
  f->use_drift = f->drift * f->drift > DRIFT_SIGNIF_SQ * f->drift_cov;
  return 1;
}

s64 tf_client_time(timefilter_t *f, s64 server_us) {
  double d = f->use_drift ? f->drift : 0;
  return (s64)llround(((double)server_us - f->offset + d * (double)f->last_update_us) / (1.0 + d));
}
s64 tf_offset_us(timefilter_t *f)  { return (s64)llround(f->offset); }
s64 tf_drift_ppm(timefilter_t *f)  { return (s64)llround(f->drift * 1e6); }
s64 tf_error_us(timefilter_t *f)   { return f->count ? (s64)llround(sqrt(f->off_cov)) : -1; }