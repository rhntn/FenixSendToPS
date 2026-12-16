#ifndef FENIX_NET_IO_H
#define FENIX_NET_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/types.h>

uint64_t fenix_net_deadline(unsigned timeout_ms);
bool fenix_net_retryable(int error);
int fenix_net_wait(int fd, short events, uint64_t deadline, const atomic_int *cancel);
ssize_t fenix_net_recv(int fd, void *buffer, size_t size, uint64_t deadline, const atomic_int *cancel);
bool fenix_net_send_all(int fd, const void *buffer, size_t size, uint64_t deadline, const atomic_int *cancel);

#endif
