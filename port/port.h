/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Platform seam umbrella.  The portable core includes this header and sees the
 * whole contract; the domain headers below split it up so a translation unit
 * can include only the area it uses.  No PSP headers leak into
 * base/io/jelly/model/view. */
#ifndef PORT_H
#define PORT_H

#include "base/base.h"
#include "port/port_video.h"
#include "port/port_time.h"
#include "port/port_fs.h"
#include "port/port_net.h"
#include "port/port_sync.h"
#include "port/port_gfx.h"
#include "port/port_sys.h"
#include "port/port_volume.h"

#endif
