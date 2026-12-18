/* SPDX-License-Identifier: MIT */
#include <lk/wifi.h>
int lk_wifi_power_end(struct lk_wifi_power *p)
{
    if(!p || !p->active)return 0;
    int error=lk_mtk_gpio_output(&p->io,p->saved[0].pin,0);
    p->io.delay_us(p->io.context,1000);
    /* Restore shared supplies before releasing the device-specific reset. A
     * PMIC/clock inherited high is never written at all, including cleanup. */
    for(unsigned i=3;i-->0;)if(p->changed&(1U<<i)){
        int e=lk_mtk_gpio_restore(&p->io,&p->saved[i]);if(e)error=e;
    }
    p->active=0;return error;
}
int lk_wifi_power_begin(const struct lk_gpio_io *io,const unsigned pins[3],struct lk_wifi_power *out)
{
    if(!io || !io->delay_us || !pins || !out || pins[0]==pins[1] || pins[0]==pins[2] || pins[1]==pins[2])return -1;
    struct lk_wifi_power p={.io=*io};
    for(unsigned i=0;i<3;++i)if(lk_mtk_gpio_snapshot(io,pins[i],&p.saved[i]))return -2;
    /* Preserve a rail that is physically high, including one driven by an
     * inherited alternate function. A stale DOUT latch alone is not power. */
    for(unsigned i=0;i<3;++i)
        if(p.saved[i].input || (!p.saved[i].mode && p.saved[i].direction && p.saved[i].output))p.inherited|=1U<<i;
    p.active=1;p.changed=1;int error=lk_mtk_gpio_output(io,pins[0],0);
    if(error)goto failed;
    io->delay_us(io->context,30000);
    if(!(p.inherited&2)){p.changed|=2;error=lk_mtk_gpio_output(io,pins[1],1);if(error)goto failed;}
    io->delay_us(io->context,20000);
    if(!(p.inherited&4)){p.changed|=4;error=lk_mtk_gpio_output(io,pins[2],1);if(error)goto failed;}
    error=lk_mtk_gpio_output(io,pins[0],1);if(error)goto failed;
    io->delay_us(io->context,10000);*out=p;return 0;
failed:
    (void)lk_wifi_power_end(&p);return error;
}
