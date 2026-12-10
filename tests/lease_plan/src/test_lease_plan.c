/*
 * DHCP lease kept across deep sleep (modules/wifi_prov/lease_plan.c).
 */
#include <string.h>

#include <zephyr/ztest.h>

#include "lease_plan.h"

static const uint8_t home[] = "labsc";
static const uint8_t other[] = "other";
#define HOME_LEN 5U

/* RTC slow clock, Hz (the ESP32-S3 RC oscillator is ~136 kHz). */
#define HZ 136000U
/* RTC time t seconds, in ticks. */
#define T(t) ((uint64_t)(t) * HZ)

/* A one-hour lease of 103.0.2.5 on "labsc", bound at RTC time 100 s. */
static struct lease_record lease(void)
{
	struct lease_record rec = {
		.bound_at_ticks = T(100U),
		.lease_s = 3600U,
		.addr = {103U, 0U, 2U, 5U},
		.ssid_len = HOME_LEN,
	};

	memcpy(rec.ssid, home, HOME_LEN);
	return rec;
}

ZTEST(lease_plan, test_nothing_kept)
{
	zassert_false(lease_plan_reuse(NULL, home, HOME_LEN, T(200U), HZ));
}

ZTEST(lease_plan, test_running_lease_same_network)
{
	struct lease_record rec = lease();

	/* A wake 5 min after the bind. */
	zassert_true(lease_plan_reuse(&rec, home, HOME_LEN, T(100U + 300U), HZ));
	/* Right at the bind. */
	zassert_true(lease_plan_reuse(&rec, home, HOME_LEN, T(100U), HZ));
}

ZTEST(lease_plan, test_lease_end_boundary)
{
	struct lease_record rec = lease();

	zassert_true(lease_plan_reuse(&rec, home, HOME_LEN, T(100U + 3599U), HZ));
	/* Expired: the server may have forgotten us and stay silent. */
	zassert_false(lease_plan_reuse(&rec, home, HOME_LEN, T(100U + 3600U), HZ));
	zassert_false(lease_plan_reuse(&rec, home, HOME_LEN, T(100U + 86400U), HZ));
}

ZTEST(lease_plan, test_other_network)
{
	struct lease_record rec = lease();

	zassert_false(lease_plan_reuse(&rec, other, HOME_LEN, T(200U), HZ));
	/* A prefix of the same name is another network. */
	zassert_false(lease_plan_reuse(&rec, home, HOME_LEN - 1U, T(200U), HZ));
	zassert_false(lease_plan_reuse(&rec, NULL, 0U, T(200U), HZ));
}

ZTEST(lease_plan, test_oversized_ssid)
{
	struct lease_record rec = lease();
	uint8_t long_ssid[LEASE_SSID_MAX + 1U] = {0};

	rec.ssid_len = (uint8_t)(LEASE_SSID_MAX + 1U); /* corrupt, yet CRC-valid */
	zassert_false(lease_plan_reuse(&rec, long_ssid, LEASE_SSID_MAX + 1U, T(200U), HZ));
}

ZTEST(lease_plan, test_clock_went_back)
{
	struct lease_record rec = lease();

	zassert_false(lease_plan_reuse(&rec, home, HOME_LEN, T(5U), HZ));
}

ZTEST(lease_plan, test_no_clock)
{
	struct lease_record rec = lease();

	zassert_false(lease_plan_reuse(&rec, home, HOME_LEN, T(200U), 0U));
}

ZTEST(lease_plan, test_calibration_moved)
{
	struct lease_record rec = lease();

	/* 20 h after power-on, woken 5 min after the bind, and this boot's
	 * calibration reads the clock 1 % fast: only the age moves (303 s). */
	rec.bound_at_ticks = T(72000U);
	zassert_true(lease_plan_reuse(&rec, home, HOME_LEN, T(72000U + 300U),
				      HZ - (HZ / 100U)));
	/* ... and 1 % fast at the lease end: 1 % shorter, never longer. */
	zassert_false(lease_plan_reuse(&rec, home, HOME_LEN, T(72000U + 3570U),
				       HZ - (HZ / 100U)));
}

ZTEST(lease_plan, test_not_a_lease)
{
	struct lease_record rec = lease();

	rec.lease_s = 0U;
	zassert_false(lease_plan_reuse(&rec, home, HOME_LEN, T(200U), HZ));
	rec = lease();
	(void)memset(rec.addr, 0, sizeof(rec.addr));
	zassert_false(lease_plan_reuse(&rec, home, HOME_LEN, T(200U), HZ));
}

ZTEST(lease_plan, test_infinite_lease)
{
	struct lease_record rec = lease();

	rec.lease_s = UINT32_MAX; /* RFC 2131: 0xffffffff is infinity */
	zassert_true(lease_plan_reuse(&rec, home, HOME_LEN, T(100U + 10U * 365U * 86400U), HZ));
}

ZTEST_SUITE(lease_plan, NULL, NULL, NULL, NULL, NULL);
