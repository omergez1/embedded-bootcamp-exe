/* server.c - chat server over a Unix domain socket.
 *
 * - Listens on SOCKET_PATH for clients.
 * - One detached thread per client; the main thread only accepts.
 * - A client's first line is its username; later lines are chat messages
 *   forwarded to all other clients.  Joins and departures are announced.
 * - At most MAX_CLIENTS at a time; extra clients are told and closed.
 * - SIGINT/SIGTERM: close every descriptor, remove the socket file, exit.
 */

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define SOCKET_PATH "/tmp/chat.sock"
#define BACKLOG     5
#define MAX_CLIENTS 8
#define NAME_LEN    32
#define LINE_LEN    512

/* One slot per possible client.  fd == -1 means the slot is free;
   name[0] == '\0' means connected but not registered yet.  */
struct client {
  int  fd;
  char name[NAME_LEN];
};

/* Shared by all threads, so every access goes through clients_mutex.  */
static struct client clients[MAX_CLIENTS];
static pthread_mutex_t clients_mutex = PTHREAD_MUTEX_INITIALIZER;

static int listen_fd = -1;

/* ------------------------------------------------------------------ */
/* Signals                                                            */
/* ------------------------------------------------------------------ */

/* With several threads, the kernel delivers SIGINT/SIGTERM to whichever
   thread it likes, so a "set a flag and let main clean up" handler would
   not reliably wake main out of accept().  Instead the handler does the
   cleanup itself, using only async-signal-safe calls (write, close,
   unlink, _exit) - no printf, no mutex.  */
static void on_signal (int sig)
{
  static const char msg[] = "\nserver: shutting down, cleaning up\n";
  int i;

  (void) sig;
  if (write (STDOUT_FILENO, msg, sizeof msg - 1) < 0) {
    /* nothing useful to do on error inside a handler */
  }
  for (i = 0; i < MAX_CLIENTS; i++)
    if (clients[i].fd != -1)
      close (clients[i].fd);      /* clients see EOF */
  if (listen_fd != -1)
    close (listen_fd);
  unlink (SOCKET_PATH);
  _exit (EXIT_SUCCESS);           /* exit the whole process, all threads */
}

static int setup_signals (void)
{
  struct sigaction sa;

  /* SIGINT and SIGTERM -> on_signal.  The mask blocks the other one
     while the handler runs, so cleanup can't be interrupted halfway.  */
  memset (&sa, 0, sizeof sa);
  sa.sa_handler = on_signal;
  sigemptyset (&sa.sa_mask);
  sigaddset (&sa.sa_mask, SIGINT);
  sigaddset (&sa.sa_mask, SIGTERM);
  sa.sa_flags = 0;
  if (sigaction (SIGINT, &sa, NULL) == -1 ||
      sigaction (SIGTERM, &sa, NULL) == -1)
    return -1;

  /* SIGPIPE: writing to a client that crashed would kill the whole
     server by default.  Ignore it; write() then just fails with EPIPE
     and that client's thread cleans it up.  */
  memset (&sa, 0, sizeof sa);
  sa.sa_handler = SIG_IGN;
  sigemptyset (&sa.sa_mask);
  if (sigaction (SIGPIPE, &sa, NULL) == -1)
    return -1;

  return 0;
}

/* ------------------------------------------------------------------ */
/* Sending                                                            */
/* ------------------------------------------------------------------ */

/* write() on a socket may write fewer bytes than asked: loop until done.  */
static int write_all (int fd, const char* buf, size_t len)
{
  while (len > 0) {
    ssize_t n = write (fd, buf, len);
    if (n == -1) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    buf += n;
    len -= (size_t) n;
  }
  return 0;
}

/* Send msg to every registered client except skip_fd (-1 = skip nobody).
   A failed write is ignored here: that client's own thread will see the
   disconnect on its next read() and clean up.  */
static void broadcast (const char* msg, int skip_fd)
{
  size_t len = strlen (msg);
  int i;

  pthread_mutex_lock (&clients_mutex);
  for (i = 0; i < MAX_CLIENTS; i++)
    if (clients[i].fd != -1 && clients[i].fd != skip_fd &&
        clients[i].name[0] != '\0')
      write_all (clients[i].fd, msg, len);
  pthread_mutex_unlock (&clients_mutex);
}

/* ------------------------------------------------------------------ */
/* Per-client thread                                                  */
/* ------------------------------------------------------------------ */

/* Handle one complete line (without its '\n') from the client in slot.  */
static void handle_line (int slot, int fd, char* line, char* name)
{
  char msg[NAME_LEN + LINE_LEN + 32];
  size_t len = strlen (line);

  if (len > 0 && line[len - 1] == '\r')   /* tolerate "\r\n" */
    line[--len] = '\0';

  if (name[0] == '\0') {
    /* First message = registration: it's the username.  */
    if (len == 0)
      return;                             /* ignore empty lines until named */
    strncpy (name, line, NAME_LEN - 1);
    name[NAME_LEN - 1] = '\0';

    pthread_mutex_lock (&clients_mutex);
    strcpy (clients[slot].name, name);    /* now broadcasts include them */
    pthread_mutex_unlock (&clients_mutex);

    printf ("server: '%s' joined (fd %d)\n", name, fd);
    snprintf (msg, sizeof msg, "*** %s joined the chat ***\n", name);
    broadcast (msg, fd);                  /* tell everyone else */
    snprintf (msg, sizeof msg, "*** welcome, %s ***\n", name);
    write_all (fd, msg, strlen (msg));    /* and greet the newcomer */
    return;
  }

  if (len == 0)
    return;                               /* don't forward empty lines */
  snprintf (msg, sizeof msg, "[%s] %s\n", name, line);
  broadcast (msg, fd);                    /* to everyone but the sender */
}

