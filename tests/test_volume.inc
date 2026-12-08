/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware volume ratchet: the top step extends into the PCM boost. */
#include "model/volume.h"

static int ratchet_set(PfVolumeRatchet *r, int volume, uint32_t now)
{
    int set = -1;
    int changed = 0;
    pf_volume_poll(r, volume, now, &set, &changed);
    return set;
}

static void test_volume_startup(void)
{
    PfVolumeRatchet r;
    int set = -1;

    /* No firmware reader: the manual setting is untouched. */
    CHECK_INT(pf_volume_start(&r, 6, -1, 0, &set), 6);
    CHECK_INT(set, -1);
    CHECK_INT(r.ok, 0);

    /* Below the top means the user lowered the volume after the boost. */
    CHECK_INT(pf_volume_start(&r, 6, 10, 0, &set), 0);
    CHECK_INT(set, -1);
    CHECK_INT(r.ok, 1);

    /* At the top the saved boost survives and the anchor is armed. */
    CHECK_INT(pf_volume_start(&r, 6, 30, 1000, &set), 6);
    CHECK_INT(set, 29);
    CHECK_INT(ratchet_set(&r, 29, 1010), -1);   /* our write landed */
    CHECK_INT(r.pending, 0);

    /* 29 needs no arm. */
    CHECK_INT(pf_volume_start(&r, 6, 29, 1000, &set), 6);
    CHECK_INT(set, -1);
}

static void test_volume_up(void)
{
    PfVolumeRatchet r;
    int set = -1;
    int changed = 0;

    pf_volume_start(&r, 0, 29, 0, &set);
    CHECK_INT(pf_volume_poll(&r, 30, 100, &set, &changed), 3);
    CHECK_INT(set, 29);
    CHECK_INT(changed, 1);
    CHECK_INT(ratchet_set(&r, 29, 110), -1);

    CHECK_INT(pf_volume_poll(&r, 30, 200, &set, &changed), 6);
    CHECK_INT(set, 29);
    CHECK_INT(ratchet_set(&r, 29, 210), -1);

    /* A jump from below the top still counts as reaching it. */
    pf_volume_start(&r, 0, 28, 0, &set);
    CHECK_INT(pf_volume_poll(&r, 30, 400, &set, &changed), 3);
    CHECK_INT(set, 29);
}

static void test_volume_down(void)
{
    PfVolumeRatchet r;
    int set = -1;
    int changed = 0;

    pf_volume_start(&r, 6, 29, 0, &set);

    /* One step down spends one boost step and returns to the anchor. */
    CHECK_INT(pf_volume_poll(&r, 28, 100, &set, &changed), 3);
    CHECK_INT(set, 29);
    CHECK_INT(changed, 1);
    CHECK_INT(ratchet_set(&r, 29, 110), -1);

    /* Two steps at once spend two. */
    CHECK_INT(pf_volume_poll(&r, 27, 200, &set, &changed), 0);
    CHECK_INT(set, 28);                    /* one leftover lowers the volume */
    CHECK_INT(ratchet_set(&r, 28, 210), -1);

    /* Boost is gone: the next step is a normal volume change. */
    CHECK_INT(pf_volume_poll(&r, 27, 300, &set, &changed), 0);
    CHECK_INT(set, -1);
    CHECK_INT(r.last, 27);
}

static void test_volume_cap(void)
{
    PfVolumeRatchet r;
    int set = -1;
    int changed = 0;

    pf_volume_start(&r, 18, 29, 0, &set);
    CHECK_INT(pf_volume_poll(&r, 30, 100, &set, &changed), 18);
    CHECK_INT(set, 29);                    /* keeps the top press usable */
    CHECK_INT(changed, 0);
}

