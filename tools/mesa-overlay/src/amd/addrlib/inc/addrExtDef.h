/*
 * addrExtDef.h - Apple-platform type definitions for addrlib.
 *
 * Mesa's src/amd/addrlib/inc/addrtypes.h includes this header when __APPLE__
 * is defined and HAVE_TSERVER is not. Neither the Mesa git tree nor the
 * mesa-25.2.0 / mesa-26.2.4 release tarballs ship it, so the macOS build has
 * no definition for the integer types addrtypes.h uses on that path.
 *
 * This header provides only those integer typedefs, with the same meanings as
 * addrtypes.h's own non-Apple branch. It defines no tiling constants or other
 * addrlib data. Installed by tools/build_radv_darwin.sh into the Mesa tree.
 */
#ifndef AMDMACGPU_ADDREXTDEF_H
#define AMDMACGPU_ADDREXTDEF_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define BOOL_32 int
#define INT_32  int
#define UINT_32 unsigned int
#define INT_16  short
#define UINT_16 unsigned short
#define INT_8   char
#define UINT_8  unsigned char
#define INT_64  long long
#define UINT_64 unsigned long long

#ifndef NULL
#define NULL 0
#endif
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

#endif /* AMDMACGPU_ADDREXTDEF_H */