static void* client_thread (void* arg)
{
  int slot = (int) (long) arg;
  int fd = clients[slot].fd;    /* set by main before this thread started */
  char name[NAME_LEN] = "";     /* private copy, filled on registration */
  char buf[LINE_LEN];
  size_t used = 0;              /* bytes currently held in buf */
  char msg[NAME_LEN + 32];

  for (;;) {
    char* start;
    char* nl;
    ssize_t n = read (fd, buf + used, sizeof buf - 1 - used);

    if (n == -1 && errno == EINTR)
      continue;
    if (n <= 0)
      break;    /* 0 = client closed; -1 = error, e.g. client crashed */
    used += (size_t) n;

    /* A stream socket has no message boundaries: one read() may hold
       half a line or several lines.  Handle every complete line...  */
    start = buf;
    while ((nl = memchr (start, '\n', used - (size_t) (start - buf))) != NULL) {
      *nl = '\0';
      handle_line (slot, fd, start, name);
      start = nl + 1;
    }
    /* ...and keep an incomplete last line for the next read().  */
    used -= (size_t) (start - buf);
    memmove (buf, start, used);

    if (used == sizeof buf - 1) {   /* line too long for buf: send as is */
      buf[used] = '\0';
      handle_line (slot, fd, buf, name);
      used = 0;
    }
  }

  /* Disconnect (normal or crash): free the slot first, under the mutex,
     so no broadcast can write to this fd after it's closed.  */
  pthread_mutex_lock (&clients_mutex);
  close (fd);
  clients[slot].fd = -1;
  clients[slot].name[0] = '\0';
  pthread_mutex_unlock (&clients_mutex);

  if (name[0] != '\0') {
    printf ("server: '%s' left\n", name);
    snprintf (msg, sizeof msg, "*** %s left the chat ***\n", name);
    broadcast (msg, -1);
  } else {
    printf ("server: unregistered client on fd %d left\n", fd);
  }
  return NULL;
}

/* ------------------------------------------------------------------ */
/* main: setup + accept loop                                          */
/* ------------------------------------------------------------------ */

int main (void)
{
  struct sockaddr_un addr;
  pthread_attr_t attr;
  int i;

  /* Several threads print log lines: make stdout line-buffered so each
     line comes out whole and immediately, even when redirected to a file.  */
  setvbuf (stdout, NULL, _IOLBF, 0);

  for (i = 0; i < MAX_CLIENTS; i++) {
    clients[i].fd = -1;
    clients[i].name[0] = '\0';
  }

  /* First, before creating anything that needs cleaning up.  */
  if (setup_signals () == -1) {
    perror ("sigaction");
    return EXIT_FAILURE;
  }

  listen_fd = socket (AF_UNIX, SOCK_STREAM, 0);
  if (listen_fd == -1) {
    perror ("socket");
    return EXIT_FAILURE;
  }

  memset (&addr, 0, sizeof addr);
  addr.sun_family = AF_UNIX;
  strncpy (addr.sun_path, SOCKET_PATH, sizeof addr.sun_path - 1);

  /* Remove a stale socket file (e.g. from a server killed with -9),
     otherwise bind() fails with "Address already in use".  */
  unlink (SOCKET_PATH);

  if (bind (listen_fd, (struct sockaddr*) &addr, sizeof addr) == -1) {
    perror ("bind");
    close (listen_fd);
    return EXIT_FAILURE;
  }
  if (listen (listen_fd, BACKLOG) == -1) {
    perror ("listen");
    close (listen_fd);
    unlink (SOCKET_PATH);
    return EXIT_FAILURE;
  }

  /* Client threads are detached: nobody joins them, their resources
     are released automatically when they return.  */
  pthread_attr_init (&attr);
  pthread_attr_setdetachstate (&attr, PTHREAD_CREATE_DETACHED);

  printf ("server: listening on %s (pid %d), up to %d clients, Ctrl+C to stop\n",
          SOCKET_PATH, (int) getpid (), MAX_CLIENTS);

  for (;;) {
    pthread_t tid;
    int slot = -1;
    int client_fd = accept (listen_fd, NULL, NULL);   /* blocks */

    if (client_fd == -1) {
      if (errno != EINTR)
        perror ("accept");
      continue;
    }

    /* Find a free slot for the new client.  */
    pthread_mutex_lock (&clients_mutex);
    for (i = 0; i < MAX_CLIENTS; i++)
      if (clients[i].fd == -1) {
        slot = i;
        clients[i].fd = client_fd;
        clients[i].name[0] = '\0';
        break;
      }
    pthread_mutex_unlock (&clients_mutex);

    if (slot == -1) {
      /* Full: tell the client and close it right away.  */
      static const char full[] = "*** server is full, try again later ***\n";
      write_all (client_fd, full, sizeof full - 1);
      close (client_fd);
      printf ("server: rejected a client, server full\n");
      continue;
    }

    if (pthread_create (&tid, &attr, client_thread, (void*) (long) slot) != 0) {
      fprintf (stderr, "server: pthread_create failed\n");
      pthread_mutex_lock (&clients_mutex);
      close (client_fd);
      clients[slot].fd = -1;
      pthread_mutex_unlock (&clients_mutex);
    }
  }
  /* not reached: the process ends in on_signal() */
}
