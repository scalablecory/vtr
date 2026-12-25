#!/usr/bin/env python3
"""The library's server of kernel_guides_library_qemu: answers one HTTP request on its standard
input and output. QEMU's user-mode network starts it for each connection to an address of its
own (-netdev user,guestfwd=tcp:ADDRESS:PORT-cmd:...). It knows the same two books as the bench of
hal/raspberry-pi/examples/library_bench.hpp."""
import sys

BOOKS = {
    '/books/12': 'The Odyssey: in the hall, shelf 3\n',
    '/books/451': 'Fahrenheit 451: lent until Monday\n',
}


def answer(request_line):
    """The whole response to a request line such as 'GET /books/12 HTTP/1.1'."""
    words = request_line.split()
    text = BOOKS.get(words[1]) if len(words) == 3 and words[0] == 'GET' else None
    status = '404 Not Found' if text is None else '200 OK'
    text = text or ''
    return ('HTTP/1.1 %s\r\nContent-Type: text/plain\r\nContent-Length: %d\r\n'
            'Connection: close\r\n\r\n%s' % (status, len(text), text)).encode('ascii')


def main():
    request = sys.stdin.buffer.readline(1024).decode('ascii', 'replace')
    while sys.stdin.buffer.readline(1024).strip():  # the fields, to the empty line
        pass
    sys.stdout.buffer.write(answer(request))
    sys.stdout.buffer.flush()


if __name__ == '__main__':
    main()
