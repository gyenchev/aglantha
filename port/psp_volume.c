/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The PSP keeps its volume in the impose module, which is kernel-only.  A
 * user-mode EBOOT can still reach it through the CFW helpers:
 * sctrlHENFindFunction() resolves the firmware export and kuKernelCall() runs
 * it with kernel privilege. */
#include "port/port.h"
#include "base/log.h"

#include <string.h>
#include <pspkernel.h>
#include <pspimpose_driver.h>
#include <systemctrl.h>
#include <kubridge.h>

#define IMPOSE_MODULE "sceImpose_Driver"
#define IMPOSE_LIBRARY "sceImpose_driver"

/* 6.60 renamed the NIDs; older firmware keeps the original ones. */
#define IMPOSE_GET_NID_660 0xDC3BECFFu
#define IMPOSE_GET_NID     0x531C9778u
#define IMPOSE_SET_NID_660 0x3C318569u
#define IMPOSE_SET_NID     0x810FB7FBu

static int g_state;   /* 0 unresolved, 1 ready, -1 unavailable */
static unsigned int g_get;
static unsigned int g_set;

static unsigned int impose_find(unsigned int nid660, unsigned int nid)
{
    unsigned int fn = sctrlHENFindFunction(IMPOSE_MODULE, IMPOSE_LIBRARY, nid660);
    if (!fn) fn = sctrlHENFindFunction(IMPOSE_MODULE, IMPOSE_LIBRARY, nid);
    return fn;
}

static void impose_resolve(void)
{
    if (g_state) return;
    g_get = impose_find(IMPOSE_GET_NID_660, IMPOSE_GET_NID);
    g_set = impose_find(IMPOSE_SET_NID_660, IMPOSE_SET_NID);
    g_state = (g_get && g_set) ? 1 : -1;
    pf_logf("volume: impose get=%08x set=%08x", g_get, g_set);
    if (g_state < 0)
        pf_logf("volume: firmware reader unavailable (CFW without impose exports)");
}

static int impose_call(unsigned int fn, int arg1, int arg2, int *result)
{
    KernelCallArg args;
    if (!fn) return -1;
    memset(&args, 0, sizeof(args));
    args.arg1 = (uint32_t)arg1;
    args.arg2 = (uint32_t)arg2;
    if (kuKernelCall((void *)fn, &args) < 0) return -1;
    if (result) *result = (int)args.ret1;
    return 0;
}

int port_volume_get(void)
{
    int value = -1;
    impose_resolve();
    if (g_state < 0) return -1;
    if (impose_call(g_get, PSP_IMPOSE_MAIN_VOLUME, 0, &value) < 0) return -1;
    if (value < 0 || value > 30) return -1;
    return value;
}

int port_volume_get_mute(void)
{
    int value = -1;
    impose_resolve();
    if (g_state < 0) return -1;
    if (impose_call(g_get, PSP_IMPOSE_MUTE, 0, &value) < 0) return -1;
    return value ? 1 : 0;
}

int port_volume_set(int value)
{
    int result = -1;
    if (value < 0 || value > 30) return -1;
    impose_resolve();
    if (g_state < 0) return -1;
    if (impose_call(g_set, PSP_IMPOSE_MAIN_VOLUME, value, &result) < 0) return -1;
    return result < 0 ? -1 : 0;
}
