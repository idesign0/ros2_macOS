// SocketCAN compatibility shim for macOS -- types and constants only, so that CAN packages can be
// compiled. The kernel side does not exist here: a PF_CAN socket cannot be created on macOS, so the
// runtime half lives in libsocketcan_macos (a UDP or SLCAN backed virtual bus).
#pragma once
#include <stdint.h>
#include <sys/socket.h>
// Linux's header chain reaches <unistd.h> through its kernel types; consumers rely on read(), write()
// and close() being declared once they include this.
#include <unistd.h>

typedef uint32_t canid_t;
typedef uint32_t can_err_mask_t;

#define CAN_EFF_FLAG 0x80000000U
#define CAN_RTR_FLAG 0x40000000U
#define CAN_ERR_FLAG 0x20000000U
#define CAN_SFF_MASK 0x000007FFU
#define CAN_EFF_MASK 0x1FFFFFFFU
#define CAN_ERR_MASK 0x1FFFFFFFU
#define CAN_SFF_ID_BITS 11
#define CAN_EFF_ID_BITS 29
#define CAN_MAX_DLC 8
#define CAN_MAX_DLEN 8
#define CANFD_MAX_DLC 15
#define CANFD_MAX_DLEN 64
#define CANFD_BRS 0x01
#define CANFD_ESI 0x02

struct can_frame {
  canid_t can_id;
  // Linux 5.11 turned the length byte into a union: can_dlc is the historical name and len the
  // current one, and packages use both.
  union {
    uint8_t len;
    uint8_t can_dlc;
  };
  uint8_t __pad;
  uint8_t __res0;
  uint8_t __res1;
  uint8_t data[CAN_MAX_DLEN] __attribute__((aligned(8)));
};

struct canfd_frame {
  canid_t can_id;
  uint8_t len;
  uint8_t flags;
  uint8_t __res0;
  uint8_t __res1;
  uint8_t data[CANFD_MAX_DLEN] __attribute__((aligned(8)));
};

#define CAN_MTU   ((int)sizeof(struct can_frame))
#define CANFD_MTU ((int)sizeof(struct canfd_frame))

// macOS has no CAN protocol family. 29 is unassigned in Darwin's <sys/socket.h> (PF_MAX is 42 and
// 29 is a hole), so the shim claims it for the user-space bus: socket(PF_CAN, ...) is serviced by
// libsocketcan_macos rather than the kernel.
#ifndef AF_CAN
#define AF_CAN 29
#endif
#ifndef PF_CAN
#define PF_CAN AF_CAN
#endif

// Linux asks the kernel for an interface index with ioctl(SIOCGIFINDEX) and reads ifr.ifr_ifindex;
// BSD has no such request and no such field. if_nametoindex() is the portable spelling, so the
// constant exists only to keep the Linux code path compiling.
#ifndef SIOCGIFINDEX
#define SIOCGIFINDEX 0x8933
#endif

#define CAN_RAW 1
#define CAN_BCM 2
#define CAN_ISOTP 6
#define CAN_J1939 7
#define CAN_NPROTO 8

#define SOL_CAN_BASE 100
#define SOL_CAN_RAW (SOL_CAN_BASE + CAN_RAW)

struct sockaddr_can {
  sa_family_t can_family;
  int can_ifindex;
  union {
    struct { canid_t rx_id, tx_id; } tp;
    struct { uint64_t name; uint32_t pgn; uint8_t addr; } j1939;
  } can_addr;
};

struct can_filter {
  canid_t can_id;
  canid_t can_mask;
};
#define CAN_INV_FILTER CAN_EFF_FLAG
