/* SPDX-License-Identifier: AGPL-3.0-only */
#pragma once
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

// The probe tests must never open a real network socket.
#define socket probe_socket
#define setsockopt probe_setsockopt
#define bind probe_bind
#define connect probe_connect
#define send probe_send
#define recv probe_recv
#define close probe_close
int probe_socket(int domain, int type, int protocol);
int probe_setsockopt(int fd, int level, int option, const void *value, socklen_t size);
int probe_bind(int fd, const struct sockaddr *address, socklen_t size);
int probe_connect(int fd, const struct sockaddr *address, socklen_t size);
ssize_t probe_send(int fd, const void *buffer, size_t size, int flags);
ssize_t probe_recv(int fd, void *buffer, size_t size, int flags);
int probe_close(int fd);
