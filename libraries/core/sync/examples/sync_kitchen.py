"""Types at the kitchen timer (the command given) as a person does, and shows both sides. The
second dish is typed while the first is on the stove."""
import subprocess
import sys

timer = subprocess.Popen(sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True)


def types(line):
    print('>', line, flush=True)
    timer.stdin.write(line + '\n')
    timer.stdin.flush()


types('tea 2')
types('egg')
print(timer.stderr.readline(), end='')  # at once; the other output waits for the end in a pipe
types('egg 1')
timer.stdin.close()
print(timer.stdout.read(), end='')
sys.exit(timer.wait())
