Local Procedure Call Dispatcher
===============================

This project implements a simple local Remote Procedure Call (RPC)–style dispatcher
based on UNIX named pipes (FIFOs). A central dispatcher process manages service
registration and client connections and forwards function calls between clients
and services using a compact binary protocol.

The repository contains:

- the **dispatcher** implementation in C
- small **utility functions** for FIFO management and exact I/O
- a **binary protocol definition** for install/connect/call packets
- **C++ test programs** that act as an example service and a client manager
- a **checker** that builds, runs, and validates the behaviour of the system

Directory structure
-------------------

- `src/`
  - `dispatcher.c` – core dispatcher implementation
  - `utils.c`, `utils.h` – FIFO helpers and exact read/write functions
  - `verify_utils.c` – small self‑test for the utilities
  - `protocol/components.h` – packed structs defining the wire protocol
  - `Makefile` – builds the C dispatcher and (if present) matching C service/client
- `tests/`
  - `service.cpp` – example service that registers itself to the dispatcher and answers requests
  - `client-manager.cpp` – spawns multiple clients and issues calls to the service
  - `Makefile` – builds the C++ service and client manager
- `checker/`
  - `run_tests.sh` – orchestrates dispatcher, service, and client manager; runs all tests
  - `count_calls.sh` – validates that all output lines are well‑formed and counts them
  - `rule_check.sh` – verifies that the call signature (`func()`, `func(arg1)`, `func(arg1, arg2)`)
    matches the expected number of clients
  - `.input/` – auto‑generated input description files for tests
  - `output/` – logs and outputs produced by the tests

Core concepts
-------------

### FIFOs and directory layout

The dispatcher and services communicate exclusively through FIFOs:

- `.dispatcher/connection_req_pipe` – clients send connection requests here.
- `.dispatcher/install_req_pipe` – services announce themselves here.
- `.pipes/…` – dispatcher creates per‑client bridge FIFOs for forwarding calls and returns.

The helper `create_dispatcher_pipes()` in `dispatcher.c` ensures that the
`.dispatcher/` and `.pipes/` directories exist and creates the two well‑known
dispatcher FIFOs if needed.

### Utility functions (`utils.c` / `utils.h`)

`utils.c` provides small, reusable helpers:

- `int create_fifo(const char *pathname)`  
  Removes any existing FIFO at `pathname` and creates a new one with mode `0666`.

- `int open_fifo(const char *pathname, int flags)`  
  Thin wrapper around `open(2)` used throughout the project.

- `ssize_t read_exact(int fd, void *buf, size_t count)`  
  Repeatedly calls `read(2)` until exactly `count` bytes are read, EOF is reached,
  or a non‑recoverable error occurs. It handles `EINTR` internally and returns
  the number of bytes actually read or `-1` on error.

- `ssize_t write_exact(int fd, const void *buf, size_t count)`  
  Repeatedly calls `write(2)` until exactly `count` bytes are written or a
  non‑recoverable error occurs. It also handles `EINTR` and returns the total
  bytes written or `-1` on error.

`verify_utils.c` contains a simple fork‑based test that uses these helpers to
create a FIFO, write a message from a child process, and read/verify it in the
parent process.

Binary protocol (`protocol/components.h`)
-----------------------------------------

All communication between dispatcher, services, and clients uses packed C
structs defined in `protocol/components.h`. The important ones are:

- `struct InstallRequestHeader`  
  Sent by a service to the dispatcher on `.dispatcher/install_req_pipe` to
  announce the FIFO (`INSTALL_PIPE_NAME`) where the full install packet will be
  sent. Contains:
  - `uint16_t m_IpnLen` – install pipe name length.

- `struct InstallHeader`  
  Sent by a service on its install FIFO. Contains:
  - `uint8_t m_VersionLen` – version string length.
  - `uint16_t m_CpnLen` – call pipe name length.
  - `uint16_t m_RpnLen` – return pipe name length.
  - `uint16_t m_ApLen` – access path length (e.g. `/hello`).

- `struct ConnectionRequestHeader`  
  Sent by a client to the dispatcher on `.dispatcher/connection_req_pipe`.
  Contains:
  - `uint32_t m_RpnLen` – response FIFO name length.
  - `uint32_t m_ApLen` – requested access path length.

- `struct ConnectHeader`  
  Response from dispatcher to client, written to the client’s response FIFO.
  Contains:
  - `uint8_t m_VersionLen` – version string length.
  - `uint32_t m_CpnLen` – per‑client call FIFO name length.
  - `uint32_t m_RpnLen` – per‑client return FIFO name length.

- `struct CallingHeader`  
  Used both for function calls and return values:
  - `uint8_t m_FnLen` – function name length.
  - `uint8_t m_ArgsCnt` – number of arguments (or return values).
  - `uint32_t m_ArgumentsLen` – total length of the packed argument bytes.
  - `char m_Token[CALL_TOKEN_LEN]` – correlation token for matching calls and replies.

The variable‑length parts (names, arguments) are transmitted immediately after
these headers in the order documented in the comments inside
`protocol/components.h`.

