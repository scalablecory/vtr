#!/usr/bin/env python3
"""Sends parse_stream two mails in one write, one byte for byte, and a wrong one, as a peer that
waits for each answer, and prints the answers. Then a peer that closes in the middle of a mail."""
import subprocess
import sys

program = subprocess.Popen(sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE)


def answers(count: int) -> None:
    for _ in range(count):
        print(program.stdout.readline().decode(), end='', flush=True)


program.stdin.write(b'Hello,\r\nfirst.\r\n.\r\nHello,\r\nsecond.\r\n.\r\n')
program.stdin.flush()
answers(2)
for byte in b'..dots.\r\n.\r\n':
    program.stdin.write(bytes([byte]))
    program.stdin.flush()
answers(1)
program.stdin.write(b'a line with LF alone\n.\r\nMAIL FROM:<boss@example.com>\r\n')
program.stdin.flush()
answers(1)
program.stdin.close()
if program.wait(timeout=30) != 0:
    sys.exit(1)

# A new connection, which closes too early.
sys.stdout.flush()
sys.exit(subprocess.run(sys.argv[1:], input=b'Dear Sir,\r\nI have the honour\r\n.',
                        timeout=30).returncode)
