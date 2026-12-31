# shuttle

**A concurrent TCP file server in C, with its own wire protocol, a thread pool, per-file locking, a network probe to measure it, and a read-only UNIX v6 file system as a second storage backend.**

C11 and POSIX only (sockets, `poll`, pthreads, `*at()` file calls). No dependencies. Builds with
`-Wall -Wextra -Wpedantic -Werror` on macOS (clang) and Linux (gcc), and the whole test suite
runs clean under AddressSanitizer, UBSan and ThreadSanitizer.

## Try it

```sh
make                                          # builds into build/
mkdir -p /tmp/served
build/shuttled -d /tmp/served -p 7070 &       # pool of 8 workers by default

build/shuttle 127.0.0.1:7070 put big.iso      # atomic upload, CRC-checked
build/shuttle 127.0.0.1:7070 ls
build/shuttle 127.0.0.1:7070 get big.iso -o copy.iso
build/shuttle 127.0.0.1:7070 get big.iso -o copy.iso --resume   # continue a partial file
build/shuttle 127.0.0.1:7070 get ../etc/passwd                  # refused: bad file name

build/shuttled --v6-image disk.img -p 7072 &  # serve a UNIX v6 disk image, read-only
build/shuttle 127.0.0.1:7072 get usr/doc/readme
build/v6dump disk.img ls -R                   # inspect the image directly

build/shuttle-probe udp-echo -p 7071 &
build/shuttle-probe latency 127.0.0.1:7071 -n 1000 -i 1
build/shuttle-probe throughput 127.0.0.1:7071 -s 1G

make test     # unit + integration tests
make asan     # everything again under AddressSanitizer + UBSan
make tsan     # concurrency tests under ThreadSanitizer
make bench    # pool vs thread-per-client, on loopback
```

```
$ build/shuttle 127.0.0.1:7070 put big.iso
put big.iso: 256.0 MiB in 0.194 s (1387.0 MB/s), crc32 9718eeee
$ build/shuttle 127.0.0.1:7070 ls
        3468  2026-11-15 03:08  Makefile
   268435456  2026-11-15 03:08  big.iso
```

The server logs one line per request:

```
2026-11-15T02:08:10.877Z 127.0.0.1:57208 GET big.iso 268435456B ok 197.03ms
2026-11-15T02:08:10.881Z 127.0.0.1:57212 GET ../etc/passwd 0B bad file name 0.01ms
2026-11-15T02:08:11.348Z shuttled: SIGTERM received: refusing new connections, draining
2026-11-15T02:08:11.349Z shuttled: stopped: 8 connections, 9 requests, 256.0 MiB in, 256.0 MiB out
```

## What it is

Three programs, a load generator and a disk-image tool share one small library:

| program         | role |
|-----------------|------|
| `shuttled`      | the file server: `shuttled -d DIR \| --v6-image IMG -p PORT -t THREADS -q QUEUE [--thread-per-client]` |
| `shuttle`       | the client: `shuttle HOST:PORT ls \| stat F \| get F [-o OUT] [--resume] \| put F \| rm F \| ping` |
| `shuttle-probe` | network measurements: UDP echo, RTT / jitter / loss / reordering, TCP throughput |
| `shuttle-load`  | closed-loop load generator used by the benchmark |
| `v6dump`        | UNIX v6 image inspector: `v6dump IMG info \| ls [-R] [PATH] \| cat PATH \| stat PATH` |

## Architecture

