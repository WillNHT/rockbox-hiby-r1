/* What tools/configure writes for a device build of the R1, for a host
 * compiler. The rest is Rockbox's own headers. */
#ifndef __BUILD_AUTOCONF_H
#define __BUILD_AUTOCONF_H
#define ARCH_NONE  0
#define ARCH_ARM64 1
#define ARCH_M68K  2
#define ARCH_ARM   3
#define ARCH_MIPS  4
#define ARCH_X86   5
#define ARCH_AMD64 6
#define ARM_PROFILE_CLASSIC     0
#define ARM_PROFILE_MICRO       1
#define ARM_PROFILE_APPLICATION 2
#define ARCH ARCH_NONE
#define ROCKBOX_LITTLE_ENDIAN 1
#define TARGET_ID 124
#define TARGET_NAME "hibyr1"
#define ROCKBOX_DIR "/.rockbox"
#define HAVE_SIGALTSTACK_THREADS
#endif
