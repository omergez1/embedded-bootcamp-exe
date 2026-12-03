# Chat server and client (Unix domain sockets)

A multi-client chat over a local `AF_UNIX` stream socket at `/tmp/chat.sock`.

## Task

**Server** (`server.c`)
- Create a Unix domain socket, remove any stale socket file, bind to `/tmp/chat.sock`
  and listen. Clean up descriptors and the socket file on SIGINT/SIGTERM.
- Accept clients, track active connections, reject clients when full.
- Register each client's first message as their username, announce joins and
  departures, and forward chat messages to the other clients.
- Handle client disconnects and crashes without affecting the other clients.

**Client** (`client.c`)
- Connect to `/tmp/chat.sock` with a username from the command line and send it as
  the registration message.
- Receive and print messages while reading and sending the user's input.
- Keep incoming messages from garbling the prompt.
- Exit cleanly on `/quit`, on stdin EOF, or when the server closes the connection.

## Design

Uses only the mechanisms from the course: sockets, POSIX threads, mutexes and signals.

- **Server:** the main thread blocks in `accept()`. Each client gets a detached thread
  that reads its lines. A table of up to 8 clients is shared by all threads and
  protected by a mutex. `SIGPIPE` is ignored so a crashed client can't kill the server.
- **Client:** a receiver thread prints what comes from the socket while the main thread
  reads stdin. A mutex around console output keeps the two from mixing.
- Stream sockets have no message boundaries, so both sides split the data into lines
  themselves.

## Build

```bash
make          # builds server and client
make clean
```

## Test

```bash
./server                 # terminal 1 (Ctrl+C to stop)
./client alice           # terminal 2
./client bob             # terminal 3
```

Type in one client and the line appears in the others. Try `/quit`, Ctrl+D, killing a
client with `kill -9`, and stopping the server while clients are connected.