```
            shuttle (client)                                 shuttled (server)
   +--------------------------------+            +--------------------------------------------------+
   | main.c: command table          |            |  main thread                 signal thread       |
   |   ls stat get put rm ping      |            |  poll(listen fd, wake pipe)  sigwait(INT, TERM)  |
   | client.c: requests, transfers, |    TCP     |  accept() ------+             | on signal:       |
   |   CRC-32, resume, rate limit   |<---------->|                 |             | stop flag,       |
   +--------------------------------+  frames    |                 v             | write wake pipe, |
                                                 |   bounded queue (mutex,       | close the queue  |
            shuttle-probe                        |   not_empty / not_full)       v                  |
   +--------------------------------+            |         |  |  |                                  |
   | latency: UDP probes, RTT,      |    UDP     |   worker threads x N  (or one thread per client) |
   |   jitter, loss, reordering     |<---------->|         |                                        |
   | throughput: timed TCP bulk     |            |   serve_connection: read frame, dispatch[opcode] |
   | udp-echo: echo + TCP sink      |            |         |                                        |
   +--------------------------------+            |   handlers: PING LIST STAT GET PUT DELETE        |
                                                 |      |              |               |            |
                                                 |   path check    lock table      storage backend  |
                                                 |   (one name,    (rwlock per     (table of        |
                                                 |   or a path)     file name)      functions)      |
                                                 |                             /           \        |
                                                 |                     directory store  v6 image    |
                                                 |                     (dirfd, *at(),   (src/v6,    |
                                                 |                     temp+fsync+      read-only)  |
                                                 |                     rename)                      |
                                                 +--------------------------------------------------+

   shared library: protocol (frame codec) - wire (frame I/O) - net (read_full / write_full,
                   sockets, timeouts) - crc32 - stats (percentiles, jitter) - util (clocks, sizes)
                   v6: read-only UNIX v6 file system (superblock, inodes, block map,
                   directories, path lookup), also used by the v6dump tool
```

## Protocol

Binary and length-prefixed. Every frame is a 16-byte header (magic `0x5348`, version, opcode,
flags, status, payload length, request id; network byte order) followed by at most 256 KiB of
payload. Operations: `PING`, `LIST`, `STAT`, `GET` with an offset so downloads can resume, `PUT`
streamed in 64 KiB `DATA` chunks, and `DELETE`. Every transfer ends with an `END` from the
sender and an `ACK` from the receiver, both carrying the byte count and a CRC-32 (implemented
here, slicing-by-8, checked against the standard vectors). Errors are explicit status codes.

Decoders never trust a length: the header is validated before any payload byte is read, a
length above the limit is refused on the spot, name lengths are bounds-checked against the
payload, and trailing bytes are an error. See **[PROTOCOL.md](PROTOCOL.md)** for the byte layout,
the message sequences and the status codes.

## Concurrency design

