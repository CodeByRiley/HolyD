/* userspace/bin/holyd/ffi_linux.c , the Linux host for HolyD's natives.
 * On the 8th day, God said, let there be POSIX.
 * And there was POSIX.
 */

#include "ffi_platform.h"
#include "../../platform/sdl/window.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sched.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

int hdp_sleep_ms(long long ms) {
  if (ms < 0)
    ms = 0;

  for (;;) {
    hdp_sdl_pump();

    if (ms == 0)
      break;

    long long step = ms > 4 ? 4 : ms;

    struct timespec duration = {.tv_sec = 0, .tv_nsec = step * 1000000L};

    while (nanosleep(&duration, &duration) == -1) {
      if (errno != EINTR)
        return -1;
    }

    ms -= step;
  }

  return 0;
}

int hdp_yield(void) {
  hdp_sdl_pump();
  return sched_yield();
}

// Networking

int hdp_udp_socket(void) { return socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP); }
int hdp_udp_bind(int fd, unsigned int port) {
  struct sockaddr_in addr = {.sin_family = AF_INET,
                             .sin_port = htons((uint16_t)port),
                             .sin_addr.s_addr = INADDR_ANY};

  return bind(fd, (struct sockaddr *)&addr, sizeof(addr));
}

int hdp_udp_send(int fd, const void *buf, int len, const unsigned char ip[4],
                 unsigned port) {
  if (len < 0)
    return -1;

  struct sockaddr_in dest = {.sin_family = AF_INET,
                             .sin_port = htons((uint16_t)port)};

  memcpy(&dest.sin_addr.s_addr, ip, 4);

  return (int)sendto(fd, buf, (size_t)len, 0, (struct sockaddr *)&dest,
                     sizeof(dest));
}

int hdp_udp_recv(int fd, void *buf, int cap) {
  if (cap < 0)
    return -1;

  int bytes;

  do {
    bytes = (int)recvfrom(fd, buf, (size_t)cap, 0, NULL, NULL);
  } while (bytes < 0 && errno == EINTR);

  return bytes;
}

// Windowing
