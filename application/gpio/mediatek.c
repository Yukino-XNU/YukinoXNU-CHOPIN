/* SPDX-License-Identifier: MIT */
#include <lk/gpio.h>
int lk_mtk_gpio_snapshot(const struct lk_gpio_io *io,unsigned pin,struct lk_gpio_state *s)
{
    if(!io || !io->read32 || !io->write32 || !s || pin>=256)return -1;
    unsigned group=pin/32*16,shift=(pin%8)*4;
    lk_u32 mode=io->read32(io->context,0x300+pin/8*16);
    lk_u32 dir=io->read32(io->context,group),out=io->read32(io->context,0x100+group);
    if(mode==~0U || dir==~0U || out==~0U)return -2;
    *s=(struct lk_gpio_state){pin,(mode>>shift)&7,(dir>>(pin%32))&1,(out>>(pin%32))&1,(io->read32(io->context,0x200+group)>>(pin%32))&1};
    return 0;
}
int lk_mtk_gpio_output(const struct lk_gpio_io *io,unsigned pin,unsigned high)
{
    struct lk_gpio_state s;if(high>1 || lk_mtk_gpio_snapshot(io,pin,&s))return -1;
    unsigned group=pin/32*16,bit=1U<<(pin%32),reg=0x300+pin/8*16,mask=7U<<((pin%8)*4);
    /* Set the latch before enabling output; never momentarily drive low when
     * inheriting a high shared PMIC enable or an oscillator enable. */
    io->write32(io->context,0x100+group+(high ? 4:8),bit);
    io->write32(io->context,group+4,bit);
    io->write32(io->context,reg,io->read32(io->context,reg)&~mask);
    if(lk_mtk_gpio_snapshot(io,pin,&s))return -2;
    return s.mode==0 && s.direction==1 && s.output==high ? 0:-2;
}
int lk_mtk_gpio_restore(const struct lk_gpio_io *io,const struct lk_gpio_state *saved)
{
    if(!saved || saved->pin>=256 || saved->mode>7 || saved->direction>1 || saved->output>1)return -1;
    struct lk_gpio_state s;if(lk_mtk_gpio_snapshot(io,saved->pin,&s))return -1;
    unsigned pin=saved->pin,group=pin/32*16,bit=1U<<(pin%32),reg=0x300+pin/8*16,shift=pin%8*4;
    io->write32(io->context,0x100+group+(saved->output ? 4:8),bit);
    io->write32(io->context,group+(saved->direction ? 4:8),bit);
    io->write32(io->context,reg,(io->read32(io->context,reg)&~(7U<<shift))|(saved->mode<<shift));
    if(lk_mtk_gpio_snapshot(io,pin,&s))return -2;
    return s.mode==saved->mode && s.direction==saved->direction && s.output==saved->output ? 0:-2;
}
