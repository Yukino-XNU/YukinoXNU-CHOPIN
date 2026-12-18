#include <lk/xnu_payload.h>

extern unsigned char __xnu_payload_start[] __attribute__((visibility("hidden")));
extern unsigned char __xnu_payload_end[] __attribute__((visibility("hidden")));

struct lk_memory_range lk_xnu_embedded_payload(void)
{
    lk_uptr begin = (lk_uptr)__xnu_payload_start, end = (lk_uptr)__xnu_payload_end;
    return end > begin ? (struct lk_memory_range){begin, end - begin} :
                        (struct lk_memory_range){0};
}
