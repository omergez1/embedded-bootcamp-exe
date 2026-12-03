/* client.c - chat client for server.c.
 *
 * Usage: ./client <username>
 *
 * - Connects to SOCKET_PATH and sends the username as the first line
 *   (the registration message).
 * - Receiver thread: reads messages from the socket and prints them.
 * - Main thread: reads lines from stdin and sends them to the server.
 * - Both threads print to the console, so a mutex keeps their output
 *   from mixing: an incoming message erases the "> " prompt, prints
 *   itself, then puts the prompt back.
 * - Exits cleanly on "/quit", on stdin EOF (Ctrl+D), or when the server
 *   closes the connection.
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
#define LINE_LEN    512

static const char PROMPT[] = "> ";

static int sock_fd = -1;
static pthread_mutex_t out_mutex = PTHREAD_MUTEX_INITIALIZER;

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

/* Print one line from the server without garbling the prompt.
   "\r" goes back to the start of the line and "\033[K" (a standard
   terminal escape code) erases it, so the "> " prompt disappears, the
   message takes its place, and the prompt is drawn again below it.  */
static void print_incoming (const char* line)
{
  pthread_mutex_lock (&out_mutex);
  printf ("\r\033[K%s\n%s", line, PROMPT);
  fflush (stdout);
  pthread_mutex_unlock (&out_mutex);
}

/* Receiver thread: socket -> stdout.  */
static void* receiver (void* arg)
{
  char buf[LINE_LEN];
  size_t used = 0;

  (void) arg;
  for (;;) {
    char* start;
    char* nl;
    ssize_t n = read (sock_fd, buf + used, sizeof buf - 1 - used);

    if (n == -1 && errno == EINTR)
      continue;
    if (n <= 0) {
      /* 0 = server closed the connection (or crashed: same EOF).  */
      pthread_mutex_lock (&out_mutex);
      printf ("\r\033[K*** disconnected from server ***\n");
      fflush (stdout);
      pthread_mutex_unlock (&out_mutex);
      close (sock_fd);
      /* _exit, not exit: the main thread is blocked in fgets() holding
         stdin's lock, and exit() would wait for that lock while closing
         stdio streams -> deadlock.  _exit ends the process (all threads)
         at once; stdout was already flushed above.  */
      _exit (EXIT_SUCCESS);
    }
    used += (size_t) n;

    /* No message boundaries on a stream socket: print complete lines
       only, keep a partial last line for the next read().  */
    start = buf;
    while ((nl = memchr (start, '\n', used - (size_t) (start - buf))) != NULL) {
      *nl = '\0';
      print_incoming (start);
      start = nl + 1;
    }
    used -= (size_t) (start - buf);
    memmove (buf, start, used);

    if (used == sizeof buf - 1) {   /* line too long for buf */
      buf[used] = '\0';
      print_incoming (buf);
      used = 0;
    }
  }
  return NULL;
}

int main (int argc, char* argv[])
{
  struct sockaddr_un addr;
  struct sigaction sa;
  pthread_t rx;
  char line[LINE_LEN];

  if (argc != 2 || argv[1][0] == '\0') {
    fprintf (stderr, "usage: %s <username>\n", argv[0]);
    return EXIT_FAILURE;
  }

  /* If the server disappears, a write() would raise SIGPIPE and kill us
     silently.  Ignore it: write() returns -1/EPIPE and we exit cleanly.  */
  memset (&sa, 0, sizeof sa);
  sa.sa_handler = SIG_IGN;
  sigemptyset (&sa.sa_mask);
  sigaction (SIGPIPE, &sa, NULL);

  /* Connect: AF_UNIX + SOCK_STREAM to the server's socket file.  */
  sock_fd = socket (AF_UNIX, SOCK_STREAM, 0);
  if (sock_fd == -1) {
    perror ("socket");
    return EXIT_FAILURE;
  }
  memset (&addr, 0, sizeof addr);
  addr.sun_family = AF_UNIX;
  strncpy (addr.sun_path, SOCKET_PATH, sizeof addr.sun_path - 1);

  if (connect (sock_fd, (struct sockaddr*) &addr, sizeof addr) == -1) {
    perror ("connect (is the server running?)");
    close (sock_fd);
    return EXIT_FAILURE;
  }

  /* Registration message: the username, as the first line.  */
  snprintf (line, sizeof line, "%s\n", argv[1]);
  if (write_all (sock_fd, line, strlen (line)) == -1) {
    perror ("write");
    close (sock_fd);
    return EXIT_FAILURE;
  }

  /* Start receiving in the background.  */
  if (pthread_create (&rx, NULL, receiver, NULL) != 0) {
    fprintf (stderr, "pthread_create failed\n");
    close (sock_fd);
    return EXIT_FAILURE;
  }

  /* Main thread: stdin -> socket.  */
  for (;;) {
    pthread_mutex_lock (&out_mutex);
    fputs (PROMPT, stdout);
    fflush (stdout);
    pthread_mutex_unlock (&out_mutex);

    if (fgets (line, sizeof line, stdin) == NULL)
      break;                              /* EOF: Ctrl+D or end of input */
    if (strcmp (line, "/quit\n") == 0 || strcmp (line, "/quit") == 0)
      break;
    if (strcmp (line, "\n") == 0)
      continue;                           /* skip empty lines */

    if (write_all (sock_fd, line, strlen (line)) == -1) {
      perror ("write");
      break;
    }
  }

  /* Closing the socket is how the server learns we left: its read()
     returns 0.  Returning from main ends the receiver thread too.  */
  pthread_mutex_lock (&out_mutex);
  printf ("\r\033[Kbye\n");
  fflush (stdout);
  pthread_mutex_unlock (&out_mutex);
  close (sock_fd);
  return EXIT_SUCCESS;
}
