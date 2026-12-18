/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2021 MediaTek Inc.
 * Normal ROM/crypto sequence from MT6985 gen4m mt6639_mcu_init.
 * Never run the vendor's destructive BT/shared-conninfra recovery on error.
 */
#include <lk/wifi_runtime.h>
static int poll(const struct lk_wifi_register_io *io,lk_u32 addr,lk_u32 mask,lk_u32 target,lk_u32 *last)
{
    lk_u64 start=io->time_us(io->context);
    for(unsigned i=0;i<1000;++i){
        if(io->read32(io->context,addr,last) || *last==~0U)return -2;
        if((*last&mask)==target)return 0;
        if(io->time_us(io->context)-start>=1000000)break;
        io->delay_us(io->context,1000);
    }
    return -3;
}
int lk_wifi_mt6639_rom_start(const struct lk_wifi_register_io *io,struct lk_wifi_rom *s)
{
    if(!io || !s || !io->read32 || !io->write32 || !io->time_us || !io->delay_us)return -1;
    *s=(struct lk_wifi_rom){.stage=1};
    if(io->write32(io->context,0x70026554,0x74037001) ||
       io->write32(io->context,0x70026558,0x70007000))return -2;
    s->stage=2;
    if(io->read32(io->context,0x81021604,&s->index) || s->index==~0U)return -2;
    if((s->index&0xffff0000U)==0xdead0000U)return -6;
    s->stage=3;
    if(io->write32(io->context,0x70025034,1))return -2;
    int e=poll(io,0x81021604,~0U,0x1d1e,&s->index);if(e)return e;
    s->stage=4;
    if(io->write32(io->context,0x7c060010,2))return -2;
    e=poll(io,0x7c060010,4,0,&s->own);if(e)return e;
    s->stage=5;
    if(io->read32(io->context,0x7c0600f0,&s->sync) || s->sync==~0U)return -2;
    return 0;
}
