/* board_pon_led and board_laser_pins (board.h), the same on both models:
 * board_<model>.c includes it, last, and so defines them. Addresses are the
 * stock V1.1.4-250620's (2IY3) and V1.0-220923's (2C3). */
#ifndef ODI_BOARD_STARTUP_H
#define ODI_BOARD_STARTUP_H

#include <stdio.h>

#include "board.h"
#include "boot.h"
#include "rtdrv.h"

/* Stock startup's PON LED spec, the step just before the laser pins on
 * both sticks: main calls startPON (2IY3 402c98, 2C3 402f70) right
 * after startDaemon, and startPON (2IY3 4019bc, 2C3 402b00) does
 * mib_get(PON_LED_SPEC) and rtk_pon_led_SpecType_set(value) (2IY3
 * 401a44, 2C3 402bc0). PON_LED_SPEC (MIB id 806) defaults to 0 in both
 * sticks' configd key table, and neither image's default XML overrides
 * it, so 0 is stock's value; odi offers no key for it. The chip's PON
 * LED outputs may be wired to SFP pins (LOS), so the write is made as
 * stock makes it. Stock prints a failure and carries on; odi logs it
 * and counts it for the trial guard, as for any step. */
#define PON_LED_SPEC_STOCK 0

int board_pon_led(const struct hw *h, FILE *o)
{
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	init_step_start(o, "PON LED");
	rt_enc_pon_led_set(buf, PON_LED_SPEC_STOCK);
	if (!(rc = rt_do_set(&h->rt, RT_PON_LED_SET, buf)))
		return 0;
	fprintf(o, "odi init:   rtk_pon_led_SpecType_set %d failed: %s\n", PON_LED_SPEC_STOCK,
		rt_strerr(rc, e, sizeof(e)));
	return 1;
}

/* Stock startup's two laser pin writes, made the same way, at the same
 * point, on both sticks (docs/design/decisions.md, decision 17). After
 * startELan succeeds, /bin/startup (run from rc32, once omci_app is up)
 * does system("diag debug gpio set pin %d databit 0") for pin 0, then
 * pin 13: 2IY3 402cb8 (a2 = 0) and 402cdc (a2 = 13), 2C3 402fa0 and
 * 402fe8, format string at 0x3a54 / 0x3cb8. That diag command (2C3
 * handler 539d9c) checks pin < 72 and value < 2 and makes one call,
 * rtk_gpio_databit_set(pin, value). Pins 13 and 0 are the laser's TX
 * disable and TX power (insert_europa.sh: TXDIS_PIN=13 TXPWR_PIN=0).
 * The 2IY3's kernel drives pin 13 to 0 itself when pf_rg.ko loads
 * (8018a9a8..8018a9d0) but never touches pin 0, so a failed write may
 * leave the laser off and the PON short of O5: loud on the console,
 * the kernel log at KERN_CRIT, and a failure for the trial guard. */
int board_laser_pins(const struct hw *h, FILE *o)
{
	static const int pins[] = { 0, 13 };
	uint8_t buf[RT_BUF_MAX];
	char e[48], line[160], kmsg[176];
	unsigned k;
	int rc, fails = 0;

	init_step_start(o, "laser pins");
	for (k = 0; k < sizeof(pins) / sizeof(pins[0]); k++) {
		rt_enc_gpio_data_set(buf, pins[k], 0);
		if (!(rc = rt_do_set(&h->rt, RT_GPIO_DATA_SET, buf)))
			continue;
		snprintf(line, sizeof(line),
			 "rtk_gpio_databit_set pin %d databit 0 failed: %s; the laser may stay "
			 "off and the PON short of O5",
			 pins[k], rt_strerr(rc, e, sizeof(e)));
		fprintf(o, "odi init:   CRIT: %s\n", line);
		snprintf(kmsg, sizeof(kmsg), "<2>odi: %s\n", line);
		(void)h->write_proc(h->ctx, "/dev/kmsg", kmsg);
		fails++;
	}
	return fails != 0;
}

#endif
