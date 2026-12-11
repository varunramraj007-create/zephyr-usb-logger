/*
 * session.h - one streaming run (record, live or bench): configure the
 * device, stream until time is up or Ctrl+C, stop cleanly, print a summary.
 */
#ifndef SESSION_H
#define SESSION_H

#include "cli.h"
#include "transport.h"

/* Exit codes shared with main.c. */
#define SCOPE_EXIT_OK        0
#define SCOPE_EXIT_ERROR     1
#define SCOPE_EXIT_DATA_LOSS 2  /* bench: something was lost */
#define SCOPE_EXIT_USAGE     64 /* sysexits EX_USAGE */
#define SCOPE_EXIT_NO_DEVICE 69 /* sysexits EX_UNAVAILABLE */

/* Returns one of the SCOPE_EXIT_* codes. */
int scope_session_run(struct scope_transport *t, const struct scope_options *o);

#endif /* SESSION_H */
