#include <lk/pmif.h>

static int wait_state(struct lk_pmif *b, lk_u32 state)
{
    lk_u64 start = b->ticks(b->context);
    /* A second bound covers a stalled counter in a failed firmware handoff. */
    for (lk_u32 n = 0; n < 100000; ++n) {
        if (b->read32(b->context, b->channel + 0x28, &b->status)) return -1;
        if (((b->status >> 1) & 7) == state) return 0;
        if (b->ticks(b->context) - start >= b->timeout) break;
    }
    return -1;
}

int lk_pmif_read8(struct lk_pmif *b, lk_u32 slave, lk_u32 address, unsigned char *value)
{
    if (!b || !value || !b->read32 || !b->write32 || !b->ticks || !b->timeout ||
        (b->channel & 3) || b->channel > 0xffff - 0x28 || slave > 15 || address > 0xffff) return -1;
    if (b->failed) return -1;
    b->stage = 1;
    if (wait_state(b, 0)) goto failed;
    b->stage = 2;
    /* Extended-long read, byte count minus one=0, write-enable bit 29=0. */
    if (b->write32(b->context, b->channel, (3U << 30) | (slave << 24) | address)) goto failed;
    b->stage = 3;
    if (wait_state(b, 6)) goto failed;
    lk_u32 data;
    b->stage = 4;
    if (b->read32(b->context, b->channel + 0x14, &data)) goto failed;
    b->stage = 5;
    if (b->write32(b->context, b->channel + 0x24, 1)) goto failed;
    b->stage = 6;
    if (wait_state(b, 0)) goto failed;
    *value = (unsigned char)data;
    b->stage = 0;
    return 0;
failed:
    /* Never submit further commands after an uncertain transaction. */
    b->failed = 1;
    return -1;
}

int lk_pmif_write8(struct lk_pmif *b,lk_u32 slave,lk_u32 address,unsigned char value)
{
    if(!b || !b->read32 || !b->write32 || !b->ticks || !b->timeout ||
       (b->channel&3) || b->channel>0xffff-0x28 || slave>15 || address>0xffff || b->failed)return -1;
    b->stage=20;
    if(wait_state(b,0))goto failed_write;
    b->stage=21;
    if(b->write32(b->context,b->channel+4,value) ||
       b->write32(b->context,b->channel,(3U<<30)|(1U<<29)|(slave<<24)|address))goto failed_write;
    b->stage=22;
    if(wait_state(b,0))goto failed_write;
    b->stage=0;return 0;
failed_write:
    b->failed=1;return -1;
}
