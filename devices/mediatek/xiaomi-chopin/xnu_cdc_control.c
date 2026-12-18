/* SPDX-License-Identifier: MIT */
/* Minimal MT6893/chopin vendor EP0 SXNU1 control endpoint adapter.
 * Keeps CDC control state/HELLO/PING/STATUS/BOOTARGS/VERSION/UPTIME active
 * without Pearl-only display, Wi-Fi, KDP, or MT6895 watchdog dependencies. */
#include <lk/pearl_cdc_control.h>
#include <lk/pearl_control_codec.h>
#include <libkern/libkern.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>

extern const char version[];
extern unsigned int debug_boot_arg;

static struct sxnu_control_state control;
static unsigned char reply[SXNU_CONTROL_REPLY_BYTES];
static unsigned reply_bytes;
static unsigned worker_ready;

static void
control_build_reply(uint64_t session, uint32_t seq, enum sxnu_control_verb verb,
    const char *status, const char *detail)
{
	struct sxnu_control_writer writer;
	size_t total;

	sxnu_control_writer_init(&writer, (char *)reply, sizeof(reply));
	if (!sxnu_control_reply_start(&writer, session, seq, verb, status) ||
	    (detail && *detail && !sxnu_control_writer_text(&writer, detail))) {
		reply_bytes = 0;
		return;
	}
	total = sxnu_control_reply_finish(&writer);
	reply_bytes = total ? (unsigned)total : 0U;
}

void
pearl_cdc_control_start(void)
{
	worker_ready = 1U;
}

void
pearl_cdc_control_reset(void)
{
	uint64_t now = mach_absolute_time();
	uint64_t session = now ^ ((uint64_t)(uintptr_t)&control << 12) ^ 0x43484f50494e01ULL;
	if (!session)
		session = 1ULL;
	sxnu_control_state_reset(&control, session, control.generation + 1U);
	reply_bytes = 0;
}

int
pearl_cdc_control_request(const void *data, unsigned bytes)
{
	char line[SXNU_CONTROL_FRAME_BYTES];
	struct sxnu_control_frame frame;
	enum sxnu_control_verb accepted;
	const char *status = "OK";
	char detail[256];
	const char *detail_ptr = "";

	if (!worker_ready)
		pearl_cdc_control_start();
	if (!data || !bytes || bytes >= sizeof(line)) {
		reply_bytes = 0;
		return -1;
	}
	memcpy(line, data, bytes);
	line[bytes] = '\0';
	while (bytes && (line[bytes - 1] == '\n' || line[bytes - 1] == '\r'))
		line[--bytes] = '\0';
	if (!bytes || !sxnu_control_parse(line, bytes, &frame)) {
		control_build_reply(control.session, 0U, SXNU_CONTROL_VERB_PING, "ERR", " state=badframe");
		return -1;
	}
	accepted = sxnu_control_accept(&control, &frame);
	if (accepted == SXNU_CONTROL_VERB_INVALID) {
		control_build_reply(control.session, frame.seq, frame.verb, "ERR", " state=badseq");
		return -1;
	}
	(void)sxnu_control_commit(&control, &frame, accepted);

	switch (accepted) {
	case SXNU_CONTROL_VERB_HELLO:
		snprintf(detail, sizeof(detail),
		    " state=ready platform=chopin usb=cdc kdp=%u debug=%x",
		    (unsigned)pearl_usb_kdp_available(), debug_boot_arg);
		detail_ptr = detail;
		break;
	case SXNU_CONTROL_VERB_PING:
		snprintf(detail, sizeof(detail), " state=alive gen=%u", control.generation);
		detail_ptr = detail;
		break;
	case SXNU_CONTROL_VERB_STATUS:
		snprintf(detail, sizeof(detail), " state=ok gen=%u", control.generation);
		detail_ptr = detail;
		break;
	case SXNU_CONTROL_VERB_VERSION:
		snprintf(detail, sizeof(detail), " version=%.180s", version);
		detail_ptr = detail;
		break;
	case SXNU_CONTROL_VERB_BOOTARGS:
		snprintf(detail, sizeof(detail), " args=%.180s", PE_boot_args());
		detail_ptr = detail;
		break;
	case SXNU_CONTROL_VERB_UPTIME: {
		uint64_t abstime = mach_absolute_time();
		uint64_t ns = 0;
		absolutetime_to_nanoseconds(abstime, &ns);
		snprintf(detail, sizeof(detail), " uptime_ms=%llu",
		    (unsigned long long)(ns / 1000000ULL));
		detail_ptr = detail;
		break;
	}
	default:
		status = "ERR";
		detail_ptr = " state=unsupported";
		break;
	}
	control_build_reply(control.session, frame.seq, accepted, status, detail_ptr);
	return 0;
}

const unsigned char *
pearl_cdc_control_reply(unsigned *bytes)
{
	if (!reply_bytes)
		control_build_reply(control.session, control.last_seq, SXNU_CONTROL_VERB_PING, "OK", " state=idle");
	if (bytes)
		*bytes = reply_bytes;
	return reply;
}

void
pearl_cdc_control_reply_complete(void)
{
}

int
pearl_cdc_control_take_debugger(void)
{
	return 0;
}

int
pearl_cdc_debugger_begin(void)
{
	return 0;
}

void
pearl_cdc_debugger_end(void)
{
}

const unsigned char *
pearl_cdc_control_shot_reply(unsigned block __unused, unsigned *bytes)
{
	if (bytes)
		*bytes = 0U;
	return (const unsigned char *)"";
}

int
pearl_cdc_guard_start(unsigned seconds __unused)
{
	return -1;
}

void
pearl_cdc_guard_pet(void)
{
}

void
pearl_cdc_guard_stop(void)
{
}

int
pearl_cdc_restart_guard(int howto __unused)
{
	return 0;
}
