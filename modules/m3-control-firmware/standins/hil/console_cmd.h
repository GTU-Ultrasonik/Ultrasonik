/* The text side of m3_console: a typed line -> command JSON, a status or ack -> one line. */
#ifndef CONSOLE_CMD_H
#define CONSOLE_CMD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CONSOLE_HELP "commands: reset | start | stop | mode hold|wave|game | set <param> <value> | quit"

/* Length of the command message, 0 when the line is not a command. A value that is not a number
 * is sent as text: the board answers with its own reason. */
size_t console_command(const char *line, uint32_t session, uint32_t t_ms, uint32_t request_id, char *out, size_t cap);
/* s is the message as received, NUL-terminated. */
void console_status_line(const char *s, size_t n, unsigned per_s, char *out, size_t cap);
void console_ack_line(const char *s, size_t n, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
