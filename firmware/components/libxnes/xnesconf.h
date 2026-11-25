#ifndef __XNES_CONF_H__
#define __XNES_CONF_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <limits.h>

#ifndef xnes_malloc
#define xnes_malloc		malloc
#endif

#ifndef xnes_free
#define xnes_free		free
#endif

/* Allocator for data touched per-pixel (CHR pattern tables). Ports can route
 * this to the fastest memory available instead of bulk storage. */
#ifndef xnes_malloc_hot
#define xnes_malloc_hot(size)	xnes_malloc(size)
#endif

#ifndef xnes_memcpy
#define xnes_memcpy		memcpy
#endif

#ifndef xnes_memset
#define xnes_memset		memset
#endif

#ifdef __cplusplus
}
#endif

#endif /* __XNES_CONF_H__ */