static void test_volume_setter_failure(void)
{
    PfVolumeRatchet r;
    int set = -1;
    int changed = 0;

    pf_volume_start(&r, 0, 30, 1000, &set);
    CHECK_INT(set, 29);
    /* The firmware keeps reporting the top: retry twice, then give up rather
     * than boost on every poll. */
    CHECK_INT(pf_volume_poll(&r, 30, 1010, &set, &changed), 0);
    CHECK_INT(set, -1);
    CHECK_INT(pf_volume_poll(&r, 30, 1200, &set, &changed), 0);
    CHECK_INT(set, 29);
    CHECK_INT(pf_volume_poll(&r, 30, 1400, &set, &changed), 0);
    CHECK_INT(set, 29);
    CHECK_INT(pf_volume_poll(&r, 30, 1600, &set, &changed), 0);
    CHECK_INT(set, -1);
    CHECK_INT(r.ok, 0);
    CHECK_INT(pf_volume_poll(&r, 30, 2000, &set, &changed), 0);
    CHECK_INT(set, -1);
}

static void test_volume_manual_boost(void)
{
    PfVolumeRatchet r;
    int set = -1;
    int changed = 0;

    /* A boost set from Settings at a lower volume is a pre-amp: it must not be
     * spent by the next volume key. */
    pf_volume_start(&r, 0, 20, 0, &set);
    r.boost_db = 6;
    CHECK_INT(pf_volume_poll(&r, 20, 100, &set, &changed), 6);
    CHECK_INT(set, -1);
    CHECK_INT(pf_volume_poll(&r, 19, 200, &set, &changed), 6);
    CHECK_INT(set, -1);
    CHECK_INT(r.last, 19);

    /* Climbing back to the top lets the keys add to it again. */
    CHECK_INT(pf_volume_poll(&r, 29, 300, &set, &changed), 6);
    CHECK_INT(pf_volume_poll(&r, 30, 400, &set, &changed), 9);
    CHECK_INT(set, 29);
    CHECK_INT(ratchet_set(&r, 29, 410), -1);
    CHECK_INT(pf_volume_poll(&r, 28, 500, &set, &changed), 6);
    CHECK_INT(set, 29);
}

static void test_volume_keys(void)
{
    PfVolumeRatchet r;
    int set = -1;
    int changed = 0;

    pf_volume_start(&r, 0, 29, 0, &set);
    CHECK_INT(pf_volume_key(&r, 1, 100, &set, &changed), 3);
    CHECK_INT(set, 29);
    CHECK_INT(changed, 1);
    CHECK_INT(ratchet_set(&r, 29, 110), -1);

    CHECK_INT(pf_volume_key(&r, 1, 200, &set, &changed), 6);
    CHECK_INT(set, 29);
    CHECK_INT(ratchet_set(&r, 29, 210), -1);

    CHECK_INT(pf_volume_key(&r, -1, 300, &set, &changed), 3);
    CHECK_INT(set, 29);
    CHECK_INT(ratchet_set(&r, 29, 310), -1);

    CHECK_INT(pf_volume_key(&r, -1, 400, &set, &changed), 0);
    CHECK_INT(set, 29);
    CHECK_INT(ratchet_set(&r, 29, 410), -1);

    /* Boost is gone: the next key is a normal console step. */
    CHECK_INT(pf_volume_key(&r, -1, 500, &set, &changed), 0);
    CHECK_INT(set, 28);
    CHECK_INT(ratchet_set(&r, 28, 510), -1);

    /* Below the top the keys only move the console volume. */
    pf_volume_start(&r, 0, 20, 0, &set);
    CHECK_INT(pf_volume_key(&r, 1, 600, &set, &changed), 0);
    CHECK_INT(set, 21);
    CHECK_INT(ratchet_set(&r, 21, 610), -1);
    CHECK_INT(pf_volume_key(&r, -1, 700, &set, &changed), 0);
    CHECK_INT(set, 20);
}

static void test_volume_ratchet(void)
{
    test_volume_startup();
    test_volume_up();
    test_volume_down();
    test_volume_cap();
    test_volume_setter_failure();
    test_volume_manual_boost();
    test_volume_keys();
}
