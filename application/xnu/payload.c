#include <lk/xnu_payload.h>
#include <lk/xnu_abi.h>
#include <lk/xnu.h>
#include <lk/endian.h>
#include <lk/memory.h>

static int part(lk_u64 offset, lk_u64 size, lk_u64 limit)
{
    return offset >= LK_XNU_PAYLOAD_HEADER && !(offset & 15) && offset <= limit && size <= limit - offset;
}

int lk_xnu_payload_open(const void *data, lk_u64 size, struct lk_xnu_payload *payload)
{
    if (!payload) return LK_XNU_INVALID;
    memset(payload, 0, sizeof(*payload));
    if (!data || size < 4 || size > LK_XNU_MAX_IMAGE + LK_XNU_MAX_RAMDISK + 4096) return LK_XNU_INVALID;
    const unsigned char *p = data;
    if (lk_read_le32(p) == 0xfeedfacf) {
        if (size > LK_XNU_MAX_IMAGE) return LK_XNU_INVALID;
        *payload = (struct lk_xnu_payload){.kernel = data, .kernel_size = size,
                                         .command_line = "-v keepsyms=1"};
        return 0;
    }
    static const unsigned char magic[] = "YUKXNU01";
    if (size < LK_XNU_PAYLOAD_HEADER) return LK_XNU_UNSUPPORTED;
    for (lk_u32 i = 0; i < 8; ++i) if (p[i] != magic[i]) return LK_XNU_UNSUPPORTED;
    if (lk_read_le32(p + 8) != 1 || lk_read_le32(p + 12) != LK_XNU_PAYLOAD_HEADER ||
        lk_read_le64(p + 16) != size || lk_read_le64(p + 72) || lk_read_le64(p + 80) || lk_read_le64(p + 88))
        return LK_XNU_UNSUPPORTED;
    lk_u64 offsets[3] = {lk_read_le64(p + 24), lk_read_le64(p + 40), lk_read_le64(p + 56)};
    lk_u64 sizes[3] = {lk_read_le64(p + 32), lk_read_le64(p + 48), lk_read_le64(p + 64)};
    if (sizes[0] < 32 || sizes[0] > LK_XNU_MAX_IMAGE || sizes[1] > LK_XNU_MAX_RAMDISK ||
        !sizes[2] || sizes[2] > LK_XNU_COMMAND_LINE_SIZE || (!sizes[1] && offsets[1])) return LK_XNU_INVALID;
    for (lk_u32 i = 0; i < 3; ++i) {
        if (!sizes[i]) continue;
        if (!part(offsets[i], sizes[i], size)) return LK_XNU_INVALID;
        for (lk_u32 j = 0; j < i; ++j)
            if (sizes[j] && offsets[i] < offsets[j] + sizes[j] && offsets[j] < offsets[i] + sizes[i])
                return LK_XNU_INVALID;
    }
    const char *command = (const char *)p + offsets[2];
    if (command[sizes[2] - 1]) return LK_XNU_INVALID;
    for (lk_u64 i = 0; i + 1 < sizes[2]; ++i)
        if ((unsigned char)command[i] < 32 || (unsigned char)command[i] > 126) return LK_XNU_INVALID;
    *payload = (struct lk_xnu_payload){p + offsets[0], sizes[1] ? p + offsets[1] : 0,
                                      sizes[0], sizes[1], command};
    return 0;
}