**Thread pool.** A fixed set of workers pops accepted sockets from a bounded ring buffer guarded
by one mutex and two condition variables, `not_empty` and `not_full`. When all workers are busy
and the queue is full, the accept loop blocks, so overload turns into backpressure (clients wait
in the kernel's listen backlog) instead of unbounded memory or thread growth. Waits are in
`while` loops, so spurious wake-ups are harmless. `--thread-per-client` swaps the pool for one
detached thread per connection, tracked by a counter and a condition variable so that shutdown
can wait for them; the benchmark compares the two.

**Per-file reader-writer locks.** A hash table of chained linked lists maps each file name in
use to a `pthread_rwlock_t` and a reference count. The table mutex is held only to find or insert
an entry and bump its count; the request then blocks on that file's own rwlock, so traffic on one
file never delays another. Downloads take the lock shared and run concurrently; `DELETE` and the
commit step of `PUT` take it exclusively. The count includes threads still waiting, so an entry
is unlinked and freed exactly when the last user releases it, and the table only ever holds names
in use (the unit test checks it returns to zero). On glibc the locks are created
writer-preferring, so a stream of downloads cannot starve an upload forever.

**Atomic uploads.** A `PUT` streams into a fresh `.shuttle-tmp-*` file with no lock held, then
`fsync`s it, takes the exclusive lock and `renameat`s it over the target, then `fsync`s the
directory. `rename` swaps the directory entry in one step, so a reader sees either the whole old
file or the whole new one; a reader that opened the old file keeps reading the old inode. If the
CRC or the byte count is wrong, or the client vanishes mid-upload, the temporary file is deleted
on the spot and the previous version is untouched. Leftovers from a crash are swept at start-up.

**Signals and shutdown.** `SIGINT` and `SIGTERM` are blocked with `pthread_sigmask` before any
thread is created, so every thread inherits the mask, and a dedicated thread receives them with
`sigwait`. No code runs in an asynchronous signal handler. On the first signal it sets a stop
flag, writes one byte into a pipe that is never drained, and closes the work queue. The accept
loop is `poll`ing that pipe next to the listening socket: it wakes up, closes the listening
socket (new connections are refused from then on) and joins the pool. Workers finish the request
in flight; an idle connection, which is also `poll`ing the pipe, is closed at once. Queued
connections that already sent a request are served before their worker exits. When everything is
joined the server frees the lock table, closes the store and exits with status 0. A second signal
exits immediately.

**Dispatch.** Handlers are looked up in a table of function pointers indexed by opcode, the same
pattern the client uses for its sub-commands; listings walk the store with a visitor callback.
Storage is a second table of function pointers (next section).

## Serving a UNIX v6 disk image

`shuttled --v6-image disk.img` serves a Sixth Edition UNIX file system image instead of a
directory, read-only, with nested paths: `shuttle get usr/doc/readme` resolves `usr`, then `doc`,
then `readme` through the image's own directories. The image is read by `src/v6/`, a
self-contained library written from the public on-disk format (documented byte by byte in
**[docs/UNIX-V6.md](docs/UNIX-V6.md)**): 512-byte sectors with the superblock in sector 1, 32-byte
inodes numbered from 1 with the root at inode 1, small files with 8 direct block addresses,
large files with 7 indirect blocks and a double indirect one in the last address, and 16-byte
directory entries with 14-byte names. `v6dump` is a small command-line front end to the same
library:

```
$ v6dump disk.img ls -R
/:
    2  drwxr-xr-x  2   0   0       48  2026-12-10 11:00  etc/
    4  drwxr-xr-x  5   0   0       80  2026-12-10 11:00  usr/

/etc:
    3  -rw-r--r--  1   0   0       47  2026-12-10 11:00  motd

/usr:
    5  drwxr-xr-x  2   0   0       64  2026-12-10 11:00  doc/
    8  drwxr-xr-x  2   0   0       48  2026-12-10 11:00  lib/
   10  drwxr-xr-x  3   0   0       48  2026-12-10 11:00  src/

/usr/doc:
    6  -rw-r--r--  1   0   0     9536  2026-12-10 11:00  protocol.md
    7  -rw-r--r--  1   0   0       75  2026-12-10 11:00  readme

/usr/lib:
    9  -rw-r--r--  1   0   0  1048576  2026-12-10 11:00  blob.bin

/usr/src:
   11  drwxr-xr-x  2   0   0       64  2026-12-10 11:00  shuttle/

/usr/src/shuttle:
   12  -rw-r--r--  1   0   0     2200  2026-12-10 11:00  crc32.c
   13  -rw-r--r--  1   0   0     7296  2026-12-10 11:00  protocol.c
$ v6dump disk.img stat /usr/lib/blob.bin | sed -n 3p
  type: regular file, large (indirect blocks)
```

The same image through the server and the ordinary client (`ls` shows full paths):

```
$ shuttled --v6-image disk.img -p 7099 &
$ shuttle 127.0.0.1:7099 ls
          47  2026-12-10 12:00  etc/motd
        9536  2026-12-10 12:00  usr/doc/protocol.md
          75  2026-12-10 12:00  usr/doc/readme
     1048576  2026-12-10 12:00  usr/lib/blob.bin
        2200  2026-12-10 12:00  usr/src/shuttle/crc32.c
        7296  2026-12-10 12:00  usr/src/shuttle/protocol.c
$ shuttle 127.0.0.1:7099 put blob.bin -o usr/new
shuttle: put usr/new: read-only store
$ shuttle 127.0.0.1:7099 get usr/../etc/motd
shuttle: get usr/../etc/motd: bad file name
```

(`v6dump` prints times in UTC, the client in local time.)

**How it plugs in.** The handlers never touch storage directly: they call through a
`backend_ops` table (`list`, `stat`, `open_read` / `read` / `close_read`, `put_begin` /
`put_write` / `put_finish` / `put_publish` / `put_end`, `remove`), and the server picks the
implementation at start-up. The directory backend wraps the existing store unchanged; the v6
backend maps each call onto the library and answers `PUT` and `DELETE` with a dedicated
`E_READ_ONLY` status, before the client sends any data. Reads are positional on both, so a
resumed download starts at its offset, and the per-name lock table, the CRC-checked transfers and
the logging are shared as they are. A flag in the table tells the handlers which name rule to
apply: one component for a directory, a `/`-separated path for an image, where every component
follows the same rules, so `..`, `.` and empty components are refused before the image is
touched, and resolution always starts at the image's root.

**Never trusting the image.** v6 has no magic number, so the superblock is accepted only if it is
consistent (inode table and data zone sizes, free-list caches within bounds, an image file at
least as long as the volume) and the root is an allocated directory. Every sector, inode and block
number read from the image, at every level of indirection, is range-checked; sizes are checked
against the addressing mode and the volume; directory walks remember every directory they enter
and stop on a second visit, which is how a crafted loop is caught, and stop below 64 levels.
Damage found while serving fails that one request with `E_IO`. A mounted image is immutable and
read only with `pread`, with each reader keeping its own position and its own copy of the last
indirect blocks, so concurrent downloads share nothing mutable.

## Robustness

* **Path safety.** Names must be one path component of 1 to 255 bytes: no `/` or `\`, no NUL
  byte, no leading `.` (so no `..`, no hidden files, no clash with temp files), no control
  characters. On a v6 image the same rules apply to every component of a path. All file access is relative to a directory descriptor (`openat`, `fstatat`,
  `renameat`, `unlinkat`) with `O_NOFOLLOW`, so a symlink planted in the directory cannot lead
  outside it, and a FIFO cannot block a worker.
* **Hostile peers.** Garbage, bad magic, unknown versions, 4 GiB length fields, truncated
  frames and half-finished uploads are all refused with an explicit status, and the server keeps
  serving everyone else.
* **Timeouts.** `SO_RCVTIMEO` / `SO_SNDTIMEO` bound every read and write inside a request, so a
  client that stalls mid-frame cannot pin a worker; idle connections are closed after a minute.
* **Partial I/O.** `read_full` and `write_full` loop over short transfers and `EINTR`, and turn
  a peer that closes mid-frame into an error. `SIGPIPE` is avoided per socket (`SO_NOSIGPIPE` on
  macOS, `MSG_NOSIGNAL` on Linux) and ignored process-wide as a second line of defence.

## Measurements

All numbers below are real runs of `make bench` on an **Apple M3 Pro** (`sysctl -n
machdep.cpu.brand_string`), 11 logical CPUs, macOS (Darwin 27.2), over **loopback
(127.0.0.1)**: they measure the server's CPU and synchronisation costs, not a network.

Workload: `shuttle-load` runs a closed loop of 8000 operations per cell, file sizes 4 KiB,
64 KiB and 1 MiB picked uniformly, 25% uploads (each one fsync'ed and renamed), and **one TCP
connection per operation**, so latency includes connecting and waiting in the server's queue.
Median of 5 runs per cell. Server logging off (`-s`).

Aggregate throughput (MB/s, 10^6 bytes/s):

| clients | pool, 4 workers | pool, 16 workers | thread per client |
|---:|---:|---:|---:|
| 1 | 900 | 1017 | 904 |
| 4 | 2896 | 2603 | 2679 |
| 16 | 2544 | 2508 | 3258 |
| 64 | 2682 | 2447 | 2668 |

Latency percentiles:

| model | clients | ops/s | MB/s | GET p50 ms | GET p99 ms | PUT p50 ms | PUT p99 ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| pool, 4 workers | 1 | 2386 | 900 | 0.15 | 0.96 | 0.39 | 1.74 |
| pool, 4 workers | 4 | 7723 | 2896 | 0.21 | 1.23 | 0.46 | 1.96 |
| pool, 4 workers | 16 | 6738 | 2544 | 1.77 | 3.61 | 2.09 | 5.80 |
| pool, 4 workers | 64 | 6933 | 2682 | 8.38 | 19.23 | 8.71 | 24.69 |
| pool, 16 workers | 1 | 2697 | 1017 | 0.13 | 0.73 | 0.30 | 2.00 |
| pool, 16 workers | 4 | 6943 | 2603 | 0.20 | 1.12 | 0.45 | 8.88 |
| pool, 16 workers | 16 | 6641 | 2508 | 0.68 | 3.87 | 2.83 | 30.13 |
| pool, 16 workers | 64 | 6326 | 2447 | 6.69 | 24.72 | 15.12 | 36.59 |
| thread per client | 1 | 2399 | 904 | 0.15 | 0.89 | 0.40 | 1.59 |
| thread per client | 4 | 7144 | 2679 | 0.23 | 1.35 | 0.49 | 2.91 |
| thread per client | 16 | 8629 | 3258 | 0.74 | 11.33 | 1.40 | 29.39 |
| thread per client | 64 | 6899 | 2668 | 1.83 | 55.36 | 8.10 | 80.15 |

No operation failed in any run.

What this run shows:

* **Throughput saturates at about 4 concurrent clients** on this machine, around 2.5 to
  3 GB/s whatever the model. Past that point the extra threads only compete for the same cores.
* **The models trade median against tail latency.** With 64 clients, the 4-worker pool keeps
  only 4 requests in service and queues the rest: a high median (8.4 ms for a GET, mostly
  waiting) but a tight tail (19 ms p99). Thread-per-client starts everyone at once: a low median
  (1.8 ms) and a tail three times worse (55 ms p99 GET, 80 ms p99 PUT), from 64 runnable threads
  sharing 11 cores. Bounding concurrency is what buys predictable latency.
* **More workers is not free.** 16 workers did not beat 4 on throughput here, and PUT tails
  grew: concurrent `fsync`s and renames contend in the filesystem.
* **A single stream runs at about 1.4 GB/s** (the 256 MiB transfer above). The software CRC-32,
  computed on both ends, runs at 2.2 GB/s per core and is the main per-stream cost; the raw
  loopback TCP ceiling measured by the probe below is about 14 GB/s.
* **Caveat:** this is a laptop with performance and efficiency cores and background activity.
  Within a cell, throughput varied between runs by 31% (median) and up to 85%, so differences
  of a few hundred MB/s between models are within noise; the latency pattern was consistent
  across runs.

The probe on the same machine (`bench/out/probe.txt`):

```
$ shuttle-probe latency 127.0.0.1:52217 -n 2000 -i 0.5
probing 127.0.0.1:52217 with 2000 UDP datagrams of 64 bytes, one every 0.50 ms
sent 2000, received 2000, loss 0.00%, duplicates 0, reordered 0
rtt min/avg/p50/p99/max = 0.021/0.104/0.093/0.218/1.218 ms
jitter (RFC 3550) = 0.030 ms
one-way estimate (gettimeofday on both ends, needs synchronised clocks): forward 0.065 ms, return 0.039 ms

$ shuttle-probe throughput 127.0.0.1:52217 -s 2G
sent 2.0 GiB to 127.0.0.1:52217 in 0.148 s: 14488.0 MB/s (115.90 Gbit/s)
receiver counted 2147483648 bytes in 0.148 s: 14502.2 MB/s
```

The latency probe sends timestamped, sequenced UDP datagrams at a fixed interval and computes
RTT from the sender's `CLOCK_MONOTONIC` only, so it is exact regardless of clock offsets. Over
UDP a lost packet is reported as loss instead of being hidden by TCP retransmission, and
duplicates and reordering are counted from the sequence numbers. The one-way split uses
`gettimeofday` on both ends and is only meaningful with synchronised clocks (trivially true on
loopback). All intervals in the project are measured with `CLOCK_MONOTONIC`.

## Testing

* **Unit tests** (`tests/unit/`, a 100-line home-made harness): CRC-32 against published vectors
  and a bit-by-bit reference for every length and alignment; frame and payload round-trips, every
  truncated prefix of a frame, oversized lengths, bad magic and versions; `read_full` with a
  writer dribbling 1 to 7 bytes at a time, signals interrupting a blocked read (`EINTR`), EOF in
  the middle of a message, receive timeouts, writing to a closed peer; path sanitisation; the
  bounded queue with 4 producers and 4 consumers moving 80,000 items (each delivered exactly
  once, the bound never exceeded); the pool draining on close; the lock table (8 readers proven
  to hold the shared lock at the same time, writers excluding everyone with no lost update on an
  unprotected counter, reference counts back to zero); the store (atomic publish seen by an
  already-open reader, abort and sweep of temp files, symlinks and FIFOs refused); percentiles and
  RFC 3550 jitter; the v6 library on images built byte by byte in the test (superblock and inode
  decoding, block mapping at the 8-block, 1792-block and 2048-block boundaries, the sector reader at
  odd offsets, holes, path lookup with 14-byte names, `ls -R` walk order) and on damaged ones
  (truncated, garbage or inconsistent superblock, out-of-range direct, indirect and double indirect
  blocks, impossible sizes, directory loops, a 70-level tree, and 400 randomly corrupted images
  that must never crash), plus 8 threads reading one mounted image at once.
* **Integration tests** (`tests/integration/`, bash and Python standard library, each on a
  kernel-assigned port in a private temp directory): put/get round-trips of 0 B, 1 B, 1 MiB and
  64 MiB checked with `cmp`; `ls`, `stat`, `rm`, `ping` and their errors; a download killed with
  `SIGKILL` and resumed with `--resume`; 32 clients downloading one file while another overwrites
  it five times, for each server model, where every download must be byte-identical to either the
  old or the new version; a dozen malicious names (`..`, absolute paths, NUL, over-long, control
  characters, planted symlink) refused by every operation; a raw-socket client sending garbage,
  wrong versions, 4 GiB lengths, truncated or stalled frames, bad CRCs, oversized and abandoned
  uploads, after which the server still answers and no temp file remains; `SIGTERM` with a
  throttled download, a throttled upload and an idle connection in flight, where new connections
  must be refused, both transfers must complete intact and the server must exit 0; the probe
  reporting 0% loss on loopback; the load generator against both models. For v6, a separate image
  builder in Python (`tests/v6/mkv6.py`, standard library only) turns a random tree into an image
  (small files, files on both sides of each indirect boundary, nested and empty directories,
  empty files, 14-byte names); every file downloaded through `shuttled --v6-image` must be
  byte-identical to its source, `ls` and `stat` must match the tree, `PUT` and `DELETE` must be
  refused with the image unchanged, a resumed download must complete; `v6dump ls -R`, `cat` and
  `stat` are checked the same way; damaged images must be reported without crashing either tool;
  and 32 clients read the image concurrently under both server models.
* **Sanitizers.** `make asan` rebuilds everything with `-fsanitize=address,undefined` and reruns
  the full suite, with servers and clients instrumented; `make tsan` does the same with
  ThreadSanitizer for the queue, pool, lock-table, concurrency, shutdown, load and v6 tests. Any
  report fails the test. UBSan caught a real bug this way (`qsort` called on an empty, NULL list
  in the client).
* **CI** runs the build, the tests and both sanitizers on Linux and macOS
  (`.github/workflows/ci.yml`).

## Layout

```
src/
  protocol.[ch]   frame header and payload codec (pure, no I/O)
  wire.[ch]       send / receive whole frames
  net.[ch]        read_full, write_full, TCP/UDP setup, timeouts, SIGPIPE
  crc32.[ch]      CRC-32, slicing-by-8
  stats.[ch]      percentiles, RFC 3550 jitter
  util.[ch]       monotonic clock, sleeping, size parsing and formatting
  server/
    main.c        shuttled command line
    server.[ch]   listen, accept loop, signal thread, shutdown, thread-per-client
    pool.[ch]     fixed worker pool
    bqueue.[ch]   bounded queue: mutex + not_empty / not_full
    handlers.[ch] per-connection loop, dispatch table, PING/LIST/STAT/GET/PUT/DELETE
    locktable.[ch] per-file rwlocks in a chained hash table
    backend.h     storage interface: a table of function pointers
    backend_dir.c directory backend, on top of store
    backend_v6.[ch] read-only v6 image backend, on top of src/v6
    store.[ch]    served directory: *at() calls, atomic uploads, listing
    pathsafe.[ch] file name and path rules
    log.[ch]      request log
  client/         client.[ch] (library), main.c (shuttle)
  probe/          probe.h, echo.c, latency.c, throughput.c, main.c (shuttle-probe)
  load/main.c     shuttle-load
  v6/             read-only UNIX v6 file system library
    disk.[ch]     constants, superblock checks, mount, sector reads (pread)
    inode.[ch]    inode decoding and lookup
    file.[ch]     block mapping (direct, indirect, double indirect), sector reader
    dir.[ch]      directory entries, path lookup, loop-safe tree walk
tools/v6dump/     v6dump: info, ls -R, cat, stat
tests/
  run.sh          test runner (unit binaries, then integration scripts)
  unit/           harness.h, v6img.h (in-memory image builder) and test_*.c
  integration/    lib.sh, test_*.sh, test_robustness.py
  v6/mkv6.py      independent v6 image builder used by the integration tests
bench/            run.sh (make bench), report.py (markdown tables)
docs/UNIX-V6.md   the v6 on-disk format, as implemented
PROTOCOL.md       wire format
```

## Portability notes

Only POSIX interfaces are used: `poll` rather than `epoll`/`kqueue`, `pthread` rather than
platform threads. The differences that matter are guarded: `SO_NOSIGPIPE` (BSD/macOS) versus
`MSG_NOSIGNAL` (Linux); accepted sockets inheriting `O_NONBLOCK` from the listener on BSD/macOS;
writer-preferring rwlocks on glibc; `-D_DARWIN_C_SOURCE` or `-D_GNU_SOURCE` next to
`-D_POSIX_C_SOURCE=200809L` in the Makefile.

## Limitations

* One request at a time per connection (no pipelining). The directory backend serves a flat
  namespace; the v6 backend has directories but is read-only, and the format itself caps a volume
  at 32 MiB, a file at 16 MiB and a name at 14 bytes.
* No authentication or encryption: run it on a trusted network or behind a tunnel.
* A worker serves one connection for its whole life, so with the pool, long-lived idle clients
  occupy workers until the idle timeout; an event loop would decouple the two.
* The CRC-32 protects against corruption and truncation, not against an attacker.

## Context

Built on the topics of CS-202 Computer Systems at EPFL: sockets, file syscalls, threads and
synchronisation, network performance, and file systems (inodes, directories, path resolution).

## License

MIT, see [LICENSE](LICENSE).
