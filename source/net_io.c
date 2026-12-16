#include "net_io.h"

#include <net/net.h>
#include <poll.h>
#include <sys/sys_time.h>
#include <sys/socket.h>

/* libnet uses BSD socket error numbers, independent of libc's errno. */
enum { NET_INTERRUPTED = 4, NET_WOULD_BLOCK = 35, NET_IN_PROGRESS = 36, NET_ALREADY = 37 };

uint64_t fenix_net_deadline(unsigned timeout_ms)
{
    return sys_time_get_system_time() + 1000ULL * timeout_ms;
}

bool fenix_net_retryable(int error)
{
    return error == NET_INTERRUPTED || error == NET_WOULD_BLOCK ||
           error == NET_IN_PROGRESS || error == NET_ALREADY;
}

static bool has_time(uint64_t deadline, const atomic_int *cancel)
{
    return (!cancel || !atomic_load(cancel)) && sys_time_get_system_time() < deadline;
}

int fenix_net_wait(int fd, short events, uint64_t deadline, const atomic_int *cancel)
{
    while (!cancel || !atomic_load(cancel)) {
        uint64_t now = sys_time_get_system_time();
        if (now >= deadline) break;
        uint64_t ms = (deadline - now + 999) / 1000;
        int interval = ms > 50 ? 50 : (int)ms;
        struct pollfd poll = { .fd = fd, .events = events };
        int result = netPoll(&poll, 1, interval);
        if (result > 0) return poll.revents;
        if (result < 0 && net_errno != NET_INTERRUPTED) break;
    }
    return -1;
}

ssize_t fenix_net_recv(int fd, void *buffer, size_t size, uint64_t deadline, const atomic_int *cancel)
{
    while (has_time(deadline, cancel)) {
        ssize_t count = netRecv(fd, buffer, size, 0);
        if (count >= 0) return count;
        if (!fenix_net_retryable(net_errno)) break;
        int events = fenix_net_wait(fd, POLLIN, deadline, cancel);
        if (events < 0 || (events & (POLLERR | POLLNVAL)) || !(events & (POLLIN | POLLHUP))) break;
    }
    return -1;
}

bool fenix_net_send_all(int fd, const void *buffer, size_t size, uint64_t deadline, const atomic_int *cancel)
{
    const unsigned char *next = buffer;
    while (size && has_time(deadline, cancel)) {
        ssize_t count = netSend(fd, next, size, 0);
        if (count > 0) {
            next += count;
            size -= (size_t)count;
            continue;
        }
        if (!count || !fenix_net_retryable(net_errno)) break;
        int events = fenix_net_wait(fd, POLLOUT, deadline, cancel);
        if (events < 0 || (events & (POLLERR | POLLNVAL | POLLHUP)) || !(events & POLLOUT)) break;
    }
    return size == 0;
}
