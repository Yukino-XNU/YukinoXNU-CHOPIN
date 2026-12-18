#include <dispatch/dispatch.h>
#include <stdint.h>
#include <stddef.h>

typedef void *xpc_object_t;
typedef xpc_object_t xpc_connection_t;
typedef const struct _xpc_type_s *xpc_type_t;
typedef void (^xpc_handler_t)(xpc_object_t);

extern const struct _xpc_type_s _xpc_type_connection;
extern const struct _xpc_type_s _xpc_type_dictionary;
extern const struct _xpc_type_s _xpc_type_error;
extern xpc_type_t xpc_get_type(xpc_object_t obj);
extern xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t q, uint64_t flags);
extern void xpc_connection_set_event_handler(xpc_connection_t conn, xpc_handler_t handler);
extern void xpc_connection_set_target_queue(xpc_connection_t conn, dispatch_queue_t q);
extern void xpc_connection_resume(xpc_connection_t conn);
extern void xpc_connection_cancel(xpc_connection_t conn);
extern void xpc_connection_send_message(xpc_connection_t conn, xpc_object_t msg);
extern xpc_object_t xpc_dictionary_create_reply(xpc_object_t orig);
extern void xpc_release(xpc_object_t obj);

static const char *kServices[] = {
    "com.apple.CellularPlanDaemon.xpc",
    "com.apple.aps.CommCenter",
    "com.apple.basebandd.xpc",
    "com.apple.commcenter.ari.rt.xpc",
    "com.apple.commcenter.atcs.xpc",
    "com.apple.commcenter.carrierspace.xpc",
    "com.apple.commcenter.coretelephony.xpc",
    "com.apple.commcenter.cupolicy.xpc",
    "com.apple.commcenter.mobile-helper-cbupdateservice",
    "com.apple.commcenter.xpc",
    "com.apple.ipTelephony",
    "com.apple.usernotifications.delegate.com.apple.SIMSetupUIService",
    NULL
};

int main(void) {
    dispatch_queue_t q = dispatch_queue_create("com.yukino.commcenter.stub", DISPATCH_QUEUE_SERIAL);
    for (int i = 0; kServices[i]; i++) {
        xpc_connection_t listener = xpc_connection_create_mach_service(kServices[i], q, 1ULL);
        if (!listener) continue;
        xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
            if (xpc_get_type(peer) == &_xpc_type_connection) {
                xpc_connection_set_target_queue(peer, q);
                xpc_connection_set_event_handler(peer, ^(xpc_object_t ev) {
                    xpc_type_t t = xpc_get_type(ev);
                    if (t == &_xpc_type_dictionary) {
                        xpc_object_t reply = xpc_dictionary_create_reply(ev);
                        if (reply) {
                            xpc_connection_send_message(peer, reply);
                            xpc_release(reply);
                        }
                    } else if (t == &_xpc_type_error) {
                        xpc_connection_cancel(peer);
                    }
                });
                xpc_connection_resume(peer);
            }
        });
        xpc_connection_resume(listener);
    }
    dispatch_main();
    return 0;
}
