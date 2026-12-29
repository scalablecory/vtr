/* A minimal epoll HTTP/1.1 server for decision 0030's comparison: one thread per worker,
 * each with its own SO_REUSEPORT listener and epoll set; every request (a head ending in
 * CR LF CR LF; no body) gets the same fixed response, kept alive. It does what the vtr
 * server must do to answer (find the head's end, write the response) and nothing it need
 * not (no parsing beyond that, no validation): the floor for the kernel socket path.
 *
 *   epoll_server PORT WORKERS BODY_BYTES
 *
 * The response mirrors the web app's headers (Server, Date, Content-Type, Content-Length)
 * with a body of BODY_BYTES; the Date is fixed (the web app formats it per response).
 * Benchmark tooling only: built by run.py into build/compare/, never part of vtr. */
#define _GNU_SOURCE
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

static char response[1024];
static size_t response_len;
static int port;

struct conn {
  int fd;
  size_t used;
  char buf[4096];
};

static void* worker(void* arg) {
  (void)arg;
  int listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
  int one = 1;
  setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  setsockopt(listener, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((unsigned short)port)};
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(listener, (struct sockaddr*)&a, sizeof a) < 0 || listen(listener, 1024) < 0) {
    perror("listen");
    exit(1);
  }
  int ep = epoll_create1(0);
  struct epoll_event ev = {.events = EPOLLIN, .data.ptr = NULL};
  epoll_ctl(ep, EPOLL_CTL_ADD, listener, &ev);
  struct epoll_event events[64];
  for (;;) {
    int n = epoll_wait(ep, events, 64, -1);
    for (int i = 0; i < n; ++i) {
      if (!events[i].data.ptr) { /* the listener */
        for (;;) {
          int fd = accept4(listener, NULL, NULL, SOCK_NONBLOCK);
          if (fd < 0)
            break;
          struct conn* c = calloc(1, sizeof *c);
          c->fd = fd;
          struct epoll_event ce = {.events = EPOLLIN, .data.ptr = c};
          epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ce);
        }
        continue;
      }
      struct conn* c = events[i].data.ptr;
      ssize_t r = read(c->fd, c->buf + c->used, sizeof c->buf - c->used);
      if (r <= 0) {
        close(c->fd);
        free(c);
        continue;
      }
      c->used += (size_t)r;
      /* Answer each complete head (pipelined ones too). */
      for (;;) {
        char* end = memmem(c->buf, c->used, "\r\n\r\n", 4);
        if (!end)
          break;
        size_t head = (size_t)(end - c->buf) + 4;
        if (write(c->fd, response, response_len) < 0)
          break;
        memmove(c->buf, c->buf + head, c->used - head);
        c->used -= head;
      }
      if (c->used == sizeof c->buf) { /* a head over 4 KiB: drop the connection */
        close(c->fd);
        free(c);
      }
    }
  }
  return NULL;
}

int main(int argc, char** argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: %s PORT WORKERS BODY_BYTES\n", argv[0]);
    return 2;
  }
  port = atoi(argv[1]);
  int workers = atoi(argv[2]), body = atoi(argv[3]);
  response_len = (size_t)snprintf(response, sizeof response,
                                  "HTTP/1.1 200 OK\r\nServer: vtr\r\nDate: Wed, 09 Dec 2026 "
                                  "00:00:00 GMT\r\nContent-Type: text/plain; charset=utf-8\r\n"
                                  "Content-Length: %d\r\n\r\n",
                                  body);
  memset(response + response_len, 'x', (size_t)body);
  response_len += (size_t)body;
  pthread_t t[64];
  for (int i = 0; i < workers && i < 64; ++i)
    pthread_create(&t[i], NULL, worker, NULL);
  printf("ready\n");
  fflush(stdout);
  pthread_join(t[0], NULL);
  return 0;
}
