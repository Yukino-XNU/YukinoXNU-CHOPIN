#include <platform/wdt_renew.h>

static int renew_read(struct lk_wdt_renew *r, lk_u32 off, lk_u32 *v)
{
    if (!r->io || !r->io->read32) return LK_WDT_RENEW_ERR_READ;
    return r->io->read32(r->io->context, r->base + off, v) ? LK_WDT_RENEW_ERR_READ : 0;
}

static int renew_write(struct lk_wdt_renew *r, lk_u32 off, lk_u32 v)
{
    if (!r->io || !r->io->write32) return LK_WDT_RENEW_ERR_WRITE;
    return r->io->write32(r->io->context, r->base + off, v) ? LK_WDT_RENEW_ERR_WRITE : 0;
}

int lk_wdt_renew_init(struct lk_wdt_renew *r, const struct lk_wdt_renew_io *io,
                      lk_u64 base, lk_u64 frequency, lk_u64 now,
                      lk_u32 interval_s, lk_u32 max_kicks, lk_u32 budget_s)
{
    if (!r) return LK_WDT_RENEW_ERR_ARG;
    *r = (struct lk_wdt_renew){0};
    r->state = LK_WDT_RENEW_OFF;
    r->last_error = 0;
    r->io = io; r->base = base; r->frequency = frequency; r->start = now;
    r->interval = interval_s; r->max_kicks = max_kicks; r->budget_s = budget_s;
    r->deadline = now + (lk_u64)budget_s * frequency;
    r->next_kick = now + (lk_u64)interval_s * frequency;
    if (!io || !io->read32 || !io->write32 || base != LK_WDT_RENEW_BASE ||
        (base & 3) || !frequency || !interval_s || interval_s > 31 ||
        !max_kicks || max_kicks > LK_WDT_RENEW_MAX_KICKS ||
        !budget_s || budget_s > LK_WDT_RENEW_MAX_BUDGET) {
        r->state = LK_WDT_RENEW_REFUSED; r->last_error = LK_WDT_RENEW_ERR_CONFIG;
        return r->last_error;
    }
    return 0;
}

static int renew_probe(struct lk_wdt_renew *r)
{
    int rc;
    if ((rc = renew_read(r, LK_WDT_RENEW_MODE, &r->mode))) return rc;
    if ((rc = renew_read(r, LK_WDT_RENEW_LENGTH, &r->length))) return rc;
    if ((rc = renew_read(r, LK_WDT_RENEW_STATUS, &r->status))) return rc;
    r->timeout_s = (r->length >> 11) & 0x1F;
    if (r->mode == 0xFFFFFFFFu && r->length == 0xFFFFFFFFu && r->status == 0xFFFFFFFFu)
        return LK_WDT_RENEW_ERR_CONFIG;
    if (!(r->mode & LK_WDT_RENEW_MODE_EN) || !r->timeout_s ||
        r->timeout_s > LK_WDT_RENEW_MAX_TIMEOUT || r->interval > r->timeout_s)
        return LK_WDT_RENEW_ERR_CONFIG;
    return 0;
}

int lk_wdt_renew_arm(struct lk_wdt_renew *r, lk_u64 now)
{
    if (!r) return LK_WDT_RENEW_ERR_ARG;
    if (r->state != LK_WDT_RENEW_OFF) return LK_WDT_RENEW_ERR_STATE;
    r->start = now;
    r->deadline = now + (lk_u64)r->budget_s * r->frequency;
    r->next_kick = now + (lk_u64)r->interval * r->frequency;
    r->kicks = 0; r->attempts = 0; r->completed = 0;
    int rc = renew_probe(r);
    if (rc) { r->state = LK_WDT_RENEW_REFUSED; r->last_error = rc; return rc; }
    r->state = LK_WDT_RENEW_ACTIVE;
    return 0;
}

int lk_wdt_renew_tick(struct lk_wdt_renew *r, lk_u64 now)
{
    if (!r) return LK_WDT_RENEW_ERR_ARG;
    if (r->state == LK_WDT_RENEW_OFF) return LK_WDT_RENEW_ERR_STATE;
    if (r->state != LK_WDT_RENEW_ACTIVE) return LK_WDT_RENEW_ERR_STATE;
    if (r->attempts >= r->max_kicks) { r->state = LK_WDT_RENEW_STOPPED; return LK_WDT_RENEW_MAX_REACHED; }
    if (now >= r->deadline) { r->state = LK_WDT_RENEW_STOPPED; return LK_WDT_RENEW_BUDGET_END; }
    if (now < r->next_kick) return LK_WDT_RENEW_IDLE;
    ++r->attempts;
    int rc = renew_write(r, LK_WDT_RENEW_RST, LK_WDT_RENEW_RST_RELOAD);
    if (rc) { r->state = LK_WDT_RENEW_FAULT; r->last_error = rc; return rc; }
    ++r->completed; ++r->kicks;
    r->next_kick += (lk_u64)r->interval * r->frequency;
    if (r->kicks >= r->max_kicks) r->state = LK_WDT_RENEW_STOPPED;
    return LK_WDT_RENEW_KICKED;
}

/* One-shot mode: strict expected inherited configuration and exactly one write
 * attempt.  attempts is incremented before the write; completed only after it
 * returns.  A failed write leaves state FAULT and permits no retry. */
int lk_wdt_renew_oneshot_arm(struct lk_wdt_renew *r, lk_u64 now)
{
    if (!r) return LK_WDT_RENEW_ERR_ARG;
    if (r->state != LK_WDT_RENEW_OFF) return LK_WDT_RENEW_ERR_STATE;
    r->start = now;
    r->deadline = now + (lk_u64)r->budget_s * r->frequency;
    r->next_kick = now;
    r->kicks = r->attempts = r->completed = 0;
    int rc = renew_probe(r);
    if (rc) goto refuse;
    if (r->mode != 0x7Du || r->length != 0xF000u || r->status != 0) {
        rc = LK_WDT_RENEW_ERR_CONFIG; goto refuse;
    }
    r->state = LK_WDT_RENEW_ACTIVE;
    return 0;
refuse:
    r->state = LK_WDT_RENEW_REFUSED; r->last_error = rc; return rc;
}

int lk_wdt_renew_oneshot_tick(struct lk_wdt_renew *r, lk_u64 now)
{
    if (!r) return LK_WDT_RENEW_ERR_ARG;
    if (r->state != LK_WDT_RENEW_ACTIVE) return LK_WDT_RENEW_ERR_STATE;
    if (r->attempts >= 1) { r->state = LK_WDT_RENEW_STOPPED; return LK_WDT_RENEW_MAX_REACHED; }
    if (now >= r->deadline) { r->state = LK_WDT_RENEW_STOPPED; return LK_WDT_RENEW_BUDGET_END; }
    if (now < r->next_kick) return LK_WDT_RENEW_IDLE;
    ++r->attempts;
    int rc = renew_write(r, LK_WDT_RENEW_RST, LK_WDT_RENEW_RST_RELOAD);
    if (rc) { r->state = LK_WDT_RENEW_FAULT; r->last_error = rc; return rc; }
    ++r->completed;
    r->state = LK_WDT_RENEW_STOPPED;
    return LK_WDT_RENEW_KICKED;
}
