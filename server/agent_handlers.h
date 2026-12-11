#ifndef MYRIEYE_SERVER_AGENT_HANDLERS_H
#define MYRIEYE_SERVER_AGENT_HANDLERS_H

#include <stddef.h>

#include "myrieye/dispatch.h"

/* Opcode → handler for frames from agents. ctx is the struct wconn. Return -1 to close. */
extern const struct my_handler agent_handlers[];
extern const size_t agent_handlers_len;

#endif