Dispatcher design (`dispatcher.c`)
----------------------------------

The dispatcher is the central router between clients and services.

### Service registry

Registered services are stored in a singly‑linked list:

- `struct ServiceNode` contains:
  - `access_path` – logical path used by clients (`/hello`).
  - `call_pipe_name` / `return_pipe_name` – FIFO names used to talk to the service.
  - `call_fd` / `return_fd` – open file descriptors kept for the life of the service.
  - `lock` – per‑service mutex to serialize calls from multiple clients.

The global state is:

- `services_head` – head of the service list.
- `services_lock` – mutex protecting the service list.

`register_service()` inserts a new node at the head of the list, opens and
stores the service FIFOs, and initializes a per‑service mutex. `find_service()`
searches the list by access path under the `services_lock` mutex.

### Unique client identifiers

A global counter and mutex:

- `static int client_counter;`
- `static pthread_mutex_t counter_lock;`

are used to generate unique suffixes for per‑client bridge FIFOs
(`.pipes/bridge_call_<id>`, `.pipes/bridge_ret_<id>`).

### Threads handling install and connect requests

`main()` performs the following steps:

1. Calls `create_dispatcher_pipes()` to set up the dispatcher FIFOs.
2. Starts two long‑running threads:
   - `handle_install_requests()` – listens for new service registrations.
   - `handle_connect_requests()` – listens for new client connection requests.
3. Joins both threads; the dispatcher process effectively runs indefinitely.

#### `handle_install_requests()`

- Opens `.dispatcher/install_req_pipe` for reading.
- In a loop:
  - Reads an `InstallRequestHeader`.
  - Reads the install FIFO name (`ipn`), creates and opens that FIFO.
  - Reads an `InstallHeader` from the service’s install FIFO.
  - Allocates buffers and reads:
    - version string,
    - call FIFO name (`cpn`),
    - return FIFO name (`rpn`),
    - access path (`ap`).
  - Creates the call and return FIFOs.
  - Calls `register_service(ap, cpn, rpn)` to add the service to the registry.
  - Cleans up all temporary resources and continues waiting for new services.

If the main install FIFO is closed or encounters an error, the function closes
and reopens it to keep servicing new registrations.

#### `handle_connect_requests()`

- Opens `.dispatcher/connection_req_pipe` for reading.
- In a loop:
  - Reads a `ConnectionRequestHeader`.
  - Reads the client response FIFO name (`rpn`) and requested access path (`ap`).
  - Packs them into a `ConnectionInfo` structure.
  - Spawns a detached thread running `process_connection()` so multiple
    connections can be processed concurrently.

If the connection FIFO is closed or errors, it is closed and reopened, similar
to the install path.

### Per‑connection handling and bridging

#### `process_connection()`

This thread is responsible for a single client connection:

1. It tries to locate the requested service by access path using
   `find_service(ap)`, retrying up to 50 times with small sleeps to handle the
   case where a service is still in the process of registering.
2. It creates the response FIFO (`rpn`) and opens it for writing.
3. If the service is found:
   - It generates a unique client id under `counter_lock`.
   - Builds two bridge FIFO names, `.pipes/bridge_call_<id>` and
     `.pipes/bridge_ret_<id>`, and creates them.
   - Fills a `ConnectHeader` with the protocol version, call FIFO name length,
     and return FIFO name length (converted to big‑endian).
   - Writes the header plus:
     - version string,
     - bridge call FIFO name,
     - bridge return FIFO name,
     to the response FIFO.
   - Allocates a `BridgeInfo` structure with these FIFO names and the service
     pointer.
   - Spawns a detached thread `client_service_bridge()` to handle the lifetime
     of this client’s calls.
4. If the service cannot be found after all retries, it prints a diagnostic
   message and closes the response FIFO.
5. It closes and unlinks the response FIFO and frees all temporary data.

#### `client_service_bridge()`

This thread forwards calls and responses for a single client:

1. Opens the per‑client call FIFO (`client_call_pipe`) for reading (requests).
2. Opens the per‑client return FIFO (`client_return_pipe`) for writing (responses).
3. In a loop:
   - Reads a `CallingHeader` from the client.
   - Computes the total payload size
     (`fnLen + 4 * argsCnt + argumentsLen`) and reads the full payload
     (function name, argument sizes, argument data).
   - Locks the service’s mutex to ensure that only one client is talking to
     this service at a time.
   - Writes the `CallingHeader` and payload to the service’s call FIFO.
   - Reads the service’s response `CallingHeader` plus its payload from the
     service’s return FIFO.
   - Unlocks the service mutex.
   - Writes the response header and payload back to the client’s return FIFO.
4. On any read/write error or when the client closes the connection, it breaks
   the loop, closes the client FIFOs, unlinks them from the filesystem, frees
   `BridgeInfo`, and exits the thread.

Tests and example programs (`tests/`)
-------------------------------------

The C++ programs in `tests/` demonstrate how to interact with the dispatcher
using the protocol defined in `protocol/components.h`.

### `service.cpp`

This example service:

- Sends an `InstallRequestHeader` to `.dispatcher/install_req_pipe` pointing to
  its install FIFO.
