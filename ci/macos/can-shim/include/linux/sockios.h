#pragma once
#include <sys/sockio.h>
#ifndef SIOCGIFINDEX
#define SIOCGIFINDEX 0x8933
#endif
// Linux reads the hardware receive timestamp with ioctl(SIOCGSTAMP); BSD has no such request, so
// the constant exists for compilation and the shim answers it from the frame it just read.
#ifndef SIOCGSTAMP
#define SIOCGSTAMP 0x8906
#endif
