static int btif_tx_bytes(unsigned long btif, const unsigned char *buf, unsigned len)
{
    for (unsigned i = 0; i < len; ++i) {
        int ready = 0;
        for (unsigned j = 0; j < 500U; ++j) {
            unsigned lsr = rd32(btif + 0x14U);
            if (lsr == ~0U) return -1;
            if (lsr & 0x60U) { ready = 1; break; }
            udelay_cnt(100U);
        }
        if (!ready) return -2;
        wr32(btif + 0x00U, (unsigned)buf[i]);
    }
    return 0;
}
static int btif_rx_evt(unsigned long btif, unsigned char *buf, unsigned cap, unsigned timeout_ms)
{
    unsigned n = 0, want = 3U, waited = 0, max_wait = timeout_ms * 10U;
    while (n < want) {
        unsigned lsr = rd32(btif + 0x14U);
        if (lsr == ~0U) return -1;
        if (!(lsr & 1U)) {
            if (waited++ >= max_wait) return -3;
            udelay_cnt(100U);
            continue;
        }
        unsigned v = rd32(btif + 0x00U) & 0xffU;
        if (n == 0U && v != 0x04U) {
            if (waited++ >= max_wait) return -4;
            continue;
        }
        buf[n++] = (unsigned char)v;
        if (n == 3U) {
            want = 3U + (unsigned)buf[2];
            if (want > cap) return -5;
        }
    }
    return (int)n;
}
static int btif_hci_cmd(unsigned long btif, unsigned opcode, const unsigned char *params,
                        unsigned plen, unsigned char *evt, unsigned *evt_len)
{
    unsigned char cmd[260];
    if (plen > 255U) return -1;
    cmd[0] = 0x01U;
    cmd[1] = (unsigned char)(opcode & 0xffU);
    cmd[2] = (unsigned char)((opcode >> 8) & 0xffU);
    cmd[3] = (unsigned char)plen;
    if (plen) memcpy(cmd + 4, params, plen);
    int rc = btif_tx_bytes(btif, cmd, plen + 4U);
    if (rc) return rc;
    for (unsigned i = 0; i < 6U; ++i) {
        int got = btif_rx_evt(btif, evt, 260U, 1000U);
        if (got < 0) return got;
        if (evt[1] == 0x0eU && got >= 7 &&
            evt[4] == (unsigned char)(opcode & 0xffU) &&
            evt[5] == (unsigned char)((opcode >> 8) & 0xffU)) {
            if (evt_len) *evt_len = (unsigned)got;
            return evt[6] ? -(100 + (int)evt[6]) : 0;
        }
    }
    return -6;
}
__attribute__((noinline)) static void chopin_bt_stage1_bringup(
    const unsigned long *va, volatile unsigned char *emi0_va, unsigned long long emi_sz,
    const volatile unsigned char *fw_va, unsigned long long fw_sz)
{
    const volatile unsigned char *pack = NULL;
    unsigned pack_sz = 0;
    if (find_bundle_item(fw_va, fw_sz, 6U, &pack, &pack_sz) != 0 || pack_sz < 64U) {
        IOLog("CHOPIN_BT: stage=0 err=no_slot6 pack_sz=%u\n", pack_sz);
        return;
    }
    unsigned magic = le32_at(pack), mcu_sz = le32_at(pack + 4U), bt_sz = le32_at(pack + 8U);
    if (magic != 0x31544243U || mcu_sz <= 0x30U || bt_sz <= 0x30U || 16U + mcu_sz + bt_sz > pack_sz) {
        IOLog("CHOPIN_BT: stage=0 err=bad_subhdr magic=%08x\n", magic);
        return;
    }
    const volatile unsigned char *mcu_img = pack + 16U, *bt_img = pack + 16U + mcu_sz;
    unsigned mcu_eoff = ((unsigned)mcu_img[26] << 16) | ((unsigned)mcu_img[25] << 8);
    unsigned bt_eoff  = ((unsigned)bt_img[26]  << 16) | ((unsigned)bt_img[25]  << 8);
    unsigned mcu_body = mcu_sz - 0x30U, bt_body = bt_sz - 0x30U;
    if ((unsigned long long)mcu_eoff + mcu_body > emi_sz ||
        (unsigned long long)bt_eoff + bt_body > emi_sz) {
        IOLog("CHOPIN_BT: stage=1 err=emi_oob\n");
        return;
    }
    io_copy(emi0_va + mcu_eoff, mcu_img + 0x30U, mcu_body);
    io_copy(emi0_va + bt_eoff,  bt_img  + 0x30U, bt_body);
    __asm__ volatile("dsb sy" ::: "memory");
    IOLog("CHOPIN_BT: stage=1 fw_loaded mcu=%x+%x bt=%x+%x\n", mcu_eoff, mcu_body, bt_eoff, bt_body);

    unsigned long bgf_top = ml_io_map(0x18800000U, 0x1000U);
    unsigned long bgf_sub = ml_io_map(0x18812000U, 0x1000U);
    unsigned long btif    = ml_io_map(0x1100c000U, 0x1000U);
    if (!bgf_top || !bgf_sub || !btif) { IOLog("CHOPIN_BT: stage=2 err=iomap\n"); return; }

    wr32(va[8] + 0x0128U, 0x00020002U);
    rmw32(va[5] + 0x0014U, 1U, 0U);
    rmw32(va[5] + 0x3008U, 0U, (1U << 21) | (1U << 20));
    udelay_cnt(50U);

    unsigned last = 0;
    rmw32(va[5] + 0x1874U, 0U, 1U);
    if (poll_reg(va[5] + 0x0114U, 0x03000000U, 0x03000000U, 1, 50000U, &last) != 0) {
        unsigned r08 = rd32(va[5] + 0x0008U);
        IOLog("CHOPIN_BT: stage=2a retry_rgu08 r114=%08x r08=%08x r874=%08x\n", last, r08, rd32(va[5] + 0x1874U));
        wr32(va[5] + 0x0008U, 0x42540080U | (r08 & 0x0000ff7fU));
        if (poll_reg(va[5] + 0x0114U, 0x03000000U, 0x03000000U, 1, 50000U, &last) != 0) {
            IOLog("CHOPIN_BT: stage=2a err=pwr114 last=%08x r124=%08x\n", last, rd32(va[5] + 0x0124U));
            return;
        }
    }
    if (poll_reg(va[5] + 0x0124U, 0x01000000U, 0x01000000U, 1, 50000U, &last) != 0 ||
        poll_reg(va[5] + 0x0124U, 0x00000003U, 0x00000003U, 1, 50000U, &last) != 0) {
        IOLog("CHOPIN_BT: stage=2b err=pwr124 last=%08x\n", last);
        return;
    }
    rmw32(va[5] + 0x1610U, 0x10U, 0U);
    if (poll_reg(va[5] + 0x1610U, 0x80U, 0U, 1, 50000U, &last) != 0) { IOLog("CHOPIN_BT: stage=3a err=%08x\n", last); return; }
    rmw32(va[5] + 0x1610U, 0x01U, 0U);
    if (poll_reg(va[5] + 0x1610U, 0x08U, 0U, 1, 50000U, &last) != 0) { IOLog("CHOPIN_BT: stage=3b err=%08x\n", last); return; }
    rmw32(va[5] + 0x1614U, 0x10U, 0U);
    if (poll_reg(va[5] + 0x1614U, 0x80U, 0U, 1, 50000U, &last) != 0) { IOLog("CHOPIN_BT: stage=3c err=%08x\n", last); return; }
    rmw32(va[5] + 0x1614U, 0x01U, 0U);
    if (poll_reg(va[5] + 0x1614U, 0x08U, 0U, 1, 50000U, &last) != 0) { IOLog("CHOPIN_BT: stage=3d err=%08x\n", last); return; }

    udelay_cnt(450U);
    if (poll_reg(bgf_sub + 0x0000U, ~0U, 0x8a00U, 1, 50000U, &last) != 0) {
        IOLog("CHOPIN_BT: stage=4 err=bgf_ipid last=%08x\n", last);
        return;
    }
    IOLog("CHOPIN_BT: stage=4 bgf_up ipid=%08x hw=%08x fw=%08x ipv=%08x\n",
          last, rd32(bgf_sub + 0x0004U), rd32(bgf_sub + 0x0008U), rd32(bgf_sub + 0x0010U));

    rmw32(bgf_top + 0x0100U, 1U << 31, 0U);
    wr32(bgf_top + 0x0104U, 4U);
    rmw32(va[5] + 0x001cU, 1U, 0U);
    rmw32(va[5] + 0x0014U, 0U, 1U);
    wr32(va[8] + 0x0128U, 0x00020002U);
    rmw32(va[8] + 0x01a8U, 1U, 0U);
    if (poll_reg(bgf_top + 0x016cU, ~0U, 0x1d1eU, 1, 500000U, &last) != 0) {
        IOLog("CHOPIN_BT: stage=5 err=mcu_idle last=%08x cr22c=%08x\n", last, rd32(va[8] + 0x022cU));
        return;
    }
    IOLog("CHOPIN_BT: stage=5 mcu_idle=%08x\n", last);

    wr32(va[0] + 0x0084U, 1U << 31);
    udelay_cnt(50U);
    unsigned cg0 = rd32(va[0] + 0x0090U);
    wr32(btif + 0x0cU, 0U);
    wr32(btif + 0x6cU, 1U);
    rmw32(btif + 0x48U, 1U, 0U);
    wr32(btif + 0x08U, 2U); wr32(btif + 0x08U, 0U);
    wr32(btif + 0x08U, 4U); wr32(btif + 0x08U, 0U);
    wr32(btif + 0x60U, 0x18U);
    wr32(btif + 0x4cU, 4U);
    wr32(btif + 0x04U, 0U);
    wr32(va[8] + 0x0030U, 2U);
    (void)poll_reg(va[8] + 0x0030U, 4U, 0U, 1, 20000U, NULL);
    wr32(va[8] + 0x0034U, 1U);
    wr32(btif + 0x64U, 0U); udelay_cnt(160U);
    wr32(btif + 0x64U, 1U); udelay_cnt(500U);
    for (unsigned i = 0; i < 64U; ++i) {
        if (!(rd32(btif + 0x14U) & 1U)) break;
        (void)rd32(btif + 0x00U);
    }
    IOLog("CHOPIN_BT: stage=6 btif_init cg0=%08x lsr=%08x dma=%08x\n",
          cg0, rd32(btif + 0x14U), rd32(btif + 0x4cU));

    static const unsigned char wmt_on[10] = {1, 0x6f, 0xfc, 6, 1, 6, 2, 0, 0, 1};
    static const unsigned char wmt_ack[8] = {4, 0xe4, 5, 2, 6, 1, 0, 0};
    unsigned char evt[260];
    if (btif_tx_bytes(btif, wmt_on, sizeof(wmt_on)) != 0) {
        IOLog("CHOPIN_BT: stage=7 err=wmt_tx\n");
        return;
    }
    int got = btif_rx_evt(btif, evt, sizeof(evt), 3000U);
    if (got != (int)sizeof(wmt_ack) || memcmp(evt, wmt_ack, sizeof(wmt_ack)) != 0) {
        IOLog("CHOPIN_BT: stage=7 err=wmt_rx got=%d e=%02x %02x %02x %02x\n",
              got, got > 0 ? evt[0] : 0, got > 1 ? evt[1] : 0, got > 2 ? evt[2] : 0, got > 3 ? evt[3] : 0);
        return;
    }
    IOLog("CHOPIN_BT: stage=7 wmt_func_on_ok\n");

    unsigned elen = 0;
    int rc = btif_hci_cmd(btif, 0x0c03U, NULL, 0U, evt, &elen);
    if (rc != 0) { IOLog("CHOPIN_BT: stage=8 err=hci_reset rc=%d\n", rc); return; }
    rc = btif_hci_cmd(btif, 0x1001U, NULL, 0U, evt, &elen);
    if (rc != 0 || elen < 15U) { IOLog("CHOPIN_BT: stage=8 err=hci_ver rc=%d len=%u\n", rc, elen); return; }
    unsigned hci_ver = evt[7], mfg = (unsigned)evt[11] | ((unsigned)evt[12] << 8);
    unsigned subver = (unsigned)evt[13] | ((unsigned)evt[14] << 8);
    rc = btif_hci_cmd(btif, 0x1009U, NULL, 0U, evt, &elen);
    if (rc != 0 || elen < 13U) {
        IOLog("CHOPIN_BT: stage=8 ver_ok(hci=%u mfg=%04x sub=%04x) err=bdaddr rc=%d len=%u\n",
              hci_ver, mfg, subver, rc, elen);
        return;
    }
    IOLog("CHOPIN_BT: stage=9 READY hci_ver=%u mfg=%04x subver=%04x bdaddr=%02x:%02x:%02x:%02x:%02x:%02x\n",
          hci_ver, mfg, subver, evt[12], evt[11], evt[10], evt[9], evt[8], evt[7]);
}
