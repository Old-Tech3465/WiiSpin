/* timefilter.h */
#ifndef TIMEFILTER_H
#define TIMEFILTER_H
#include "common.h"
typedef struct {
  int count; s64 last_update_us;
  double offset, drift, off_cov, off_drift_cov, drift_cov;
  int use_drift;
} timefilter_t;
void tf_reset(timefilter_t *f);
int  tf_update(timefilter_t *f, s64 meas_us, s64 max_err_us, s64 t_us);
s64  tf_client_time(timefilter_t *f, s64 server_us);
s64  tf_offset_us(timefilter_t *f);
s64  tf_drift_ppm(timefilter_t *f);
s64  tf_error_us(timefilter_t *f);
#endif