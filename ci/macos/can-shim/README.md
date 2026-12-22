# SocketCAN compatibility headers for macOS

SocketCAN is a Linux kernel subsystem: a `PF_CAN` socket family, `struct can_frame`, and the
`<linux/can.h>` header set. macOS has none of it, which is why every CAN package in this tree was
skipped with "SocketCAN is Linux-only".

What was actually missing turned out to be small. `ros2_socketcan` — the package the rest of the CAN
stack is built on — uses about a dozen symbols: `CAN_RAW`, `can_filter`, `can_frame`, `canfd_frame`,
`CAN_EFF_FLAG`, `CAN_RTR_FLAG`, `PF_CAN`/`AF_CAN`, `SIOCGIFINDEX`, `SIOCGSTAMP`. These headers
declare exactly those, so the code compiles unchanged on macOS.

Two things they deliberately do **not** solve:

* **Interface lookup.** Linux asks `ioctl(SIOCGIFINDEX)` and reads `ifreq::ifr_ifindex`; BSD has
  neither the request nor the field. Consumers need a one-line `if_nametoindex()` branch — the
  constant is defined here only so the Linux path still compiles.
* **The kernel itself.** `socket(PF_CAN, SOCK_RAW, CAN_RAW)` cannot succeed on macOS: `AF_CAN` is
  claimed here as 29, an unassigned hole in Darwin's `<sys/socket.h>`, so a user-space backend can
  service it later (SLCAN over a USB adapter, or a UDP bus for tests). Until that exists, packages
  built against these headers **compile and link but cannot open a bus**.

That is the point of the split: compiling is what unblocks the ~65 skip-list entries behind CAN, and
it can be done now; talking to hardware is a separate piece of work. For CANopen specifically the
backend may not even be needed — lely-core ships `io2/vcan.h`, a virtual CAN controller, and the
ros2_canopen stack names `io2/linux/can.hpp` in only three files.
