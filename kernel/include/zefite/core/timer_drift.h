#ifndef ZEFITE_CORE_TIMER_DRIFT_H
#define ZEFITE_CORE_TIMER_DRIFT_H

/* Sustained timer-accuracy probe (IR04). Compiled in only when
   ZEFITE_TIMER_DRIFT_SELFTEST is defined; the production image never
   registers it. Registers a one-per-second serial emitter whose uptime
   values are derived from the programmed PIT rate, so a boot harness can
   compare guest elapsed time against an independent wall-clock reference. */

void timer_drift_probe_start(void);

#endif /* ZEFITE_CORE_TIMER_DRIFT_H */
