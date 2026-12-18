/* SPDX-License-Identifier: MIT
 * Minimal com.apple.BlueTool XPC responder for Chopin (MT6893 / MT6635).
 */
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void *xpc_object_t;
typedef xpc_object_t xpc_connection_t;
typedef const struct _xpc_type_s *xpc_type_t;
typedef void (^xpc_handler_t)(xpc_object_t object);

#define XPC_CONNECTION_MACH_SERVICE_LISTENER (1ULL << 0)

extern const struct _xpc_type_s _xpc_type_connection;
extern const struct _xpc_type_s _xpc_type_dictionary;
extern const struct _xpc_type_s _xpc_type_error;
extern struct _xpc_dictionary_s _xpc_error_connection_invalid;

#define XPC_TYPE_CONNECTION (&_xpc_type_connection)
#define XPC_TYPE_DICTIONARY (&_xpc_type_dictionary)
#define XPC_TYPE_ERROR (&_xpc_type_error)
#define XPC_ERROR_CONNECTION_INVALID ((xpc_object_t)&_xpc_error_connection_invalid)

extern xpc_type_t xpc_get_type(xpc_object_t object);
extern char *xpc_copy_description(xpc_object_t object);
extern void xpc_release(xpc_object_t object);
extern xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t targetq, uint64_t flags);
extern void xpc_connection_set_event_handler(xpc_connection_t connection, xpc_handler_t handler);
extern void xpc_connection_resume(xpc_connection_t connection);
extern void xpc_connection_cancel(xpc_connection_t connection);
extern void xpc_connection_send_message(xpc_connection_t connection, xpc_object_t message);
extern xpc_object_t xpc_dictionary_create_reply(xpc_object_t original);
extern void xpc_dictionary_set_int64(xpc_object_t xdict, const char *key, int64_t value);
extern void xpc_dictionary_set_string(xpc_object_t xdict, const char *key, const char *string);

static int console_fd = -1;

static void log_line(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
    (void)write(STDERR_FILENO, buf, len);
    if (console_fd >= 0) (void)write(console_fd, buf, len);
}

static void handle_peer(xpc_connection_t peer)
{
    xpc_connection_set_event_handler(peer, ^(xpc_object_t event) {
        xpc_type_t type = xpc_get_type(event);
        if (type == XPC_TYPE_DICTIONARY) {
            char *desc = xpc_copy_description(event);
            log_line("ChopinBlueTool: req=%s\n", desc ? desc : "(null)");
            if (desc) free(desc);

            xpc_object_t reply = xpc_dictionary_create_reply(event);
            if (reply) {
                xpc_dictionary_set_int64(reply, "result", 0);
                xpc_dictionary_set_int64(reply, "manufacturer", 70);
                xpc_dictionary_set_string(reply, "firmware", "mt6635");
                xpc_dictionary_set_string(reply, "output", "");
                xpc_connection_send_message(peer, reply);
                xpc_release(reply);
                log_line("ChopinBlueTool: replied result=0 mfg=70 fw=mt6635\n");
            }
        } else if (type == XPC_TYPE_ERROR) {
            if (event == XPC_ERROR_CONNECTION_INVALID) {
                xpc_connection_cancel(peer);
            }
        }
    });
    xpc_connection_resume(peer);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    console_fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);
    log_line("ChopinBlueTool: starting pid=%d uid=%u\n", getpid(), (unsigned)getuid());

    xpc_connection_t listener = xpc_connection_create_mach_service(
        "com.apple.BlueTool",
        dispatch_get_main_queue(),
        XPC_CONNECTION_MACH_SERVICE_LISTENER);
    if (!listener) {
        log_line("ChopinBlueTool: failed to create com.apple.BlueTool listener\n");
        return 1;
    }

    xpc_connection_set_event_handler(listener, ^(xpc_object_t event) {
        if (xpc_get_type(event) == XPC_TYPE_CONNECTION) {
            log_line("ChopinBlueTool: peer connected\n");
            handle_peer((xpc_connection_t)event);
        }
    });
    xpc_connection_resume(listener);
    log_line("ChopinBlueTool: listening on com.apple.BlueTool\n");
    dispatch_main();
    return 0;
}
