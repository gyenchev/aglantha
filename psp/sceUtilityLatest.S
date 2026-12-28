/* SPDX-License-Identifier: GPL-3.0-or-later */
/* sceUtilityGetNetParamLatestID is not exported by libpsputility in the SDK.
 * Reuse the module stub from libpsputility and add only this NID. */
	.set noreorder

#include "pspimport.s"

	IMPORT_FUNC "sceUtility", 0x4FED24D8, sceUtilityGetNetParamLatestID