- Opens the install FIFO and sends an `InstallHeader` plus:
  - the service version string (`VERSION`),
  - its call FIFO name (`INPUT_PIPE_NAME`),
  - its return FIFO name (`OUTPUT_PIPE_NAME`),
  - its access path (`ACCESS_PATH`, e.g. `/hello`).
- Then opens its call and return FIFOs and enters a loop:
  - Reads a `CallingHeader` and payload from the dispatcher.
  - Parses the function name and string arguments.
  - Builds a textual response:  
    `Hello from <fnName>(arg1, arg2, ...)`.
  - Sends back a `CallingHeader` and payload containing this response, copying
    the original token so that the dispatcher/client can correlate calls and
    replies.

### `client-manager.cpp`

This test client manager spawns multiple logical clients and drives the service:

- It accepts a single command‑line argument: the number of clients to simulate.
- For each client index `i`:
  - Sends a `ConnectionRequestHeader` and payload to
    `.dispatcher/connection_req_pipe` with a unique response FIFO name and the
    fixed access path `/hello`.
  - Reads a `ConnectHeader` and payload from the dispatcher to learn its
    per‑client call and return FIFO names.
  - Constructs a `CallingHeader` and payload for a function named `func`:
    - depending on the total number of clients it may call:
      - `func()` (no arguments),
      - `func("arg1")`,
      - or `func("arg1", "arg2")`,
      matching the rules enforced later by the checker.
  - Writes the call header and payload to the call FIFO.
  - Reads the response header and payload from the return FIFO and prints the
    resulting string to stdout.
- All clients are run in parallel threads; output printing is protected by a
  mutex.

Checker (`checker/`)
--------------------

The checker automates building, running, and validating the whole system.

### `run_tests.sh`

This script:

1. Creates required directories: `.pipes`, `.dispatcher`, `.input`, `output`.
2. Cleans any leftover named pipes in `.pipes/` and `.dispatcher/`.
3. Ensures the executables exist, building them if needed:
   - dispatcher (`../src/dispatcher`) via the `src/Makefile`,
   - service and client manager via the `tests/Makefile`.
4. Generates several input description files in `.input/`:
   - `test1_func0_5.txt` – 5 lines, all `Hello from func()`.
   - `test2_func1_10.txt` – 10 lines, all `Hello from func(arg1)`.
   - `test3_func2_100.txt` – 100 lines, all `Hello from func(arg1, arg2)`.
   - `test4_mixed_300.txt` – 300 lines with a fixed func0/func1/func2 pattern.
   - `test5_mixed_noise_300.txt` – 300 lines mixing valid messages with noise.
5. Starts the dispatcher and example service, redirecting their logs to
   `output/dispatcher.log` and `output/service.log`.
6. For each input file, runs the client manager with the expected number of
   clients and captures its output.
7. Pipes the output through `count_calls.sh` to ensure:
   - all lines are valid `Hello from …` messages,
   - the total number of valid lines matches the expected number of clients
     for that test.
8. Aggregates a score (points per test) and prints the total.

### `count_calls.sh`

Reads lines from stdin and:

- Accepts only:
  - `Hello from func()`
  - `Hello from func(arg1)`
  - `Hello from func(arg1, arg2)`
- Rejects empty lines and any other format.
- Counts how many times each variant appears and the total number of lines.
- If an expected number of clients is provided as argument, ensures the total
  matches it.
- Prints a small summary and either `OK` or an error with details.

### `rule_check.sh`

This optional checker verifies that the function call signature used by the
client manager matches the configured number of clients:

- For a given client count it determines the expected function form:
  - `< 10` clients → `func()`
  - `< 1000` clients → `func(arg1)`
  - `< 5000` clients → `func(arg1, arg2)`
- Reads lines from stdin and ensures each one is exactly:
  - `Hello from func(<expected pattern>)`.
- Reports `OK` if all lines match; otherwise prints the first mismatch with
  line number and exits with failure.

Building and running
--------------------

### Build dispatcher and C++ tests

From the `local-procedure-call` directory:

```bash
cd src
make           # builds dispatcher (and optional C service/client if present)

cd ../tests
make           # builds C++ service and client-manager
```

### Run the full test suite with the checker

From `local-procedure-call/checker`:

```bash
cd checker
./run_tests.sh
```

The script will:

- build missing binaries,
- start the dispatcher and service,
- run several client‑manager scenarios,
- validate all outputs,
- print per‑test status and a final score.

Expected behaviour
------------------

When everything is working correctly:

- The dispatcher creates and manages its FIFOs and service registry without
  leaking resources.
- The service registers itself under `/hello` and correctly formats responses
  of the form:
  - `Hello from func()`
  - `Hello from func(arg1)`
  - `Hello from func(arg1, arg2)`
  depending on how it is called.
- The client manager opens per‑client FIFOs, sends calls, and prints exactly
  one valid response per client.
- The checker scripts confirm that:
  - all messages are well‑formed,
  - the total number of calls for each scenario matches the expected client
    count,
  - there are no stray or malformed messages in the output.

