/*
 * StratosNX-CFW Stage 2 - Shared Primitive Types (BDK vs Host Test ABI Safety)
 *
 * Hekate BDK defines `typedef int bool;` (4 bytes) in <utils/types.h>, whereas
 * standard <stdbool.h> defines `_Bool` (1 byte). Using this header across all
 * Stage 2 Bluetooth & input modules ensures every translation unit inside Stage 2
 * agrees on exact struct layouts and calling conventions, while remaining 100%
 * standard C11 when compiled with -DSTRATOS_HOST_TEST on the PC host.
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_TYPES_H_
#define _STRATOS_BT_TYPES_H_

#include <stdint.h>
#include <stddef.h>

#ifdef STRATOS_HOST_TEST
#include <stdbool.h>
#else
#include <utils/types.h>
#endif

#endif /* _STRATOS_BT_TYPES_H_ */
