#ifndef WRAPPER_H
#define WRAPPER_H

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static inline void fail(const char *msg)
{
    perror(msg);
    exit(EXIT_FAILURE);
}

static inline void fatal(const char *msg)
{
    fprintf(stderr, "%s\n", msg);
    exit(EXIT_FAILURE);
}

static inline unsigned short port(const char *s)
{
    char *end;
    long n = strtol(s, &end, 10);

    if (*s == '\0' || *end != '\0' || n < 1 || n > 65535)
    {
        fprintf(stderr, "Invalid port: %s\n", s);
        exit(EXIT_FAILURE);
    }

    return (unsigned short)n;
}

static inline int Socket(int family, int type, int protocol)
{
    int fd = socket(family, type, protocol);

    if (fd < 0)
        fail("socket");
    if (fd == 0 || fd >= FD_SETSIZE)
        fatal("Unsupported socket descriptor for cblib");

    return fd;
}

static inline void Bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    if (bind(fd, addr, len) < 0)
        fail("bind");
}

static inline void Connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    if (connect(fd, addr, len) < 0)
        fail("connect");
}

static inline void Inet_pton(int family, const char *ip, void *addr)
{
    int result = inet_pton(family, ip, addr);

    if (result < 0)
        fail("inet_pton");
    if (result == 0)
        fatal("Expected an IPv4 address");
}

/* A UDP send error may be temporary (e.g. ICMP Port Unreachable). */
static inline void Send(int fd, const void *buf, size_t len)
{
    ssize_t n;
    do {
        n = send(fd, buf, len, 0);
    } while (n < 0 && errno == EINTR);

    if (n < 0)
        perror("send");
    else if ((size_t)n != len)
        fputs("Incomplete UDP send\n", stderr);
}

static inline ssize_t Recv(int fd, void *buf, size_t len)
{
    ssize_t n;
    do {
        n = recv(fd, buf, len, 0);
    } while (n < 0 && errno == EINTR);

    if (n < 0)
        perror("recv");

    return n;
}

static inline ssize_t Read(int fd, void *buf, size_t len)
{
    ssize_t n;
    do {
        n = read(fd, buf, len);
    } while (n < 0 && errno == EINTR);

    if (n < 0)
        fail("read");

    return n;
}

#endif
