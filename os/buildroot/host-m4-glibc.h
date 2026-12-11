/* glibc 2.43 exposes type-generic C23 functions with _GNU_SOURCE.
 * Older host gnulib headers in Buildroot 2025.08 redeclare these functions. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <features.h>
#ifdef __GLIBC__
#include <sys/cdefs.h>
#undef __glibc_const_generic
#endif
