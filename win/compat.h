/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Forced-included in the Windows build (-include): what VLC's own Windows
 * build gets from its vlc_fixups.h, which the plugin headers do not ship. */
#ifndef BC_WIN_COMPAT_H
#define BC_WIN_COMPAT_H
#ifndef _WIN32_WINNT
# define _WIN32_WINNT 0x0601 /* Windows 7, like VLC 3 */
#endif
#include <winsock2.h>        /* struct pollfd */
int poll(struct pollfd *, unsigned, int); /* declared only; never called */
#endif
