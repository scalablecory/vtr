"""A stand-in for chrome-headless-shell in test_screenshots_cdp.py: it reads CDP commands from fd 3
and answers on fd 4, as --remote-debugging-pipe does. Its first argument is a JSON file of {method:
[result, events before it, events after it (optional)]}; a method it does not know is an error, and
"Fake.silent" gets no answer, "Fake.exit" closes the pipe. Each command it heard is appended as a
JSON line to the file named by its second argument."""
import json
import os
import sys

script = json.load(open(sys.argv[1]))
heard = open(sys.argv[2], 'a')
rest = b''
while True:
    data = os.read(3, 65536)
    if not data:
        break
    *whole, rest = (rest + data).split(b'\0')
    for raw in whole:
        command = json.loads(raw)
        heard.write(json.dumps(command) + '\n')
        heard.flush()
        method = command['method']
        if method == 'Fake.exit':
            sys.exit(0)
        if method == 'Fake.silent':
            continue
        out, after = b'', []
        if method in script:
            result, events, *after = script[method]
            for event in events:
                out += json.dumps(event).encode() + b'\0'
            reply = {'id': command['id'], 'result': result}
        else:
            reply = {'id': command['id'], 'error': {'code': -32601, 'message': 'no ' + method}}
        if 'sessionId' in command:
            reply['sessionId'] = command['sessionId']
        out += json.dumps(reply).encode() + b'\0'
        for event in after[0] if after else []:
            out += json.dumps(event).encode() + b'\0'
        os.write(4, out)
