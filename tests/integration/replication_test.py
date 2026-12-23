# Replication integration test, connects as a follower and verifies what the leader sends it
import os, socket, tempfile, time

from crash_test import command, encode, free_port, start_server # reuse previous testing functions


def read_command(f):
    """Read one RESP command from a follower's stream, e.g. ["SET", "k", "v"]."""
    count = int(f.readline()[1:]) # *<count>\r\n
    args = []
    for _ in range(count):
        length = int(f.readline()[1:]) # $<length>\r\n
        args.append(f.read(length).decode())
        f.read(2) # \r\n
    return args

def connect_follower(port):
    """Act as a new follower: send PSYNC, read the full resync, return (stream, rep_id, position, snapshot)."""
    s = socket.create_connection(("localhost", port), timeout=2) # a missing reply fails the test instead of hanging
    f = s.makefile("rb")
    s.sendall(encode("PSYNC", "?", "-1"))
    s.close() # f keeps the connection open until f is closed too
    name, rep_id, position = f.readline().decode().split()
    assert name == "+FULLRESYNC", name
    length = int(f.readline()[1:])
    return f, rep_id, int(position), f.read(length)


def run_replication():
    # a follower gets a snapshot, then every later write exactly once and in order
    port = free_port()
    with tempfile.TemporaryDirectory() as tmp:
        server = start_server(port, os.path.join(tmp, "test.aof"), "everysec")
        try:
            assert command(port, "SET", "Nauru", "Yaren") == b"+OK\r\n"
            first, rep_id, position, snapshot = connect_follower(port)
            assert position == 1, position
            assert snapshot == encode("SET", "Nauru", "Yaren"), snapshot

            assert command(port, "SET", "Palau", "Ngerulmud") == b"+OK\r\n"
            assert command(port, "SET", "Tuvalu", "Funafuti", "PX", "100") == b"+OK\r\n"
            time.sleep(0.2) # let Tuvalu's TTL pass
            assert command(port, "GET", "Tuvalu") == b"$-1\r\n" # expired read, so followers should get a DEL
            assert command(port, "DEL", "Palau") == b":1\r\n"

            assert read_command(first) == ["SET", "Palau", "Ngerulmud"]
            cmd = read_command(first)
            assert cmd[:4] == ["SET", "Tuvalu", "Funafuti", "PXAT"], cmd # relative PX is sent as an absolute time
            assert read_command(first) == ["DEL", "Tuvalu"]
            assert read_command(first) == ["DEL", "Palau"]

            # a follower that joins later starts from the current state, not from the beginning
            second, second_id, position, snapshot = connect_follower(port)
            assert second_id == rep_id, second_id # same leader run, same history
            assert position == 5, position
            assert snapshot == encode("SET", "Nauru", "Yaren"), snapshot

            time.sleep(0.3) # a few idle event loop rounds, anything resent would now be ahead of the next SET
            assert command(port, "SET", "Samoa", "Apia") == b"+OK\r\n"
            for follower in (first, second):
                cmd = read_command(follower)
                assert cmd == ["SET", "Samoa", "Apia"], cmd
                follower.close()

            # the server is fine after its followers disconnect
            assert command(port, "GET", "Samoa") == b"$4\r\nApia\r\n"
        finally:
            server.kill()
            server.wait()
    print("replication stream: ok")


def run_replication_trimmed():
    # the log is too small to hold any write, so a follower can't be caught up and must be disconnected
    port = free_port()
    with tempfile.TemporaryDirectory() as tmp:
        server = start_server(port, os.path.join(tmp, "test.aof"), "everysec",
                              extra_args=("--repl-backlog-size", "1"))
        try:
            follower, _, position, snapshot = connect_follower(port)
            assert (position, snapshot) == (0, b""), (position, snapshot)

            assert command(port, "SET", "Zambia", "Lusaka") == b"+OK\r\n"
            rest = follower.read() # reads until the leader closes the connection, times out if it never does
            assert rest == b"", rest # and nothing was sent before closing
            follower.close()

            # reconnecting gets a fresh snapshot that includes the write it missed
            follower, _, position, snapshot = connect_follower(port)
            assert position == 1, position
            assert snapshot == encode("SET", "Zambia", "Lusaka"), snapshot
            follower.close()
        finally:
            server.kill()
            server.wait()
    print("replication trimmed: ok")


if __name__ == "__main__":
    run_replication()
    run_replication_trimmed()