/* SPDX-License-Identifier: MIT */
#pragma once
/* Vendor EP0 transport on the existing CDC device. SXNU1 request/reply
 * framing matches nabu; MTK reset ownership stays with the Pearl adapter. */
#define PEARL_CONTROL_GET 0x50U
#define PEARL_CONTROL_SEND 0x51U
#define PEARL_CONTROL_MAGIC 0x504cU
#define PEARL_CONTROL_SHOT_GET 0x52U
void pearl_cdc_control_start(void);
void pearl_cdc_control_reset(void);
int pearl_cdc_control_request(const void *,unsigned);
const unsigned char *pearl_cdc_control_reply(unsigned *);
void pearl_cdc_control_reply_complete(void);
int pearl_cdc_control_take_debugger(void);
int pearl_usb_kdp_available(void);
unsigned pearl_usb_kdp_debug_state(void);
int pearl_cdc_debugger_begin(void);
void pearl_cdc_debugger_end(void);
const unsigned char *pearl_cdc_control_shot_reply(unsigned block,unsigned *bytes);
/* Bound a diagnostic scan even if USB or the scheduler stops responding.
 * Only the radio owner calls these; explicit acknowledged reboot wins. */
int pearl_cdc_guard_start(unsigned seconds);
void pearl_cdc_guard_pet(void);
void pearl_cdc_guard_stop(void);
/* Authorized ordinary restart: arm before sync/unmount can block. Existing
 * CDC reset deadlines retain priority; halt/panic paths keep their behavior. */
int pearl_cdc_restart_guard(int howto);
